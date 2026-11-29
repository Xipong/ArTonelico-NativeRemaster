namespace {
ReplacementProvider replacement_provider{};
void *replacement_context{};
ReplacementStats replacement_counters{};
OriginalCueWitnessStats original_cue_witness{};
enum class BindStage { Empty, Pending, Started, Reset, Bound };
struct ReplacementBinding {
    BindStage stage{};
    std::uint32_t h{},t{},d{},j{},archive{},member{},baseline{},total{},next{};
    bool looping{};
    LoopMapper mapper{};
    std::uint64_t native_job_frames{};
};
std::array<ReplacementBinding,4> replacement_bindings{};
constexpr std::uint32_t replacement_max_frames=8192;
std::array<std::int16_t,replacement_max_frames> replacement_left{},replacement_right{};
bool readable(std::uint32_t p,std::uint32_t n) { return p && p<=kRamSize && n<=kRamSize-p; }
bool get32(std::uint32_t p,std::uint32_t &v) { return word(p,v); }
std::uint32_t get(std::uint32_t p) { std::uint32_t v{};get32(p,v);return v; }
std::uint16_t get16(std::uint32_t p) { std::uint16_t v{};std::memcpy(&v,PS2_RAM+p,2);return v; }
bool overlaps(std::uint32_t a,std::uint32_t an,std::uint32_t b,std::uint32_t bn) {
    return std::uint64_t(a)<std::uint64_t(b)+bn && std::uint64_t(b)<std::uint64_t(a)+an;
}
bool ownership(ReplacementBinding &b,bool capture) {
    if(!readable(b.h,200) || (b.h&3))return false;
    auto t=get(b.h+4);if(!readable(t,168)||(t&3))return false;
    auto d=get(t+4);if(!readable(d,260)||(d&3))return false;
    auto j=get(d+8);if(!readable(j,60)||(j&3))return false;
    if(capture){b.t=t;b.d=d;b.j=j;}
    return b.t==t && b.d==d && b.j==j;
}
// Snapshot only the already validated ownership chain. No shared diagnostic state.
LoopCapture replacement_loop_snapshot(const ReplacementBinding &b,std::uint32_t pc) {
    LoopCapture e{};e.pc=pc;e.generation=1;e.h=b.h;e.t=b.t;e.d=b.d;e.j=b.j;e.archive=b.archive;e.member=b.member;
    constexpr unsigned ho[]{76,80,140,144,196},to[]{44,48,52,60,64,68,72,76},dd[]{24,32,40,44,48,52,72,76,104,112,136,140,144,148},jo[]{12,20,16,28,32,36};
    e.h_values[0]=PS2_RAM[b.h+2];e.h_values[1]=PS2_RAM[b.h+108];
    for(unsigned i=0;i<5;++i)e.h_values[i+2]=get(b.h+ho[i]);
    for(unsigned i=0;i<8;++i)e.t_values[i]=get(b.t+to[i]);
    for(unsigned i=0;i<14;++i)e.d_values[i]=get(b.d+dd[i]);
    e.d_values[14]=get16(b.d+36);e.d_values[15]=get16(b.d+38);
    for(unsigned i=0;i<5;++i)e.d_values[16+i]=get(b.d+std::array<unsigned,5>{20,16,80,84,12}[i]);
    for(unsigned i=0;i<6;++i)e.j_values[i]=get(b.j+jo[i]);
    const auto hash=[](std::array<unsigned,7> addresses){std::uint64_t h=14695981039346656037ull;for(auto p:addresses){h^=get16(p);h*=1099511628211ull;}return h;};
    e.saved_history_hash=hash({b.d+166,b.d+168,b.d+170,b.d+172,b.d+174,b.d+176,b.d+178});
    e.current_history_hash=hash({b.j+52,b.j+54,b.j+56,b.j+40,b.j+44,b.j+42,b.j+46});
    return e;
}
void count_rejection() {
    if(original_cue_witness.enabled)++original_cue_witness.rejected;
    else ++replacement_counters.rejected;
}
[[noreturn]] void unsupported_selected_adx(const char *reason) {
    throw std::runtime_error(reason);
}
void reject(ReplacementBinding &b,const char *reason="selected music cue failed native ADX ownership/geometry") {
    b={};count_rejection();
    if(original_cue_witness.require_native_adx)unsupported_selected_adx(reason);
}
bool invoke_provider(const ReplacementRequest &r) {
    try{return replacement_provider(replacement_context,r);}catch(...){return false;}
}
bool normal_stereo(std::uint32_t d,bool looping=false) {
    return PS2_RAM[d+12]==3 && PS2_RAM[d+13]==4 && PS2_RAM[d+14]==2 && PS2_RAM[d+15]==18 &&
        get(d+16)==32 && get(d+20)==48000 && get(d+80)==2 && get(d+84)==18 && get(d+88)==32 &&
        get16(d+36)==(looping?1:0) && get16(d+152)==0 && get(d+180)==0 && get(d+192)==0 && get(d+232)==0 &&
        get(d+128)==0x398558 && get(d+132)==d && get(d+120)==0x3a1728;
}
// The retail job wrapper places J+52 (its seed pointer) at decoder
// stack+112. Both native block and pair hooks run on this same frame.
// Do not infer the owner from a shared output scratch/ring address.
ReplacementBinding *strict_adx_owner(const Cpu &c) {
    if(!original_cue_witness.require_native_adx)return nullptr;
    const auto sp=c.r[29].d[0];
    if(sp>kRamSize-116 || (sp&3))return nullptr;
    const auto seed=get(static_cast<std::uint32_t>(sp)+112);
    for(auto &b:replacement_bindings) {
        if(b.stage!=BindStage::Bound || seed!=b.j+52)continue;
        if(g_watch_on || !ownership(b,false) || get(b.j+12)!=2 || get(b.j+20)!=2 ||
           !normal_stereo(b.d,b.looping))reject(b);
        return &b;
    }
    return nullptr;
}
void record_native_adx(ReplacementBinding *b,bool block) {
    if(!b)return;
    b->native_job_frames+=block?32:2;
    if(block)++original_cue_witness.native_adx_blocks;
    else ++original_cue_witness.native_adx_pairs;
}
}
bool configure_replacement(std::string_view sha,ReplacementProvider provider,void *context) {
    if(original_cue_witness.enabled) return false;
    replacement_bindings={};replacement_counters={};
    replacement_provider=sha==retail_sha256?provider:nullptr;
    replacement_context=replacement_provider?context:nullptr;
    replacement_counters.enabled=replacement_provider!=nullptr;return replacement_counters.enabled;
}
bool configure_original_cue_witness(std::string_view sha,std::uint32_t member,bool strict) {
    if(replacement_provider || original_cue_witness.enabled || sha!=retail_sha256 || member>0x7fffffffu)
        return false;
    replacement_bindings={};
    original_cue_witness={};
    original_cue_witness.enabled=true;original_cue_witness.member=member;
    original_cue_witness.require_native_adx=strict;
    return true;
}
OriginalCueWitnessStats original_cue_witness_stats(){return original_cue_witness;}
void disable_original_cue_witness(){
    if(!original_cue_witness.enabled)return;
    replacement_bindings={};original_cue_witness.enabled=false;original_cue_witness.require_native_adx=false;
}
void invalidate_replacement_bindings(){
    if(original_cue_witness.enabled&&std::any_of(replacement_bindings.begin(),replacement_bindings.end(),
        [](const auto &b){return b.stage!=BindStage::Empty;}))++original_cue_witness.invalidated;
    replacement_bindings={};
}
ReplacementStats replacement_stats(){return replacement_counters;}
void replacement_observe(const Cpu &c,std::uint32_t pc) {
    if(!replacement_provider&&!original_cue_witness.enabled)return;
    // Preserve original instrumented memory writes while a debugger watch is active.
    if(g_watch_on){
        const bool active=std::any_of(replacement_bindings.begin(),replacement_bindings.end(),
            [](const auto &b){return b.stage!=BindStage::Empty;});
        invalidate_replacement_bindings();
        if(active&&original_cue_witness.require_native_adx)unsupported_selected_adx("selected native ADX cue cannot continue under a memory watch");
        return;
    }
    if(pc==0x3aa378) {
        const auto h=c.r[4].w[0];
        ReplacementBinding *slot=nullptr;
        for(auto &b:replacement_bindings)if(b.stage!=BindStage::Empty&&b.h==h){slot=&b;break;}
        if(original_cue_witness.enabled) {
            // Handle reuse must disarm the prior cue even when the next start
            // is for another member; those other cues are never counted.
            if(slot) { *slot={};count_rejection();slot=nullptr; }
            if(c.r[5].w[0]!=0 || c.r[6].w[0]!=original_cue_witness.member) {
                ReplacementBinding other{};other.h=h;
                if(ownership(other,true))
                    for(auto &b:replacement_bindings)if(b.stage!=BindStage::Empty &&
                        (b.t==other.t || b.d==other.d || b.j==other.j)) {
                            b={};count_rejection();
                        }
                return;
            }
            ++original_cue_witness.starts;
        }
        if(!slot)for(auto &b:replacement_bindings)if(b.stage==BindStage::Empty){slot=&b;break;}
        if(!slot){
            count_rejection();
            if(original_cue_witness.require_native_adx)unsupported_selected_adx("no free ownership slot for the selected native ADX cue");
            return;
        }
        *slot={};slot->h=h;slot->archive=c.r[5].w[0];slot->member=c.r[6].w[0];
        if(slot->archive!=0 || slot->member>0x7fffffffu || !ownership(*slot,true)){reject(*slot);return;}
        for(auto &other:replacement_bindings)if(&other!=slot && other.stage!=BindStage::Empty &&
            (other.t==slot->t || other.d==slot->d || other.j==slot->j)) {reject(other);reject(*slot);return;}
        slot->stage=BindStage::Pending;return;
    }
    for(auto &b:replacement_bindings) {
        if(b.stage==BindStage::Empty)continue;
        if(pc==0x3a7968 && c.r[4].w[0]==b.h) {
            if(b.stage!=BindStage::Pending || c.r[31].w[0]!=0x3aa408) {
                if(original_cue_witness.enabled&&b.stage==BindStage::Bound) {
                    ++original_cue_witness.stops;b={};
                } else reject(b);
            }
            continue;
        }
        if(pc==0x3aa4a8 && c.r[16].w[0]==b.h) {
            if(b.stage!=BindStage::Pending || c.r[17].w[0]!=b.archive || c.r[18].w[0]!=b.member ||
               !ownership(b,false) || PS2_RAM[b.h+1]!=1){reject(b);continue;}
            b.stage=BindStage::Started;continue;
        }
        if(pc==0x3aa3ac && c.r[16].w[0]==b.h && b.stage==BindStage::Pending){reject(b);continue;}
        if(pc==0x3a13d4 && c.r[16].w[0]==b.t) {
            if(b.stage!=BindStage::Started || !ownership(b,false) || get(b.t+44)||get(b.t+48)||get(b.t+52)||get(b.t+64)||get(b.t+68)){
                reject(b);continue;
            }
            b.stage=BindStage::Reset;continue;
        }
        if(pc==0x3a1608 && c.r[19].w[0]==b.t) {
            const auto d=c.r[18].w[0],sp=c.r[29].w[0],n=c.r[17].w[0];
            if(b.stage!=BindStage::Reset || !ownership(b,false)||d!=b.d||!normal_stereo(d,get16(d+36)==1)||
               !readable(sp,8)||get(b.t+8)!=c.r[16].w[0]||n<24||n>4096||get(b.t+48)||get(b.t+52)||get(b.t+64)||get(d+124)!=b.t){reject(b);continue;}
            auto p=get(sp),available=get(sp+4),total=get(d+24);
            if(available<n||!readable(p,n)||PS2_RAM[p]!=0x80||PS2_RAM[p+1]!=0||
               ((std::uint32_t(PS2_RAM[p+2])<<8)|PS2_RAM[p+3])+4!=n || !total || total>0x7fffffffu){reject(b);continue;}
            auto version=PS2_RAM[p+18];auto loopOffset=version==3?22u:34u;
            // Original 0x39abf8 initializes no-loop and reads loop fields only
            // when the complete v3/v4 extension is present (48/60 bytes).
            // Retail finite v4 headers are40bytes: offset34 is the CRI marker,
            // not a loop flag. Never reinterpret those bytes as loop metadata.
            const bool loopExtension=n>=(version==3?48u:60u);
            if((version!=3&&version!=4)||n<loopOffset+2||
               (loopExtension&&(PS2_RAM[p+loopOffset]||PS2_RAM[p+loopOffset+1]>1))){reject(b);continue;}
            // Source header and parser must agree before catalog admission.
            auto be=[&](unsigned off){return std::uint32_t(PS2_RAM[p+off])<<24|std::uint32_t(PS2_RAM[p+off+1])<<16|std::uint32_t(PS2_RAM[p+off+2])<<8|PS2_RAM[p+off+3];};
            if(PS2_RAM[p+4]!=3||PS2_RAM[p+5]!=18||PS2_RAM[p+6]!=4||PS2_RAM[p+7]!=2||be(8)!=48000||be(12)!=total){reject(b);continue;}
            b.looping=loopExtension&&PS2_RAM[p+loopOffset+1]==1;
            if(!normal_stereo(d,b.looping) || (original_cue_witness.require_native_adx&&get(0x8fb3e4))){reject(b);continue;}
            if(b.looping) {
                // Exact original loop metadata, not guessed album points.
                if(n<loopOffset+22||get(d+32)!=static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>((PS2_RAM[p+loopOffset-2]<<8)|PS2_RAM[p+loopOffset-1])))||
                   get16(d+38)!=((PS2_RAM[p+loopOffset+4]<<8)|PS2_RAM[p+loopOffset+5])||be(loopOffset+6)!=get(d+40)||be(loopOffset+10)!=get(d+44)||
                   be(loopOffset+14)!=get(d+48)||be(loopOffset+18)!=get(d+52)) {reject(b);continue;}
                auto e=replacement_loop_snapshot(b,pc);e.header_bytes=n;e.header_version=version;e.header_hash=14695981039346656037ull;
                for(unsigned i=0;i<n;++i){e.header_hash^=PS2_RAM[p+i];e.header_hash*=1099511628211ull;}
                b.mapper.consume(e);
                if(b.mapper.phase!=LoopMapPhase::Intro){reject(b);continue;}
            }
            ReplacementRequest r{ReplacementPhase::Header,b.archive,b.member,48000,total,0,{PS2_RAM+p,n},{},{},b.looping?get(d+40):0,b.looping?get(d+48):0};
            if(!original_cue_witness.enabled&&!invoke_provider(r)){reject(b);continue;}
            b.baseline=get(d+136);b.total=total;b.next=0;b.stage=BindStage::Bound;
            if(original_cue_witness.enabled)++original_cue_witness.headers;
            else ++replacement_counters.headers;
            continue;
        }
        const bool loop_boundary=(pc==0x3a1d44&&c.r[18].w[0]==b.t)||
            ((pc==0x3aa980||pc==0x3aaa38)&&c.r[4].w[0]==b.h)||
            (pc==0x3aaa08&&c.r[18].w[0]==b.h)||
            ((pc==0x3aaba0||pc==0x3aabb0)&&c.r[17].w[0]==b.h);
        if(b.looping&&loop_boundary) {
            if(b.stage!=BindStage::Bound||!ownership(b,false)||!normal_stereo(b.d,true)||get(b.d+124)!=b.t){reject(b);continue;}
            b.mapper.consume(replacement_loop_snapshot(b,pc));
            if(b.mapper.phase==LoopMapPhase::Rejected)reject(b);
            continue;
        }
        if(pc!=0x399688 || c.r[16].w[0]!=b.d)continue;
        if(b.stage!=BindStage::Bound||!ownership(b,false)||!normal_stereo(b.d,b.looping)||get(b.d+124)!=b.t){reject(b);continue;}
        const auto d=b.d,j=b.j,k=get(j+16),counter=get(d+136),remaining=get(d+112);
        const std::uint64_t decoded=std::uint64_t(k/2)*32;
        // Original completion publishes only the valid tail of the final ADX
        // block. Keep its padded PCM/history intact beyond that visible tail.
        const auto mapped=b.looping?b.mapper.consume(replacement_loop_snapshot(b,pc)):LoopMapping{};
        if(b.looping&&!mapped.candidate){reject(b);continue;}
        const auto frames=b.looping?std::uint64_t(mapped.frames):std::min(decoded,std::uint64_t(remaining));
        if(get(j+12)!=3||get(j+20)!=2||!k||(k&1)||k>get(j+28)||decoded>replacement_max_frames||
           (!b.looping&&(counter<b.baseline||counter-b.baseline!=b.next||get(b.t+64)!=b.next||remaining!=b.total-b.next))||get(d+24)!=b.total||
           !remaining||decoded>((std::uint64_t(remaining)+31)/32)*32||std::uint64_t(counter)+frames>0xffffffffu){reject(b);continue;}
        const auto l=get(j+32),r=get(j+36),bytes=static_cast<std::uint32_t>(frames*2),capacity=static_cast<std::uint32_t>(decoded*2),input=get(j+24);
        if(!readable(input,k*18)||!readable(c.r[29].w[0],48)||(l&1)||(r&1)||!readable(l,capacity)||!readable(r,capacity)||overlaps(l,capacity,r,capacity)||
           get(j+24)!=get(d+72)||std::uint64_t(get(d+104))+decoded>get(d+96)||
           std::uint64_t(get(d+92))+std::uint64_t(get(d+104))*2!=l||std::uint64_t(l)+std::uint64_t(get(d+100))*2!=r){reject(b);continue;}
        bool alias=false;
        for(auto [p,n]:std::array<std::pair<std::uint32_t,std::uint32_t>,6>{{{b.h,200},{b.t,168},{d,260},{j,60},{input,k*18},{c.r[29].w[0],48}}})
            alias|=overlaps(l,capacity,p,n)||overlaps(r,capacity,p,n);
        if(alias){reject(b);continue;}
        if(original_cue_witness.require_native_adx) {
            if(b.native_job_frames!=decoded)reject(b,"selected music cue completed without every sample using native ADX");
            b.native_job_frames=0;
        }
        if(original_cue_witness.enabled) {
            // Attributed to this completed decoder job, not to the mixed
            // ADMA bus. No writes, callbacks, I/O or exported audio bytes.
            std::uint64_t nonzero=0;
            for(std::uint32_t i=0;i<bytes;i+=2)
                nonzero+=(get16(l+i)!=0 || get16(r+i)!=0);
            if(!b.looping)b.next+=static_cast<std::uint32_t>(frames);
            ++original_cue_witness.blocks;
            original_cue_witness.frames+=frames;original_cue_witness.nonzero_frames+=nonzero;
            continue;
        }
        std::memcpy(replacement_left.data(),PS2_RAM+l,bytes);std::memcpy(replacement_right.data(),PS2_RAM+r,bytes);
        ReplacementRequest req{ReplacementPhase::Pcm,b.archive,b.member,48000,b.total,b.looping?mapped.source_frame:b.next,{},
            {replacement_left.data(),static_cast<std::size_t>(frames)},{replacement_right.data(),static_cast<std::size_t>(frames)},b.looping?b.mapper.start:0,b.looping?b.mapper.end:0};
        if(!invoke_provider(req)){reject(b);continue;}
        ps2::source_memory_revision::written(l,bytes);
        ps2::source_memory_revision::written(r,bytes);
        std::memcpy(PS2_RAM+l,replacement_left.data(),bytes);std::memcpy(PS2_RAM+r,replacement_right.data(),bytes);
        if(!b.looping)b.next+=static_cast<std::uint32_t>(frames);
        ++replacement_counters.blocks;replacement_counters.frames+=frames;
    }
}

