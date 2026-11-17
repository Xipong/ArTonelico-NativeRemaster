#include "at1_native_music.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cstring>
#include <ostream>

namespace ps2::at1_native_music {
namespace {
std::array<Event, trace_capacity> events{};
Stats stats{};
ClockProbe clock_probe{};
// Polls cannot consume the control reserve. Controls can reclaim even these
// slots; after trace_capacity controls, further controls are explicitly lost.
constexpr std::size_t poll_capacity = trace_capacity/4;
constexpr std::uint64_t clock_sample_every = 64;
struct Loss {
    std::uint64_t poll_coalesced{}, clock_sampled{}, poll_capacity_dropped{},
        control_capacity_dropped{}, poll_evicted{};
} loss{};
struct PollKey {
    std::array<std::uint32_t, 3> arguments{};
    std::uint8_t status{}; // original GetStat reads the handle's byte +1
    bool handle_readable{};
    std::array<bool, 2> output_valid{};
    bool operator==(const PollKey &) const = default;
};
struct PollState {
    bool used{};
    std::uint32_t pc{};
    PollKey key{};
    std::array<std::uint32_t, 2> value{};
    std::uint64_t clock_changes{};
};
// Per phase/handle, not a single last-PC cache: real calls alternate entry/
// return and handles. Replacing cache state only causes extra captures, never
// merges different handles or values. No heap allocation in the producer.
std::array<PollState, 80> poll_states{};
std::size_t next_poll_state{}, retained_polls{};
bool word(std::uint32_t address, std::uint32_t &out) {
    // Deliberately NOT ld32/fast: tracing malformed pointers must not touch MMIO,
    // a watch hook, scratchpad, wrap an address or enter the compatibility path.
    if ((address & 3) || address > kRamSize-4) return false;
    std::memcpy(&out, PS2_RAM+address, 4); return true;
}
void snapshot(HandleSnapshot &out, std::uint32_t address) {
    out.address = address;
    out.valid = address && !(address & 3) && address <= kRamSize-out.raw.size();
    if (out.valid) std::memcpy(out.raw.data(), PS2_RAM+address, out.raw.size());
}
bool known_pc(std::uint32_t pc) {
    switch (pc) {
    case 0x1482D0: case 0x148348: case 0x148628: // real game play/control/volume producers
    case 0x3AA378: case 0x3AA3AC: // StartAfs, post-inner return
    case 0x3A7968: case 0x3A7984: // Stop
    case 0x3A7A58: case 0x3A7A74: // GetStat, r2=result
    case 0x3A8770: case 0x3A8798: // SetOutVol
    case 0x3A9428: case 0x3A9450: // SetLpFlg
    case 0x3A96B0: case 0x3A96D8: // Pause
    case 0x3A7DD8: case 0x3A7E0C: // GetTime, out ptrs in r17/r18 at return
    case 0x3A81A8: case 0x3A81C4: // GetNumSmpl
    case 0x3A9120: case 0x3A913C: // IsCompleted
    case 0x3A93C0: case 0x3A93DC: // GetLpCnt
    case 0x3AA4A8: // StartAfs success/error state after its producer writes
        return true;
    default: return false;
    }
}
bool poll_pc(std::uint32_t pc) {
    switch (pc) {
    case 0x3A7A58: case 0x3A7A74: // GetStat
    case 0x3A7DD8: case 0x3A7E0C: // GetTime
    case 0x3A81A8: case 0x3A81C4: // GetNumSmpl
    case 0x3A9120: case 0x3A913C: // IsCompleted
    case 0x3A93C0: case 0x3A93DC: // GetLpCnt
        return true;
    default: return false;
    }
}
bool after_pc(std::uint32_t pc) {
    return pc == 0x3AA3AC || pc == 0x3A7984 || pc == 0x3A7A74 ||
        pc == 0x3A8798 || pc == 0x3A9450 || pc == 0x3A96D8 || pc == 0x3A7E0C ||
        pc == 0x3A81C4 || pc == 0x3A913C || pc == 0x3A93DC || pc == 0x3AA4A8;
}
bool omit_poll(const Cpu &c, std::uint32_t pc) {
    PollKey key{};
    auto &args = key.arguments;
    args[0] = c.r[after_pc(pc) ? 16 : 4].w[0];
    key.handle_readable = args[0] && !(args[0]&3) &&
        args[0] <= kRamSize-HandleSnapshot{}.raw.size();
    if (key.handle_readable) key.status = PS2_RAM[args[0]+1];
    std::array<std::uint32_t, 2> value{};
    if (pc == 0x3A7DD8 || pc == 0x3A7E0C) {
        // The real wrapper saves its output arguments in s1/s2. Raw a0/a1/a2
        // after the inner call are not a reconstructed return ABI.
        args[1] = c.r[pc == 0x3A7E0C ? 17 : 5].w[0];
        args[2] = c.r[pc == 0x3A7E0C ? 18 : 6].w[0];
        if (pc == 0x3A7E0C) {
            key.output_valid[0] = word(args[1], value[0]);
            key.output_valid[1] = word(args[2], value[1]);
        }
    } else if (after_pc(pc)) value[0] = c.r[2].w[0];
    PollState *state = nullptr;
    for (auto &s : poll_states)
        if (s.used && s.pc == pc && s.key.arguments[0] == args[0]) { state = &s; break; }
    if (!state) {
        for (auto &s : poll_states) if (!s.used) { state = &s; break; }
        if (!state) state = &poll_states[next_poll_state++ % poll_states.size()];
        *state = {};
    }
    const bool same_key = state->used && state->key == key;
    const bool repeat = same_key && state->value == value;
    auto changes = same_key ? state->clock_changes : 0;
    // Only advancing clock payloads are sampled. Status/loop/completion
    // changes, handles, GetTime pointers, readability and first baselines are
    // never sampled. CPU budget/ticker/unrelated registers are not poll keys.
    const bool clock = pc == 0x3A7E0C || pc == 0x3A81C4;
    const bool advancing = value[0] > state->value[0] && value[1] == state->value[1];
    if (clock && !repeat && !advancing) changes = 0; // rewind/wrap/second-output edge
    const bool sampled = !repeat && same_key && clock && advancing && ++changes % clock_sample_every;
    *state = {true, pc, key, value, changes};
    if (repeat) { ++loss.poll_coalesced; ++stats.dropped; return true; }
    if (sampled) { ++loss.clock_sampled; ++stats.dropped; return true; }
    return false;
}
bool admit(bool poll) {
    if (poll && (retained_polls == poll_capacity || stats.retained == events.size())) {
        ++loss.poll_capacity_dropped; ++stats.dropped; return false;
    }
    if (stats.retained == events.size()) {
        if (!retained_polls) { ++loss.control_capacity_dropped; ++stats.dropped; return false; }
        // Rare full-buffer control admission reclaims the oldest poll, keeping
        // surviving snapshots in ordinal order and the public span contiguous.
        auto first = std::find_if(events.begin(), events.end(), [](const Event &e) { return poll_pc(e.pc); });
        std::move(first+1, events.end(), first);
        --stats.retained; --retained_polls;
        ++loss.poll_evicted; ++stats.dropped;
    }
    if (poll) ++retained_polls;
    return true;
}
}
bool configure_trace(std::string_view sha, ClockProbe probe) {
    stats = {}; loss = {}; poll_states = {};
    next_poll_state = retained_polls = 0;
    stats.enabled = sha == retail_sha256;
    clock_probe = stats.enabled ? probe : nullptr;
    return stats.enabled;
}
void disable_trace() { stats.enabled = false; clock_probe = nullptr; }
Stats trace_stats() { return stats; }
std::span<const Event> trace_events() { return {events.data(), stats.retained}; }
void write_trace_json(std::ostream &out) {
    // Numeric output independent of the caller's formatting flags/locale.
    const auto number = [&](auto value) {
        char text[32]; auto r = std::to_chars(text, text+sizeof text, value);
        out.write(text, r.ptr-text);
    };
    const auto handle = [&](const HandleSnapshot &h) {
        out << "{\"address\":"; number(h.address);
        out << ",\"readable\":" << (h.valid ? "true" : "false") << ",\"raw_hex\":\"";
        if (h.valid) for (auto b : h.raw) { out.put("0123456789abcdef"[b>>4]); out.put("0123456789abcdef"[b&15]); }
        out << "\"}";
    };
    out << "{\"format\":\"at1-adxt-passive-v1\",\"elf_sha256\":\"" << retail_sha256 << "\",\"capacity\":";
    number(trace_capacity); out << ",\"observed\":"; number(stats.observed);
    out << ",\"dropped\":"; number(stats.dropped);
    out << ",\"retained\":"; number(stats.retained);
    out << ",\"capture\":{\"policy\":\"meaningful-polls-v1\",\"poll_capacity\":"; number(poll_capacity);
    out << ",\"clock_sample_every\":"; number(clock_sample_every);
    out << ",\"poll_state_capacity\":"; number(poll_states.size());
    out << "},\"loss\":{\"poll_coalesced\":"; number(loss.poll_coalesced);
    out << ",\"clock_sampled\":"; number(loss.clock_sampled);
    out << ",\"poll_capacity_dropped\":"; number(loss.poll_capacity_dropped);
    out << ",\"control_capacity_dropped\":"; number(loss.control_capacity_dropped);
    out << ",\"poll_evicted\":"; number(loss.poll_evicted);
    out << "},\"events\":[";
    bool comma = false;
    for (const auto &e : trace_events()) {
        if (comma) out.put(',');
        comma = true;
        out << "{\"ordinal\":"; number(e.ordinal); out << ",\"pc\":"; number(e.pc);
        out << ",\"clock\":{\"timeline_valid\":" << (e.clock.timeline_valid ? "true" : "false");
        out << ",\"pipe_valid\":" << (e.clock.pipe_valid ? "true" : "false");
        out << ",\"ee_ticks\":"; number(e.clock.ee_ticks);
        out << ",\"video_frame\":"; number(e.clock.video_frame);
        out << ",\"accepted_frames\":"; number(e.clock.accepted_frames);
        out << ",\"dropped_frames\":"; number(e.clock.dropped_frames);
        out << ",\"played_frames\":"; number(e.clock.played_frames);
        out << ",\"silence_frames\":"; number(e.clock.silence_frames);
        out << ",\"dry_events\":"; number(e.clock.dry_events);
        out << ",\"source_position_frames\":"; number(e.clock.source_position_frames);
        out << ",\"adma\":{\"valid\":" << (e.clock.adma_valid ? "true" : "false");
        out << ",\"epoch\":"; number(e.clock.adma_epoch);
        out << ",\"iop_cycles\":"; number(e.clock.adma_iop_cycles);
        out << ",\"output_frames\":"; number(e.clock.spu_output_frames);
        out << ",\"sink_frames\":"; number(e.clock.spu_sink_frames);
        const auto array = [&](const auto &values) {out.put('[');number(values[0]);out.put(',');number(values[1]);out.put(']');};
        out << ",\"accepted\":"; array(e.clock.adma_accepted);
        out << ",\"consumed\":"; array(e.clock.adma_consumed);
        out << ",\"queued\":"; array(e.clock.adma_queued);
        out << ",\"padding\":"; array(e.clock.adma_padding);
        out << ",\"discarded\":"; array(e.clock.adma_discarded);out.put('}');
        out << "},\"budget\":"; number(e.budget); out << ",\"cri_tick_raw\":"; number(e.cri_tick_raw);
        out << ",\"registers_u32\":[";
        for (unsigned i=0;i<32;++i) { if(i) out.put(','); number(e.registers[i]); }
        out << "],\"game_handles\":[";
        for (unsigned i=0;i<4;++i) { if(i) out.put(','); handle(e.game_handles[i]); }
        out << "],\"argument_handle\":"; handle(e.argument_handle);
        out << ",\"time_outputs\":[";
        for (unsigned i=0;i<2;++i) { if(i) out.put(','); if(e.time_output_valid[i]) number(e.time_outputs[i]); else out << "null"; }
        out << "]}";
    }
    out << "]}\n";
}
void observe(const Cpu &c, std::uint32_t pc) {
    if (!stats.enabled || !known_pc(pc)) return;
    const auto ordinal = stats.observed++;
    const bool poll = poll_pc(pc);
    if (poll) { if (omit_poll(c, pc)) return; }
    else poll_states = {}; // control boundary starts fresh poll baselines
    if (!admit(poll)) return;
    auto &e = events[stats.retained++]; e = {};
    if (clock_probe) e.clock = clock_probe();
    e.ordinal = ordinal; e.pc = pc; e.budget = c.budget;
    for (unsigned r = 0; r < 32; ++r) e.registers[r] = c.r[r].w[0];
    word(0x8D4B00, e.cri_tick_raw); // source GetTime's guest ticker, NOT samples/wall time
    for (unsigned i = 0; i < 4; ++i) {
        std::uint32_t address{};
        word(0xC40720+i*4, address); // game-created ADXT handles
        snapshot(e.game_handles[i], address);
    }
    // All post-inner wrapper labels still have the original handle in s0/r16;
    // raw r4 after the guest call is NOT the API handle.
    if (pc >= 0x390000) snapshot(e.argument_handle, c.r[after_pc(pc) ? 16 : 4].w[0]);
    if (pc == 0x3A7E0C) {
        e.time_output_valid[0] = word(c.r[17].w[0], e.time_outputs[0]);
        e.time_output_valid[1] = word(c.r[18].w[0], e.time_outputs[1]);
    }
}

namespace {
ReplacementProvider replacement_provider{};
void *replacement_context{};
ReplacementStats replacement_counters{};
enum class BindStage { Empty, Pending, Started, Reset, Bound };
struct ReplacementBinding {
    BindStage stage{};
    std::uint32_t h{},t{},d{},j{},archive{},member{},baseline{},total{},next{};
    bool looping{};
    LoopMapper mapper{};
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
void reject(ReplacementBinding &b) { b={};++replacement_counters.rejected; }
bool invoke_provider(const ReplacementRequest &r) {
    try{return replacement_provider(replacement_context,r);}catch(...){return false;}
}
bool normal_stereo(std::uint32_t d,bool looping=false) {
    return PS2_RAM[d+12]==3 && PS2_RAM[d+13]==4 && PS2_RAM[d+14]==2 && PS2_RAM[d+15]==18 &&
        get(d+16)==32 && get(d+20)==48000 && get(d+80)==2 && get(d+84)==18 && get(d+88)==32 &&
        get16(d+36)==(looping?1:0) && get16(d+152)==0 && get(d+180)==0 && get(d+192)==0 && get(d+232)==0 &&
        get(d+128)==0x398558 && get(d+132)==d && get(d+120)==0x3a1728;
}
}
bool configure_replacement(std::string_view sha,ReplacementProvider provider,void *context) {
    replacement_bindings={};replacement_counters={};
    replacement_provider=sha==retail_sha256?provider:nullptr;
    replacement_context=replacement_provider?context:nullptr;
    replacement_counters.enabled=replacement_provider!=nullptr;return replacement_counters.enabled;
}
void invalidate_replacement_bindings(){replacement_bindings={};}
ReplacementStats replacement_stats(){return replacement_counters;}
void replacement_observe(const Cpu &c,std::uint32_t pc) {
    if(!replacement_provider)return;
    // Preserve original instrumented memory writes while a debugger watch is active.
    if(g_watch_on){invalidate_replacement_bindings();return;}
    if(pc==0x3aa378) {
        const auto h=c.r[4].w[0];
        ReplacementBinding *slot=nullptr;
        for(auto &b:replacement_bindings)if(b.stage!=BindStage::Empty&&b.h==h){slot=&b;break;}
        if(!slot)for(auto &b:replacement_bindings)if(b.stage==BindStage::Empty){slot=&b;break;}
        if(!slot){++replacement_counters.rejected;return;}
        *slot={};slot->h=h;slot->archive=c.r[5].w[0];slot->member=c.r[6].w[0];
        if(slot->archive!=0 || slot->member>0x7fffffffu || !ownership(*slot,true)){reject(*slot);return;}
        for(auto &other:replacement_bindings)if(&other!=slot && other.stage!=BindStage::Empty &&
            (other.t==slot->t || other.d==slot->d || other.j==slot->j)) {reject(other);reject(*slot);return;}
        slot->stage=BindStage::Pending;return;
    }
    for(auto &b:replacement_bindings) {
        if(b.stage==BindStage::Empty)continue;
        if(pc==0x3a7968 && c.r[4].w[0]==b.h) {
            if(b.stage!=BindStage::Pending || c.r[31].w[0]!=0x3aa408)reject(b);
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
            if(!normal_stereo(d,b.looping)){reject(b);continue;}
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
            if(!invoke_provider(r)){reject(b);continue;}
            b.baseline=get(d+136);b.total=total;b.next=0;b.stage=BindStage::Bound;++replacement_counters.headers;continue;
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
        std::memcpy(replacement_left.data(),PS2_RAM+l,bytes);std::memcpy(replacement_right.data(),PS2_RAM+r,bytes);
        ReplacementRequest req{ReplacementPhase::Pcm,b.archive,b.member,48000,b.total,b.looping?mapped.source_frame:b.next,{},
            {replacement_left.data(),static_cast<std::size_t>(frames)},{replacement_right.data(),static_cast<std::size_t>(frames)},b.looping?b.mapper.start:0,b.looping?b.mapper.end:0};
        if(!invoke_provider(req)){reject(b);continue;}
        std::memcpy(PS2_RAM+l,replacement_left.data(),bytes);std::memcpy(PS2_RAM+r,replacement_right.data(),bytes);
        if(!b.looping)b.next+=static_cast<std::uint32_t>(frames);
        ++replacement_counters.blocks;replacement_counters.frames+=frames;
    }
}

// Retail ADX decoder's two-sample recurrence. Keep the original tail store,
// backedge/preemption, block framing, queue ownership and ADXT state machine.
// A false return is transactional: original generated instructions run unchanged.
bool decode_adx_pair(Cpu &c) {
    constexpr std::uint32_t code[]{0x91a30000u, 0x25ad0001u, 0x020e1018u, 0x00a0702du, 0x72252018u, 0x00031e00u, 0x00032f03u, 0x00031e03u, 0x00af2818u, 0x020ec018u, 0x00822021u, 0x3062000fu, 0x00042303u, 0x00021080u, 0x00852021u, 0x004b6021u, 0x00891021u, 0x28838000u, 0x0102102bu, 0x0324282au, 0x10400004u, 0x38630000u, 0x0325200bu, 0x24028000u, 0x0043200bu, 0x0080282du, 0x8d830000u, 0x02251018u, 0xa4c50000u, 0x006f2018u, 0x00a0702du, 0x24c60002u, 0x00581021u, 0x00021303u, 0x00442021u, 0x00891821u, 0x28828000u, 0x0103182bu, 0x0324282au, 0x10600004u, 0x384c0000u, 0x0325200bu, 0x24028000u, 0x004c200bu};
    constexpr std::int32_t nibble_table[]{0,1,2,3,4,5,6,7,-8,-7,-6,-5,-4,-3,-2,-1};
    const auto input=c.r[13].d[0], output=c.r[6].d[0];
    if (g_watch_on || input>=kRamSize || output<0x3e6d30 ||
        output>kRamSize-4 || (output&1) ||
        (output<0xa73708 && output+4>0xa736c8) ||
        c.r[11].d[0]!=0xa736c8 || c.r[8].d[0]!=65535 ||
        c.r[9].d[0]!=32768 || c.r[25].d[0]!=32767 ||
        c.r[15].d[0]<1 || c.r[15].d[0]>32768 ||
        c.budget < -2147483604 ||
        std::memcmp(PS2_RAM+0x3bfeb8,code,sizeof code) ||
        std::memcmp(PS2_RAM+0xa736c8,nibble_table,sizeof nibble_table)) return false;
    for (const unsigned r : {5u,14u,16u,17u})
        if (c.r[r].sd[0]<-32768 || c.r[r].sd[0]>32767) return false;
    // Explicit signed 32-bit wrapping matches EE ADDU even at predictor overflow.
    const auto signed32=[](std::uint32_t v) { return std::bit_cast<std::int32_t>(v); };
    const auto sum=[&](std::int32_t a,std::int32_t b) {
        return signed32(std::uint32_t(a)+std::uint32_t(b));
    };
    const auto shift12=[](std::int32_t v) {
        return std::int32_t(v>=0 ? v/4096 : -((-std::int64_t(v)+4095)/4096));
    };
    const auto set=[&](unsigned r,std::int32_t v){c.r[r].sd[0]=v;};
    const std::int32_t h1=c.r[5].sd[0], h2=c.r[14].sd[0];
    const std::int32_t c1=c.r[17].sd[0], c2=c.r[16].sd[0], scale=c.r[15].d[0];
    const unsigned packed=PS2_RAM[input];
    const std::int32_t hi=nibble_table[packed>>4], lo=nibble_table[packed&15];
    const auto first_raw=sum(shift12(sum(c1*h1,c2*h2)),hi*scale);
    const auto first=std::clamp(first_raw,-32768,32767);
    const auto second_raw=sum(shift12(sum(c1*first,c2*h1)),lo*scale);
    const auto second=std::clamp(second_raw,-32768,32767);
    const bool first_clip=first_raw<-32768 || first_raw>32767;
    const bool second_clip=second_raw<-32768 || second_raw>32767;
    const auto sample=std::int16_t(first);
    std::memcpy(PS2_RAM+output,&sample,sizeof sample);
    // Architectural scratch registers and both multiply pipelines survive the
    // shortcut exactly, not merely the ABI return value or generated PCM.
    const auto hilo=[&](unsigned pipe,std::int64_t product) {
        const auto bits=std::uint64_t(product);
        c.lo.sd[pipe]=signed32(std::uint32_t(bits));
        c.hi.sd[pipe]=signed32(std::uint32_t(bits>>32));
    };
    hilo(1,std::int64_t(c1)*h1);
    hilo(0,std::int64_t(lo)*scale);
    set(2,second_clip ? -32768 : std::int32_t(second_raw<-32768));
    c.r[3].d[0]=second_clip;
    set(4,second);
    c.r[5].d[0]=second_raw>32767;
    set(6,std::uint32_t(output)+2);
    c.r[12].d[0]=second_raw<-32768;
    set(13,std::uint32_t(input)+1);
    set(14,first);
    set(24,c2*h1);
    c.budget-=38+3*int(first_clip)+3*int(second_clip);
    return true;
}

// Stereo pair from the retail decoder selected by 0x3c06d8. The original tail
// writes the second samples and owns the loop/preemption and block transitions.
bool decode_adx_stereo_pair(Cpu &c) {
    constexpr std::uint32_t code[]{0x91e30000u,0x24a1018u,0x726d2018u,0x91e60012u,0x31e00u,0x1a0502du,0x32f03u,0x63600u,0xb72818u,0x36603u,0x822021u,0x3182000fu,0x61f03u,0x63603u,0x42303u,0x746018u,0x3c0300a7u,0x852821u,0x21080u,0x246336c8u,0x435821u,0xb61021u,0x28a38000u,0x2a2102bu,0x24a8818u,0x25ef0001u,0x305202au,0x38630000u,0x10400004u,0x30c9000fu,0x304280bu,0x24028000u,0x43280bu,0x2502018u,0x1c0802du,0x726e1018u,0xa0682du,0x26d1818u,0x2503818u,0x1a0502du,0x441021u,0x21303u,0x711821u,0x4c2821u,0x33303u,0xb61821u,0x28a28000u,0x2a3182bu,0x305202au,0x10600004u,0x384c0000u,0x304280bu,0x24028000u,0x4c280bu,0x8d6c0000u,0xa0702du,0x26e1018u,0x3c0500a7u,0x1972018u,0x24a536c8u,0x91880u,0xa72d0000u,0x651821u,0x1c0802du,0x471021u,0xa50e0000u,0xc42821u,0x8c660000u,0x26303u,0xb61021u,0x28a38000u,0x2a2102bu,0x27390002u,0x25080002u,0xd43018u,0x305202au,0x10400004u,0x38630000u,0x304280bu,0x24028000u,0x43280bu,0xa0682du,0x1862821u,0xb61021u,0x28a38000u,0x2a2102bu,0x305202au,0x10400004u,0x38630000u,0x304280bu,0x24028000u,0x43280bu};
    constexpr std::int32_t table[]{0,1,2,3,4,5,6,7,-8,-7,-6,-5,-4,-3,-2,-1};
    const auto input=c.r[15].d[0], left=c.r[25].d[0], right=c.r[8].d[0];
    const auto destination=[](std::uint64_t p) {
        return p>=0x3e6d30 && p<=kRamSize-4 && !(p&1) &&
            !(p<0xa73708 && p+4>0xa736c8);
    };
    if (g_watch_on || input>kRamSize-19 || !destination(left) || !destination(right) ||
        c.r[21].d[0]!=65535 || c.r[22].d[0]!=32768 || c.r[24].d[0]!=32767 ||
        c.budget < -2147483556 ||
        std::memcmp(PS2_RAM+0x3c04e8,code,sizeof code) ||
        std::memcmp(PS2_RAM+0xa736c8,table,sizeof table)) return false;
    for (unsigned r : {10u,13u,14u,16u,18u,19u})
        if (c.r[r].sd[0]<-32768 || c.r[r].sd[0]>32767) return false;
    for (unsigned r : {20u,23u})
        if (c.r[r].d[0]<1 || c.r[r].d[0]>32768) return false;
    const auto signed32=[](std::uint32_t v) { return std::bit_cast<std::int32_t>(v); };
    const auto sum=[&](std::int32_t a,std::int32_t b) {
        return signed32(std::uint32_t(a)+std::uint32_t(b));
    };
    const auto shift12=[](std::int32_t v) {
        return std::int32_t(v>=0 ? v/4096 : -((-std::int64_t(v)+4095)/4096));
    };
    const auto clamp=[](std::int32_t v){return std::clamp(v,-32768,32767);};
    const auto clips=[](std::int32_t v){return v<-32768 || v>32767;};
    const std::int32_t c1=c.r[19].sd[0], c2=c.r[18].sd[0];
    const std::int32_t lh1=c.r[13].sd[0], lh2=c.r[10].sd[0];
    const std::int32_t rh1=c.r[14].sd[0], rh2=c.r[16].sd[0];
    const std::int32_t ls=c.r[23].d[0], rs=c.r[20].d[0];
    const unsigned lb=PS2_RAM[input], rb=PS2_RAM[input+18];
    const auto l1raw=sum(shift12(sum(c1*lh1,c2*lh2)),table[lb>>4]*ls);
    const auto r1raw=sum(shift12(sum(c1*rh1,c2*rh2)),table[rb>>4]*rs);
    const auto l1=clamp(l1raw), r1=clamp(r1raw);
    const auto l2raw=sum(shift12(sum(c1*l1,c2*lh1)),table[lb&15]*ls);
    const auto r2prediction=shift12(sum(c1*r1,c2*rh1));
    const auto r2raw=sum(r2prediction,table[rb&15]*rs);
    const auto lsample=std::int16_t(l1), rsample=std::int16_t(r1);
    std::memcpy(PS2_RAM+left,&lsample,2);
    std::memcpy(PS2_RAM+right,&rsample,2);
    const auto set=[&](unsigned r,std::int32_t v){c.r[r].sd[0]=v;};
    const auto hilo=[&](unsigned pipe,std::int64_t product) {
        const auto bits=std::uint64_t(product);
        c.lo.sd[pipe]=signed32(std::uint32_t(bits));
        c.hi.sd[pipe]=signed32(std::uint32_t(bits>>32));
    };
    hilo(0,std::int64_t(table[rb&15])*rs);
    hilo(1,std::int64_t(c1)*rh1);
    set(2,clips(r2raw) ? -32768 : 0);
    c.r[3].d[0]=r2raw<-32768;
    c.r[4].d[0]=r2raw>32767;
    set(5,clamp(r2raw));
    set(6,table[rb&15]*rs);
    set(7,c2*rh1);
    set(8,std::uint32_t(right)+2);
    c.r[9].d[0]=rb&15;
    set(10,l1);
    set(11,0xa736c8+4*(lb&15));
    set(12,r2prediction);
    set(13,clamp(l2raw));
    set(14,r1);
    set(15,std::uint32_t(input)+1);
    set(16,r1);
    set(17,c2*lh1);
    set(25,std::uint32_t(left)+2);
    c.budget-=80+3*(int(clips(l1raw))+int(clips(r1raw))+int(clips(l2raw))+int(clips(r2raw)));
    return true;
}

namespace {
struct AdxHistory { std::int32_t newest, older; };
struct AdxCoefficients { std::int32_t newest, older; };
struct AdxBlockHeader {
    std::uint16_t scale, next_seed;
    bool end;
    static AdxBlockHeader read(const std::uint8_t *bytes, std::uint16_t seed,
                              std::int16_t multiplier, std::int16_t increment) {
        const unsigned header=(unsigned(bytes[0])<<8)|bytes[1];
        const auto next=std::int32_t(seed)*multiplier+std::int32_t(increment);
        return {std::uint16_t(((header^seed)&8191)+1),
                std::uint16_t(std::uint32_t(next)&32767),bool(header&32768)};
    }
};
struct AdxDecodedPair {
    std::int32_t first, second, raw_first, raw_second;
    std::int32_t old_newest, low_delta;
};
struct AdxDecodedBlock {
    std::array<std::int16_t,32> pcm;
    AdxHistory history;
    AdxDecodedPair final_pair;
    int cycles;
};
AdxDecodedBlock decode_adx_block(const std::uint8_t *payload, std::uint16_t scale,
                                AdxCoefficients coefficients, AdxHistory history) {
    const auto predict=[&](AdxHistory h) {
        const auto wrapped=std::bit_cast<std::int32_t>(
            std::uint32_t(coefficients.newest*h.newest)+
            std::uint32_t(coefficients.older*h.older));
        return std::int32_t(wrapped>=0 ? wrapped/4096 :
            -((-std::int64_t(wrapped)+4095)/4096));
    };
    const auto delta=[](unsigned nibble){return int(nibble)-int(nibble>=8)*16;};
    AdxDecodedBlock block{};
    block.cycles=24; // source header, scale/seed setup
    for(unsigned i=0;i<16;++i) {
        const auto old_newest=history.newest;
        const auto raw_first=predict(history)+delta(payload[i]>>4)*int(scale);
        const auto first=std::clamp(raw_first,-32768,32767);
        history={first,old_newest};
        const auto low=delta(payload[i]&15);
        const auto raw_second=predict(history)+low*int(scale);
        const auto second=std::clamp(raw_second,-32768,32767);
        history={second,first};
        block.pcm[2*i]=std::int16_t(first);
        block.pcm[2*i+1]=std::int16_t(second);
        block.final_pair={first,second,raw_first,raw_second,old_newest,low};
        block.cycles+=43+3*int(first!=raw_first)+3*int(second!=raw_second);
    }
    block.history=history;
    return block;
}
}

// Fast path for one complete mono block. A conservative cycle gate proves no
// source backedge can preempt; all less certain state keeps the original loop.
bool decode_adx_mono_block(Cpu &c) {
    constexpr std::uint32_t code[]{0x91a40001u,0x31a00u,0x7e1824u,0x832025u,0x42400u,0x42403u,0x30838000u,0x14600048u,0x140102du,0x96420000u,0x25ad0002u,0x34098000u,0x3408ffffu,0x563818u,0x821026u,0x30421fffu,0x24197fffu,0x244f0001u,0x26eb36c8u,0xf51821u,0x2407001eu,0x30637fffu,0xa6430000u,0x0u,0x91a30000u,0x25ad0001u,0x20e1018u,0xa0702du,0x72252018u,0x31e00u,0x32f03u,0x31e03u,0xaf2818u,0x20ec018u,0x822021u,0x3062000fu,0x42303u,0x21080u,0x852021u,0x4b6021u,0x891021u,0x28838000u,0x102102bu,0x324282au,0x10400004u,0x38630000u,0x325200bu,0x24028000u,0x43200bu,0x80282du,0x8d830000u,0x2251018u,0xa4c50000u,0x6f2018u,0xa0702du,0x24c60002u,0x581021u,0x21303u,0x442021u,0x891821u,0x28828000u,0x103182bu,0x324282au,0x10600004u,0x384c0000u,0x325200bu,0x24028000u,0x4c200bu,0x80282du,0x24e7fffeu,0xa4c50000u,0x4e1ffd0u,0x24c60002u};
    constexpr std::int32_t table[]{0,1,2,3,4,5,6,7,-8,-7,-6,-5,-4,-3,-2,-1};
    const auto input=c.r[13].d[0], output=c.r[6].d[0], seed_address=c.r[18].d[0];
    const auto mutable_ram=[](std::uint64_t p,unsigned size) {
        return p>=0x3e6d30 && p<=kRamSize-size && !(p&1) &&
            !(p<0xa73708 && p+size>0xa736c8);
    };
    const auto overlaps=[](std::uint64_t a,unsigned an,std::uint64_t b,unsigned bn) {
        return a<b+bn && b<a+an;
    };
    if (g_watch_on || c.budget<808 || input>kRamSize-18 || (input&1) ||
        !mutable_ram(output,64) || !mutable_ram(seed_address,2) ||
        overlaps(input,18,output,64) || overlaps(input,18,seed_address,2) ||
        overlaps(output,64,seed_address,2) ||
        c.r[30].sd[0]!=-256 || c.r[23].d[0]!=0xa70000 ||
        std::memcmp(PS2_RAM+0x3bfe58,code,sizeof code) ||
        std::memcmp(PS2_RAM+0xa736c8,table,sizeof table)) return false;
    for(unsigned r:{5u,14u,16u,17u,21u,22u})
        if(c.r[r].sd[0]<-32768 || c.r[r].sd[0]>32767) return false;
    std::uint16_t prefetched,seed;
    std::memcpy(&prefetched,PS2_RAM+input,2);
    if(c.r[3].d[0]!=prefetched) return false;
    std::memcpy(&seed,PS2_RAM+seed_address,2);
    const auto header=AdxBlockHeader::read(PS2_RAM+input,seed,
        std::int16_t(c.r[22].sd[0]),std::int16_t(c.r[21].sd[0]));
    if(header.end) return false;
    const AdxCoefficients coefficients{std::int32_t(c.r[17].sd[0]),std::int32_t(c.r[16].sd[0])};
    const auto block=decode_adx_block(PS2_RAM+input+2,header.scale,coefficients,
        {std::int32_t(c.r[5].sd[0]),std::int32_t(c.r[14].sd[0])});
    // All validation and computation complete before the first guest mutation.
    std::memcpy(PS2_RAM+seed_address,&header.next_seed,2);
    std::memcpy(PS2_RAM+output,block.pcm.data(),64);
    const auto &last=block.final_pair;
    const auto signed32=[](std::uint32_t v){return std::bit_cast<std::int32_t>(v);};
    const auto set=[&](unsigned r,std::int32_t v){c.r[r].sd[0]=v;};
    const auto hilo=[&](unsigned pipe,std::int64_t product) {
        const auto bits=std::uint64_t(product);
        c.lo.sd[pipe]=signed32(std::uint32_t(bits));
        c.hi.sd[pipe]=signed32(std::uint32_t(bits>>32));
    };
    hilo(0,std::int64_t(last.low_delta)*header.scale);
    hilo(1,std::int64_t(coefficients.newest)*last.old_newest);
    const bool clipped=last.second!=last.raw_second;
    set(2,clipped ? -32768 : 0);
    c.r[3].d[0]=clipped;
    set(4,last.second);
    set(5,block.history.newest);
    set(6,std::uint32_t(output)+64);
    set(7,-2);
    c.r[8].d[0]=65535;c.r[9].d[0]=32768;
    set(11,0xa736c8);
    c.r[12].d[0]=last.raw_second<-32768;
    set(13,std::uint32_t(input)+18);
    set(14,block.history.older);
    set(15,header.scale);
    set(24,coefficients.older*last.old_newest);
    set(25,32767);
    c.budget-=block.cycles;
    return true;
}

// One two-channel block, admitted only when all original inner backedges have
// nonnegative budget. The original outer loop still owns the next block.
bool decode_adx_stereo_block(Cpu &c) {
    constexpr std::uint32_t code[]{0x95e30000u,0x2406ff00u,0x91e40001u,0x31a00u,0x8fa50014u,0x661824u,0x832025u,0x51040u,0x42400u,0x42c03u,0x30a38000u,0x14600099u,0x8fa40014u,0x8fa20070u,0x8fa60010u,0x94430000u,0xc00013u,0x8fa6000cu,0x41040u,0x70662000u,0xa31826u,0x30631fffu,0x2405ff00u,0x24770001u,0x8fa30070u,0x30867fffu,0xa4660000u,0x95e30012u,0x91e40013u,0x31a00u,0x651824u,0x832025u,0x42400u,0x42c03u,0x30a38000u,0x14600081u,0x8fa30010u,0x25ef0002u,0x8fa40070u,0x34168000u,0x600013u,0x8fa3000cu,0x3415ffffu,0x24187fffu,0x70661000u,0xa61826u,0x30631fffu,0x241e001eu,0x24740001u,0x30427fffu,0xa4820000u,0x0u,0x91e30000u,0x24a1018u,0x726d2018u,0x91e60012u,0x31e00u,0x1a0502du,0x32f03u,0x63600u,0xb72818u,0x36603u,0x822021u,0x3182000fu,0x61f03u,0x63603u,0x42303u,0x746018u,0x3c0300a7u,0x852821u,0x21080u,0x246336c8u,0x435821u,0xb61021u,0x28a38000u,0x2a2102bu,0x24a8818u,0x25ef0001u,0x305202au,0x38630000u,0x10400004u,0x30c9000fu,0x304280bu,0x24028000u,0x43280bu,0x2502018u,0x1c0802du,0x726e1018u,0xa0682du,0x26d1818u,0x2503818u,0x1a0502du,0x441021u,0x21303u,0x711821u,0x4c2821u,0x33303u,0xb61821u,0x28a28000u,0x2a3182bu,0x305202au,0x10600004u,0x384c0000u,0x304280bu,0x24028000u,0x4c280bu,0x8d6c0000u,0xa0702du,0x26e1018u,0x3c0500a7u,0x1972018u,0x24a536c8u,0x91880u,0xa72d0000u,0x651821u,0x1c0802du,0x471021u,0xa50e0000u,0xc42821u,0x8c660000u,0x26303u,0xb61021u,0x28a38000u,0x2a2102bu,0x27390002u,0x25080002u,0xd43018u,0x305202au,0x10400004u,0x38630000u,0x304280bu,0x24028000u,0x43280bu,0xa0682du,0x1862821u,0xb61021u,0x28a38000u,0x2a2102bu,0x305202au,0x10400004u,0x38630000u,0x304280bu,0x24028000u,0x43280bu,0xa0702du,0x27defffeu,0xa72d0000u,0x27390002u,0xa50e0000u,0x7c1ff9eu,0x25080002u};
    constexpr std::int32_t table[]{0,1,2,3,4,5,6,7,-8,-7,-6,-5,-4,-3,-2,-1};
    const auto input=c.r[15].d[0], left=c.r[25].d[0], right=c.r[8].d[0], stack=c.r[29].d[0];
    const auto mutable_ram=[](std::uint64_t p,unsigned size) {
        return p>=0x3e6d30 && p<=kRamSize-size && !(p&1) &&
            !(p<0xa73708 && p+size>0xa736c8);
    };
    const auto overlaps=[](std::uint64_t a,unsigned an,std::uint64_t b,unsigned bn) {
        return a<b+bn && b<a+an;
    };
    if (g_watch_on || c.budget<1636 || input>kRamSize-36 || (input&1) ||
        stack>kRamSize-116 || (stack&3) ||
        !mutable_ram(left,64) || !mutable_ram(right,64) ||
        overlaps(input,36,left,64) || overlaps(input,36,right,64) ||
        overlaps(left,64,right,64) ||
        std::memcmp(PS2_RAM+0x3c0418,code,sizeof code) ||
        std::memcmp(PS2_RAM+0xa736c8,table,sizeof table)) return false;
    for(unsigned r:{10u,13u,14u,16u,18u,19u})
        if(c.r[r].sd[0]<-32768 || c.r[r].sd[0]>32767) return false;
    std::uint32_t seed_address;
    std::int32_t multiplier,increment;
    std::memcpy(&seed_address,PS2_RAM+stack+112,4);
    std::memcpy(&multiplier,PS2_RAM+stack+12,4);
    std::memcpy(&increment,PS2_RAM+stack+16,4);
    if(!mutable_ram(seed_address,2) || overlaps(seed_address,2,input,36) ||
        overlaps(seed_address,2,left,64) || overlaps(seed_address,2,right,64) ||
        overlaps(seed_address,2,stack,116) ||
        multiplier<-32768 || multiplier>32767 || increment<-32768 || increment>32767)
        return false;
    std::uint16_t seed;
    std::memcpy(&seed,PS2_RAM+seed_address,2);
    const auto lh=AdxBlockHeader::read(PS2_RAM+input,seed,std::int16_t(multiplier),std::int16_t(increment));
    const auto rh=AdxBlockHeader::read(PS2_RAM+input+18,lh.next_seed,std::int16_t(multiplier),std::int16_t(increment));
    if(lh.end || rh.end) return false;
    const AdxCoefficients coefficients{std::int32_t(c.r[19].sd[0]),std::int32_t(c.r[18].sd[0])};
    const auto l=decode_adx_block(PS2_RAM+input+2,lh.scale,coefficients,
        {std::int32_t(c.r[13].sd[0]),std::int32_t(c.r[10].sd[0])});
    const auto r=decode_adx_block(PS2_RAM+input+20,rh.scale,coefficients,
        {std::int32_t(c.r[14].sd[0]),std::int32_t(c.r[16].sd[0])});
    const unsigned left_low=PS2_RAM[input+17]&15, right_low=PS2_RAM[input+35]&15;
    std::memcpy(PS2_RAM+seed_address,&rh.next_seed,2);
    std::memcpy(PS2_RAM+left,l.pcm.data(),64);
    std::memcpy(PS2_RAM+right,r.pcm.data(),64);
    const auto &last=r.final_pair;
    const auto signed32=[](std::uint32_t v){return std::bit_cast<std::int32_t>(v);};
    const auto set=[&](unsigned reg,std::int32_t v){c.r[reg].sd[0]=v;};
    const auto hilo=[&](unsigned pipe,std::int64_t product) {
        const auto bits=std::uint64_t(product);
        c.lo.sd[pipe]=signed32(std::uint32_t(bits));
        c.hi.sd[pipe]=signed32(std::uint32_t(bits>>32));
    };
    hilo(0,std::int64_t(last.low_delta)*rh.scale);
    hilo(1,std::int64_t(coefficients.newest)*last.old_newest);
    set(2,last.second!=last.raw_second ? -32768 : 0);
    c.r[3].d[0]=last.raw_second<-32768;
    c.r[4].d[0]=last.raw_second>32767;
    set(5,last.second);
    set(6,last.low_delta*rh.scale);
    set(7,coefficients.older*last.old_newest);
    set(8,std::uint32_t(right)+64);
    c.r[9].d[0]=right_low;
    set(10,l.history.older);
    set(11,0xa736c8+4*left_low);
    set(12,last.raw_second-last.low_delta*rh.scale);
    set(13,l.history.newest);
    set(14,r.history.newest);
    set(15,std::uint32_t(input)+18);
    set(16,r.history.older);
    set(17,coefficients.older*l.final_pair.old_newest);
    set(20,rh.scale);
    c.r[21].d[0]=65535;c.r[22].d[0]=32768;
    set(23,lh.scale);set(24,32767);
    set(25,std::uint32_t(left)+64);
    set(30,-2);
    // Mono typed blocks include 2*24 header cycles and 2*43 per pair;
    // stereo source has 52 header cycles and 87 per two-channel pair.
    c.budget-=l.cycles+r.cycles+20;
    return true;
}
}

namespace ps2::at1_native_music {
namespace {
constexpr std::uint32_t lm_header=0x3a1608,lm_pre=0x399688,lm_post=0x3a1d44,
 lm_intro=0x3aa980,lm_intro_done=0x3aaa08,lm_repeat=0x3aaa38,lm_restored=0x3aaba0,lm_wrapped=0x3aabb0;
}
LoopMapping LoopMapper::consume(const LoopCapture &e) {
 const auto fail=[&](){phase=LoopMapPhase::Rejected;pending=false;return LoopMapping{};};
 const auto &t=e.t_values;const auto &d=e.d_values;const auto &h=e.h_values;const auto &j=e.j_values;
 if(phase==LoopMapPhase::Rejected)return {};
 if(e.reason!=0&&e.reason!=5)return fail();
 if(phase==LoopMapPhase::Empty){
  if(e.pc!=lm_header || !e.generation || e.archive!=0 || !e.header_hash ||
     (e.header_version!=3&&e.header_version!=4) || e.header_bytes<(e.header_version==3?48u:60u) ||
     e.header_bytes>4096 || d[14]!=1 || d[20]!=0x12020403 ||
     d[16]!=48000 || d[17]!=32 || d[18]!=2 || d[19]!=18 ||
     !d[2] || d[2]>=d[4] || d[4]>d[0] || d[2]%32 ||
     std::uint64_t(e.header_bytes)+std::uint64_t(d[2]/32)*36!=d[3] ||
     std::uint64_t(e.header_bytes)+((std::uint64_t(d[4])+31)/32)*36!=d[5] ||
     t[0] || t[2] || t[4] || d[11])return fail();
  generation=e.generation;archive=e.archive;member=e.member;owners={e.h,e.t,e.d,e.j};
  // Start must be block aligned; end is an exact visible-frame boundary.
  // Compressed end bytes include its final padded block; total is never rounded.
  total=d[0];start=d[2];end=d[4];start_byte=d[3];end_byte=d[5];baseline=d[10];
  phase=LoopMapPhase::Intro;return {};
 }
 if(e.generation!=generation || e.archive!=archive || e.member!=member ||
    std::array<std::uint32_t,4>{e.h,e.t,e.d,e.j}!=owners ||
    d[0]!=total || d[2]!=start || d[3]!=start_byte || d[4]!=end || d[5]!=end_byte ||
    d[14]!=1 || d[20]!=0x12020403 || d[16]!=48000 || d[17]!=32 || d[18]!=2 || d[19]!=18)
  return fail();
 const auto counters=[&](){return std::uint64_t(baseline)+published<=0xffffffffu&&
    d[10]==baseline+published&&t[0]==published;};
 const auto reset_segment=[&](){return t[2]==start&&t[3]==end-start&&!t[4]&&t[5]==start_byte;};
 const auto callback=[&](){return t[6]==lm_repeat&&t[7]==owners[0];};
 if(e.pc==lm_pre){
  const bool intro=phase==LoopMapPhase::Intro;
  const auto limit=intro?start:end-start;
  const std::uint64_t decoded=std::uint64_t(j[2]/2)*32;
  const std::uint64_t available=segment<limit?limit-segment:0;
  const auto frames=std::min(decoded,available);
  if((!intro&&phase!=LoopMapPhase::Body)||pending||!counters()||d[11]||
     t[2]!=cursor||t[4]!=segment||t[3]!=limit||segment>=limit||
     t[6]!=(intro?lm_intro:lm_repeat)||t[7]!=owners[0]||
     j[0]!=3||j[1]!=2||!j[2]||(j[2]&1)||j[2]>j[3]||!frames||decoded>8192||
     decoded>((available+31)/32)*32||frames!=std::min(decoded,std::uint64_t(d[9]))||
     std::uint64_t(baseline)+published+frames>0xffffffffu||
     std::uint64_t(t[1])+std::uint64_t(j[2])*18>0xffffffffu||
     std::uint64_t(t[5])+std::uint64_t(j[2])*18>0xffffffffu||
     // The intro consumes compressed bytes too. A changed source byte cursor
     // must not be hidden by still-plausible frame/publication counters.
     t[5]!=(intro ? std::uint64_t(start_byte)-std::uint64_t(start/32)*36 : std::uint64_t(start_byte))+
              std::uint64_t(segment/32)*36)return fail();
  pending=true;pending_frames=static_cast<std::uint32_t>(frames);pending_bytes=j[2]*18;
  before_bytes=t[1];before_source_bytes=t[5];
  return {true,cursor,pending_frames}; // mapping only; caller must enforce source binding and memory bounds
 }
 if(e.pc==lm_post){
  if(!pending||t[0]!=std::uint64_t(published)+pending_frames||
     d[10]!=std::uint64_t(baseline)+published+pending_frames||d[11]||
     t[2]!=std::uint64_t(cursor)+pending_frames||t[4]!=std::uint64_t(segment)+pending_frames||
     t[1]!=std::uint64_t(before_bytes)+pending_bytes||t[5]!=std::uint64_t(before_source_bytes)+pending_bytes)
   return fail();
  published+=pending_frames;cursor+=pending_frames;segment+=pending_frames;
  ++publication_pairs;pending=false;return {};
 }
 if(pending||!counters())return fail();
 if(e.pc==lm_intro){
  if(phase!=LoopMapPhase::Intro||cursor!=start||segment!=start||
     t[2]!=start||t[3]!=start||t[4]!=start)return fail();
  saved_history=e.current_history_hash;phase=LoopMapPhase::IntroTransition;return {};
 }
 if(e.pc==lm_intro_done){
  if(phase!=LoopMapPhase::IntroTransition||!reset_segment()||
     e.saved_history_hash!=saved_history||e.current_history_hash!=saved_history)return fail();
  phase=LoopMapPhase::Body;segment=0;return {};
 }
 if(e.pc==lm_repeat){
  if(phase!=LoopMapPhase::Body||cursor!=end||segment!=end-start||
     t[2]!=end||t[3]!=end-start||t[4]!=end-start||t[5]!=end_byte||!callback()||
     h[0]<1||h[0]>3||((h[0]==2||h[0]==3)&&!h[1])||
     e.saved_history_hash!=saved_history||h[2]==0xffffffffu)return fail();
  loop_count=h[2];phase=LoopMapPhase::RepeatTransition;return {};
 }
 if(e.pc==lm_restored){
  if(phase!=LoopMapPhase::RepeatTransition||!reset_segment()||!callback()||h[2]!=loop_count||
     e.saved_history_hash!=saved_history||e.current_history_hash!=saved_history)return fail();
  phase=LoopMapPhase::Restored;return {};
 }
 if(e.pc==lm_wrapped){
  if(phase!=LoopMapPhase::Restored||!reset_segment()||!callback()||h[2]!=loop_count+1||
     e.saved_history_hash!=saved_history||e.current_history_hash!=saved_history)return fail();
  phase=LoopMapPhase::Body;cursor=start;segment=0;++wraps;return {};
 }
 return fail();
}

namespace {
struct LoopOwner {std::uint32_t h{},t{},d{},j{},archive{},member{};std::uint64_t generation{};bool pending{};std::uint32_t boundary_budget{};LoopMapper mapper{};};
std::array<LoopOwner,4> loop_owners{};
std::array<LoopCapture,256> loop_records{};
LoopCaptureStats loop_stats{};
std::uint64_t loop_generation{};
std::size_t loop_sample_count{},loop_control_count{};
bool loop_range(std::uint32_t p,std::uint32_t n){return p&&!(p&3)&&p<=kRamSize-n;}
std::uint32_t loop_u32(std::uint32_t p){std::uint32_t v;std::memcpy(&v,PS2_RAM+p,4);return v;}
std::uint16_t loop_u16(std::uint32_t p){std::uint16_t v;std::memcpy(&v,PS2_RAM+p,2);return v;}
bool loop_chain(LoopOwner &o,bool initial=false){
 if(!loop_range(o.h,200))return false;
 auto t=loop_u32(o.h+4);if(!loop_range(t,168))return false;
 auto d=loop_u32(t+4);if(!loop_range(d,260))return false;
 auto j=loop_u32(d+8);if(!loop_range(j,60))return false;
 const std::uint32_t p[]={o.h,t,d,j},n[]={200,168,260,60};
 for(unsigned a=0;a<4;++a)for(unsigned b=a+1;b<4;++b)
  if(p[a]<p[b]+n[b]&&p[b]<p[a]+n[a])return false;
 if(!initial&&(o.t!=t||o.d!=d||o.j!=j))return false;
 for(const auto &other:loop_owners)if(&other!=&o&&other.h&&(other.t==t||other.d==d||other.j==j))return false;
 o.t=t;o.d=d;o.j=j;return true;
}
bool loop_sample(std::uint32_t pc,std::uint32_t reason=0){return (pc==0x399688||pc==0x3a1d44)&&reason!=5;}
void loop_push(LoopCapture e){e.sequence=++loop_stats.observed;
 if(loop_sample(e.pc,e.reason)){
  if(loop_sample_count==128){
   std::size_t oldest=loop_records.size();
   for(std::size_t i=0;i<loop_stats.retained;++i)if(loop_sample(loop_records[i].pc,loop_records[i].reason)&&
      (oldest==loop_records.size()||loop_records[i].sequence<loop_records[oldest].sequence))oldest=i;
   loop_records[oldest]=e;++loop_stats.evicted;return;
  }++loop_sample_count;
 }else{if(loop_control_count==128){++loop_stats.dropped;return;}++loop_control_count;}
 loop_records[loop_stats.retained++]=e;
}
void loop_preserve_boundary_tail(std::uint64_t generation){
 for(unsigned count=0;count<2;++count){
  std::size_t newest=loop_records.size();
  for(std::size_t i=0;i<loop_stats.retained;++i)if(loop_records[i].generation==generation&&loop_sample(loop_records[i].pc,loop_records[i].reason)&&
    (newest==loop_records.size()||loop_records[i].sequence>loop_records[newest].sequence))newest=i;
  if(newest==loop_records.size())return;
  if(loop_control_count==128){++loop_stats.dropped;return;}
  loop_records[newest].reason=5;--loop_sample_count;++loop_control_count;
 }
}
std::uint64_t history_hash(const std::array<std::uint16_t,7>&v){
 std::uint64_t hash=14695981039346656037ull;
 for(auto x:v)for(unsigned b=0;b<2;++b){hash^=(x>>(8*b))&255;hash*=1099511628211ull;}
 return hash;
}
}
bool configure_loop_capture(std::string_view sha,bool enable){
 loop_owners={};loop_records={};loop_stats={};loop_generation=0;loop_sample_count=loop_control_count=0;
 loop_stats.enabled=enable&&sha==retail_sha256;loop_capture_enabled=loop_stats.enabled;return loop_stats.enabled;
}
void disable_loop_capture(){loop_capture_enabled=false;loop_stats.enabled=false;loop_owners={};}
LoopCaptureStats loop_capture_stats(){return loop_stats;}
std::span<const LoopCapture> loop_capture_events(){return {loop_records.data(),loop_stats.retained};}
void invalidate_loop_capture_owners(){
 loop_owners={};if(loop_stats.enabled){LoopCapture e{};e.reason=3;loop_push(e);}
}
void loop_capture_observe(const Cpu&c,std::uint32_t pc){
 if(!loop_stats.enabled)return;
 if(pc==0x3aa378){
  const auto h=c.r[4].w[0];
  // Music archive only: voice/SSE activity must not exhaust loop witnesses.
  if(c.r[5].w[0]!=0){for(auto &o:loop_owners)if(o.h&&o.h==h){
   LoopCapture e{};e.pc=pc;e.reason=2;e.h=o.h;e.generation=o.generation;e.archive=o.archive;e.member=o.member;loop_push(e);o={};
  }return;}
  LoopOwner *o=nullptr;
  for(auto &x:loop_owners)if(x.h==h&&h)o=&x;
  if(!o)for(auto &x:loop_owners)if(!x.h){o=&x;break;}
  if(!o){LoopCapture e{};e.pc=pc;e.reason=4;loop_push(e);return;}
  *o={h,0,0,0,c.r[5].w[0],c.r[6].w[0],++loop_generation,true};
  if(!loop_chain(*o,true)){LoopCapture e{};e.pc=pc;e.h=h;e.reason=1;loop_push(e);*o={};}return;
 }
 if(pc==0x3a7968){for(auto &o:loop_owners)if(o.h&&o.h==c.r[4].w[0]){
  if(o.pending&&c.r[31].w[0]==0x3aa408)return;
  LoopCapture e{};e.pc=pc;e.h=o.h;e.generation=o.generation;e.reason=2;loop_push(e);o={};}return;}
 if(pc==0x3aa4a8){for(auto &o:loop_owners)if(o.h==c.r[16].w[0]){
  if(!loop_chain(o)||PS2_RAM[o.h+1]!=1||c.r[17].w[0]!=o.archive||c.r[18].w[0]!=o.member)o={};else o.pending=false;}return;}
 if(pc==0x3aa3ac){for(auto &o:loop_owners)if(o.pending)o={};return;}
 std::uint32_t h=0,t=0,d=0;
 switch(pc){case 0x3a1608:t=c.r[19].w[0];break;case 0x399688:d=c.r[16].w[0];break;
 case 0x3a1d44:t=c.r[18].w[0];break;case 0x3aa980:case 0x3aaa38:h=c.r[4].w[0];break;
 case 0x3aaa08:h=c.r[18].w[0];break;case 0x3aaba0:case 0x3aabb0:h=c.r[17].w[0];break;default:return;}
 for(auto &o:loop_owners){if(!o.h||o.pending||!((h&&h==o.h)||(t&&t==o.t)||(d&&d==o.d)))continue;
  LoopCapture e{};e.pc=pc;e.h=o.h;e.t=o.t;e.d=o.d;e.j=o.j;e.generation=o.generation;e.archive=o.archive;e.member=o.member;
  if(!loop_chain(o)||loop_u32(o.d+124)!=o.t){e.reason=1;loop_push(e);o={};return;}
  if(pc==0x3a1608 && loop_range(c.r[29].w[0],8)) {
   const auto sp=c.r[29].w[0],n=c.r[17].w[0],p=loop_u32(sp);
   if(n>=24&&n<=4096&&n<=loop_u32(sp+4)&&p&&p<=kRamSize-n) {
    e.header_bytes=n;e.header_version=PS2_RAM[p+18];e.header_hash=14695981039346656037ull;
    for(unsigned i=0;i<n;++i){e.header_hash^=PS2_RAM[p+i];e.header_hash*=1099511628211ull;}
   }
  }
  const std::uint32_t ho[]={76,80,140,144,196},to[]={44,48,52,60,64,68,72,76},dd[]={24,32,40,44,48,52,72,76,104,112,136,140,144,148},jo[]={12,20,16,28,32,36};
  e.h_values[0]=PS2_RAM[o.h+2];e.h_values[1]=PS2_RAM[o.h+108];
  for(unsigned i=0;i<5;++i)e.h_values[i+2]=loop_u32(o.h+ho[i]);
  for(unsigned i=0;i<8;++i)e.t_values[i]=loop_u32(o.t+to[i]);
  for(unsigned i=0;i<14;++i)e.d_values[i]=loop_u32(o.d+dd[i]);
  e.d_values[14]=loop_u16(o.d+36);e.d_values[15]=loop_u16(o.d+38);
  e.d_values[16]=loop_u32(o.d+20);e.d_values[17]=loop_u32(o.d+16);e.d_values[18]=loop_u32(o.d+80);e.d_values[19]=loop_u32(o.d+84);e.d_values[20]=loop_u32(o.d+12);
  for(unsigned i=0;i<6;++i)e.j_values[i]=loop_u32(o.j+jo[i]);
  e.saved_history_hash=history_hash({loop_u16(o.d+166),loop_u16(o.d+168),loop_u16(o.d+170),loop_u16(o.d+172),loop_u16(o.d+174),loop_u16(o.d+176),loop_u16(o.d+178)});
  e.current_history_hash=history_hash({loop_u16(o.j+52),loop_u16(o.j+54),loop_u16(o.j+56),loop_u16(o.j+40),loop_u16(o.j+44),loop_u16(o.j+42),loop_u16(o.j+46)});
  if(pc==0x3aa980||pc==0x3aaa38)loop_preserve_boundary_tail(o.generation);
  if(loop_sample(pc)&&o.boundary_budget){e.reason=5;--o.boundary_budget;}
  if(pc==0x3a1608||pc==0x3aaa08||pc==0x3aabb0)o.boundary_budget=4;
  const auto mapped=o.mapper.consume(e);e.mapping_state=static_cast<std::uint32_t>(o.mapper.phase);
  if(mapped.candidate){e.mapping_frame=mapped.source_frame;e.mapping_frames=mapped.frames;}
  loop_push(e);return;
 }
}
void write_loop_capture_json(std::ostream&out){
 out<<"{\"format\":\"at1-loop-capture-v1\",\"boot_elf_sha256\":\""<<retail_sha256<<"\",\"reason_codes\":{\"0\":\"snapshot\",\"1\":\"invalid_owner\",\"2\":\"stop\",\"3\":\"timeline_discontinuity\",\"4\":\"owner_capacity\",\"5\":\"boundary_snapshot\"},\"field_offsets\":{\"h\":[2,108,76,80,140,144,196],\"t\":[44,48,52,60,64,68,72,76],\"d\":[24,32,40,44,48,52,72,76,104,112,136,140,144,148,36,38,20,16,80,84,12],\"j\":[12,20,16,28,32,36]},\"observed\":"<<loop_stats.observed<<",\"dropped\":"<<loop_stats.dropped<<",\"evicted_samples\":"<<loop_stats.evicted<<",\"records\":[";
 std::array<std::size_t,256> order{};
 for(std::size_t i=0;i<loop_stats.retained;++i)order[i]=i;
 std::sort(order.begin(),order.begin()+loop_stats.retained,[](auto a,auto b){return loop_records[a].sequence<loop_records[b].sequence;});
 bool first=true;for(std::size_t i=0;i<loop_stats.retained;++i){const auto&e=loop_records[order[i]];
  if(!first)out<<',';
  first=false;
  out<<"{\"sequence\":"<<e.sequence<<",\"generation\":"<<e.generation<<",\"pc\":"<<e.pc<<",\"reason\":"<<e.reason<<",\"archive\":"<<e.archive<<",\"member\":"<<e.member<<",\"owners\":["<<e.h<<','<<e.t<<','<<e.d<<','<<e.j<<']';
  auto array=[&](const char*name,const auto&values){out<<",\""<<name<<"\":[";bool f=true;for(auto v:values){if(!f)out<<',';f=false;out<<v;}out<<']';};
  array("h",e.h_values);array("t",e.t_values);array("d",e.d_values);array("j",e.j_values);
  out<<",\"shadow_mapping\":{\"state\":"<<e.mapping_state<<",\"source_frame\":"<<e.mapping_frame<<",\"frames\":"<<e.mapping_frames<<",\"replacement_allowed\":false}";
  out<<",\"header\":{\"bytes\":"<<e.header_bytes<<",\"version\":"<<e.header_version<<",\"hash\":"<<e.header_hash<<"},\"saved_history_hash\":"<<e.saved_history_hash<<",\"current_history_hash\":"<<e.current_history_hash<<'}';
 }out<<"]}\n";
}

}
