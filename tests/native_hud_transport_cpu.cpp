// The included fixture is generated from the actual DMA deliver, GIF walker,
// GsSink and queue-owner functions. Only the queue storage and GS/GPU boundary
// are stand-ins. GS writes model PRIM/count/XYZ insertion and retirement.
#define AT1_PACKET_TRANSPORT_HELPERS_ONLY
#include "native_packet_transport_runtime.hpp"

namespace hud_test {
namespace hud=at1::hud_packets;
namespace native=at1::native_packets;
using Bytes=std::vector<std::uint8_t>;
using Vertex=hud::Vertex;
unsigned assertions=0,scenarios=0;
void expect(bool yes,const char *why) {
    ++assertions;
    if(!yes)throw std::runtime_error(std::string(why)+" scenario="+std::to_string(scenarios));
}
std::uint64_t xyz(unsigned x,unsigned y) {return (1728ull+x)*16|((1824ull+y)*16<<16);}
void put(Bytes &p,unsigned at,std::uint64_t value) {std::memcpy(p.data()+at,&value,8);}
std::uint64_t get(std::span<const std::uint8_t> p,unsigned at) {std::uint64_t value;std::memcpy(&value,p.data()+at,8);return value;}
Bytes reglist(std::uint64_t regs,std::initializer_list<std::uint64_t> values) {
    Bytes p(16+(values.size()+1)/2*16);
    put(p,0,0x8001ull|(1ull<<58)|(std::uint64_t(values.size()&15)<<60));put(p,8,regs);
    unsigned at=16;for(auto value:values){put(p,at,value);at+=8;}return p;
}
Bytes bar() {return reglist(0x5510,{0x46,0x3f800000807f3f1full,xyz(20,30),xyz(100,38)});}
Vertex witness(unsigned offset,std::uint64_t actual,unsigned index=0,hud::Family family=hud::Family::encounter) {
    Vertex v{};v.offset=offset;v.owner=0x2e75c0;v.family=family;
    v.original=xyz(index?90:10,index?38:30);v.actual=actual;v.frame=77;
    v.display={1920,1080,3840,2160,9};return v;
}
void fresh_hud(unsigned mode) {
    fresh(mode);++scenarios;hud::enabled.store(true);
    expect(hud::active==nullptr,"HUD scope leaked across transfer");
}
void copy_source(unsigned bank,std::span<const std::uint8_t> p) {
    ps2::scratch_revision::written(bank,unsigned(p.size()));std::memcpy(ps2::g_spr+bank,p.data(),p.size());
}
void stage_vertex(const Vertex &v) {expect(hud::stage(v),"authentic endpoint refused at producer");}
void stage_pair(unsigned bank,std::span<const std::uint8_t> p,unsigned first,unsigned second,
                hud::Family family=hud::Family::encounter) {
    stage_vertex(witness(bank+first,get(p,first),0,family));
    stage_vertex(witness(bank+second,get(p,second),1,family));
}
std::vector<ps2::gs::HudWrite> ordinary_pairs() {
    std::vector<ps2::gs::HudWrite> result;
    for(const auto &w:ps2::gs::hud_writes)if(w.pair && w.reg==5)result.push_back(w);
    return result;
}
void assert_no_scope() {
    expect(ordinary_pairs().empty() && ps2::gs::caption_hud.empty(),"fallback acquired HUD ownership");
    expect(hud::active==nullptr,"fallback retained a live scope");
}
void check_pair(const ps2::gs::HudWrite &w,std::uint64_t first,std::uint64_t second) {
    expect(w.reg==5 && w.before==1,"HUD scope was not confined to second XYZ2");
    expect(w.pair->first.actual==first && w.pair->second.actual==second && w.value==second,
           "immutable endpoint values changed during queue transport");
    expect(w.pair->first.original==xyz(10,30) && w.pair->second.original==xyz(90,38) &&
           w.pair->first.owner==0x2e75c0 && w.pair->first.frame==77 &&
           w.pair->first.display==at1::ui_coordinates::DisplayMetrics{1920,1080,3840,2160,9},
           "source owner/frame/display/original positions were not value-owned");
}
void immutable_and_short_packets() {
    const auto p=bar();expect(p.size()==48,"bar fixture is not shorter than a caption");
    for(unsigned mode=0;mode<3;++mode)for(unsigned bank:{0u,8192u}) {
        fresh_hud(mode);copy_source(bank,p);stage_pair(bank,p,32,40);
        ps2::dma_fixture::deliver(2,0x80000000u|bank,3);
        if(mode) {
            const auto &queue=mode==2?ps2::gs::queue::vu_messages:ps2::gs::queue::render_messages;
            expect(queue.size()==1 && queue.front().type==ps2::gs::queue::kGifNative,"short bar lost its owned envelope");
            const auto &item=queue.front();Message m;
            expect(item.bytes.size()==p.size()+sizeof(native::WireClaims)+2*sizeof(Vertex),"short bar copied idle metadata capacity");
            expect(native::decode(item.arg1,item.bytes,m),"short bar queue framing could not be decoded");
            expect(m.qwc==3 && !m.claim_count && m.hud.count==2 && native::valid_message(m),"HUD-only envelope required a caption");
        }
        // Writes after DMA may revoke pending source claims, but cannot rewrite
        // the sealed envelope already owned by EE -> VU -> render queues.
        ps2::scratch_revision::written(bank,unsigned(p.size()));std::memset(ps2::g_spr+bank,0xee,p.size());
        flush();
        const auto pairs=ordinary_pairs();expect(pairs.size()==1,"short original bar did not retain exactly one HUD pair");
        check_pair(pairs[0],get(p,32),get(p,40));
        for(const auto &w:ps2::gs::hud_writes)if(w.pair)expect(w.reg==5 && w.before==1,"scope escaped second vertex");
        expect(hud::active==nullptr && ps2::gs::g_state.count==0,"bar scope/primitive was not retired");
        const auto writes=ps2::gs::writes;const auto path=scan_state(ps2::gif::g_paths[3]);
        fresh_hud(mode);ps2::gif::transfer(3,p.data(),3);flush();
        expect(ps2::gs::writes==writes && scan_state(ps2::gif::g_paths[3])==path,"HUD transport changed original GIF writes/path");
        assert_no_scope();
    }
}
void coherence_and_lane_revisions() {
    const auto p=bar();
    for(unsigned mode:{0u,2u})for(unsigned mismatch=0;mismatch<9;++mismatch) {
        fresh_hud(mode);copy_source(0,p);
        auto first=witness(32,get(p,32)),second=witness(40,get(p,40),1);
        if(mismatch==0)++second.owner;
        if(mismatch==1)++second.frame;
        if(mismatch==2)++second.display.revision;
        if(mismatch==3)++second.display.client_width;
        if(mismatch==4)second.family=hud::Family::dialogue_advance;
        if(mismatch==5)second.actual^=1;
        if(mismatch!=6)stage_vertex(first);
        if(mismatch!=7)stage_vertex(second);
        if(mismatch==8)ps2::scratch_revision::written(33,1); // identical byte rewrite
        ps2::dma_fixture::deliver(2,0x80000000u,3);flush();assert_no_scope();
        expect(ps2::gs::writes.size()==4,"rejected endpoint dropped original bar writes");
    }
    for(unsigned mode:{0u,1u,2u})for(bool same_lane:{false,true}) {
        fresh_hud(mode);const auto caption=packet(17);copy_source(0,caption);
        // The caption owns all five quadwords; HUD owns only the XYZ lanes.
        expect(native::stage(0,caption,canvas(caption)),"caption staging failed");stage_pair(0,caption,48,64);
        ps2::scratch_revision::written(same_lane?50:58,2); // byte-identical halfwrite
        ps2::dma_fixture::deliver(2,0x80000000u,5);flush();
        expect(ps2::gs::native_draws==0,"whole-caption witness survived a rewritten quadword");
        expect(ordinary_pairs().size()==(same_lane?0u:1u),"UV halfwrite and XYZ rewrite shared a provenance lane");
        expect(ps2::gs::writes==expected(caption),"lane invalidation changed ordinary caption fallback");
    }
    fresh_hud(0);copy_source(0,p);stage_pair(0,p,32,40);
    ps2::scratch_revision::written(16380,8); // invalid/wrapping range revokes epoch
    ps2::dma_fixture::deliver(2,0x80000000u,3);assert_no_scope();
}
void sparse_bank_boundaries() {
    const auto p=bar();
    fresh_hud(2);copy_source(0,p);copy_source(8192,p);
    // Stage in reverse order, replacing a stale witness at the same lane.
    stage_vertex(witness(8192+40,get(p,40),1));
    stage_vertex(witness(8192+32,get(p,32)^1));
    stage_vertex(witness(8192+32,get(p,32)));
    ps2::dma_fixture::deliver(2,0x80000000u,3);flush();assert_no_scope();
    ps2::dma_fixture::deliver(2,0x80002000u,3);flush();
    const auto pairs=ordinary_pairs();expect(pairs.size()==1,"empty peer lost or reordered the staged bank");
    check_pair(pairs[0],get(p,32),get(p,40));

    for(unsigned count:{hud::capacity,hud::capacity+1}) {
        fresh_hud(0);const Bytes bytes(hud::bank_bytes);copy_source(0,bytes);
        for(unsigned i=count;i-->0;)stage_vertex(witness(8*i,0));
        Message m;const bool accepted=native::seal(0,bytes,m);
        expect(accepted==(count==hud::capacity),"HUD capacity did not fail closed");
        if(accepted){
            expect(m.hud.count==count && native::valid_message(m),"dense witness order changed");
            native::drop_message(m);
        }
        expect(!native::has_staged(0),"seal did not consume its bank");
    }
}
void terminal_fallback() {
    const auto p=bar();
    for(unsigned mode=0;mode<3;++mode)for(unsigned reason=0;reason<5;++reason) {
        fresh_hud(mode);copy_source(0,p);stage_pair(0,p,32,40);
        if(reason==0)ps2::gif::g_held.masked=true;
        if(reason==1)ps2::gif::g_held.flowing=true;
        if(reason==2)ps2::gif::g_paths[1].active=true;
        if(reason==3)ps2::gif::g_paths[2].active=true;
        if(reason==4){auto &path=ps2::gif::g_paths[3];path.active=true;path.flg=2;path.nloop=3;}
        ps2::dma_fixture::deliver(2,0x80000000u,3);drain(true);
        if(reason==0) {
            expect(ps2::gif::g_held.data==p,"masked fallback lost exact original bytes");
            ps2::gif::g_held.masked=false;ps2::gif::release(false);
        }
        flush();assert_no_scope();
        expect(reason==4?ps2::gs::image_qwords==3:ps2::gs::writes.size()==4,"fallback changed original path consumption");
        // A second ordinary DMA cannot recover the discarded producer metadata.
        for(auto &path:ps2::gif::g_paths)path={};
        ps2::dma_fixture::deliver(2,0x80000000u,3);flush();assert_no_scope();
    }
    // Split before XYZs and between the two caption XYZs. A fresh walker for
    // the continuation must never assemble endpoints across DMA messages.
    for(unsigned mode=0;mode<3;++mode)for(bool textured:{false,true}) {
        fresh_hud(mode);const auto caption=packet(4);const Bytes bytes=textured?Bytes(caption.begin(),caption.end()):p;
        copy_source(0,bytes);stage_pair(0,bytes,textured?48:32,textured?64:40);
        const unsigned split=textured?4:2;
        ps2::dma_fixture::deliver(2,0x80000000u,split);flush();
        ps2::dma_fixture::deliver(2,0x80000000u|split*16,unsigned(bytes.size()/16)-split);flush();assert_no_scope();
        expect(ps2::gs::writes.size()==(textured?8u:4u),"fragmentation lost original vertex writes");
    }
    // Unsupported DMA consumes its own bank. It cannot clear the peer bank or
    // let the old endpoints attach to a later byte-identical supported flush.
    fresh_hud(2);copy_source(0,p);copy_source(8192,p);stage_pair(0,p,32,40);stage_pair(8192,p,32,40);
    ps2::dma_fixture::deliver(2,0x80000010u,1);flush();
    for(auto &path:ps2::gif::g_paths)path={};
    for(auto &path:ps2::gif::g_scan)path={};
    ps2::gif::g_held={};ps2::gs::g_state={};
    ps2::dma_fixture::deliver(2,0x80000000u,3);flush();assert_no_scope();
    ps2::dma_fixture::deliver(2,0x80002000u,3);flush();expect(ordinary_pairs().size()==1,"unsupported DMA discarded the untouched peer bank");
}
Message sealed_bar() {
    const auto p=bar();copy_source(0,p);stage_pair(0,p,32,40);Message message;
    expect(native::seal(0,p,message),"could not seal authenticated bar");return message;
}
void reset_replay_and_rejected_envelopes() {
    for(unsigned refusal=0;refusal<7;++refusal) {
        fresh_hud(0);const auto original=sealed_bar();auto message=original;
        if(refusal==0) {ps2::gif::render_native(message);expect(ordinary_pairs().size()==1,"first envelope refused");}
        if(refusal==1) {ps2::gif::g_paths[1].active=true;ps2::gif::render_native(message);ps2::gif::g_paths[1]={};}
        if(refusal==2) {ps2::gif::g_held.masked=true;ps2::gif::transfer_native(message);ps2::gif::g_held.masked=false;ps2::gif::release(false);}
        if(refusal==3) {message.hud.vertices[1].actual^=1;ps2::gif::render_native(message);}
        if(refusal==4) {message.hud.vertices[1].epoch++;ps2::gif::render_native(message);}
        if(refusal==5) {message.hud.vertices[1].owner=0;ps2::gif::render_native(message);}
        if(refusal==6) {native::reset();ps2::gif::render_native(message);}
        const auto count=ordinary_pairs().size();
        expect(count==(refusal==0?1u:0u),"refused envelope exposed a HUD pair");
        ps2::gif::render_native(original);
        expect(ordinary_pairs().size()==count,"replaying a terminal envelope resurrected HUD metadata");
        auto fresh_message=sealed_bar();expect(fresh_message.hud.serial>original.hud.serial,"reset/drop recycled a HUD serial");
        ps2::gif::render_native(fresh_message);expect(ordinary_pairs().size()==count+1,"new source stage was blocked after terminal refusal");
    }
    for(unsigned mode:{1u,2u}) {
        fresh_hud(mode);const auto p=bar();copy_source(0,p);stage_pair(0,p,32,40);
        ps2::dma_fixture::deliver(2,0x80000000u,3);ps2::gif::reset();flush();assert_no_scope();
        expect(ps2::gs::writes.size()==4,"reset discarded queued original bytes");
    }
    fresh_hud(0);std::vector<Message> pending;
    for(unsigned i=0;i<128;++i)pending.push_back(sealed_bar());
    const auto p=bar();copy_source(0,p);stage_pair(0,p,32,40);Message extra;
    expect(!native::seal(0,p,extra),"bounded issued registry admitted an untracked serial");
    native::drop_message(pending.front());
    extra=sealed_bar();expect(extra.hud.serial>pending.back().hud.serial,"registry reused a retired serial");
    ps2::gif::render_native(pending.front());assert_no_scope();
    ps2::gif::render_native(extra);expect(ordinary_pairs().size()==1,"free registry slot could not admit a fresh source");
}
void caption_coexistence() {
    for(unsigned mode=0;mode<3;++mode)for(unsigned variant=0;variant<3;++variant)
      for(auto family:{hud::Family::dialogue_advance,hud::Family::party}) {
        fresh_hud(mode);const auto p=packet(8);copy_source(0,p);stage_pair(0,p,48,64,family);
        expect(native::stage(0,p,canvas(p)),"caption+HUD source stage failed");
        Message m;expect(native::seal(0,p,m) && m.claim_count==1 && m.hud.count==2,"envelope dropped one metadata family");
        if(variant==1)ps2::gs::reject_gpu=true;
        if(variant==2)m.hud.vertices[0].actual^=1;
        ps2::gif::transfer_native(m);flush();
        expect(ps2::gs::writes==expected(p),"HUD changed caption replacement/fallback retirement");
        expect(ps2::gs::native_draws==(variant==1?0u:1u),"HUD changed legacy caption admission");
        const bool window_owned=family!=hud::Family::party;
        expect(ps2::gs::caption_hud.size()==(window_owned && variant==0?1u:0u),"caption used the wrong HUD target");
        expect(ordinary_pairs().size()==(window_owned && variant==1?1u:0u),"caption fallback used the wrong HUD target");
        expect(hud::active==nullptr,"caption scope escaped its callback");
    }
}
std::vector<std::pair<Vertex,std::uint64_t>> retired_observations;
void note_retired(const Vertex &v,std::uint64_t frame) {retired_observations.emplace_back(v,frame);}
void retired_encounter_target() {
    // The production field path turns its final XYZ2 into XYZ3 only after
    // staging the native canvas. Its complete packet proof survives a yield
    // and carries the GS FRAME of the actual GIF consumer (not live EE state).
    hud::retired_observer.store(note_retired);
    for(unsigned mode=0;mode<3;++mode)for(unsigned variant=0;variant<3;++variant) {
        fresh_hud(mode);retired_observations.clear();
        auto bytes=packet(0);// original reglist with the terminal XYZ3
        std::uint64_t retired=0xfd353160u;std::memcpy(bytes.data()+8,&retired,8);
        copy_source(0,bytes);
        const auto revision=ps2::scratch_revision::snapshot80(0);
        for(unsigned offset:{48u,64u}) {
            auto v=witness(offset,get(bytes,offset),0,hud::Family::encounter_retired);
            v.original=v.actual;v.reserved=1;
            expect(hud::stage(v,revision),"retired encounter witness refused");
        }
        hud::on_kernel_yield();
        if(variant==2)ps2::scratch_revision::written(56,1); // identical write invalidates whole packet
        ps2::gs::g_state.prmodecont=variant==1?0:1;
        ps2::gs::g_state.prmode=0x200;
        ps2::gs::g_state.ctx[0].frame=0x010a0000u;
        ps2::gs::g_state.ctx[1].frame=0x010a008cu;
        ps2::dma_fixture::deliver(2,0x80000000u,5);flush();
        expect(retired_observations.size()==(variant==2?0u:1u),"retired witness lost or forged through yield/DMA");
        if(variant!=2) {
            const auto &[v,frame]=retired_observations.front();
            expect(v.frame==77 && v.reserved==1 && frame==(variant==1?0x010a008cu:0x010a0000u),
                   "receipt used a different source or GS context");
        }
        expect(ps2::gs::g_state.count==0 && ps2::gs::writes.back().first==15,"retirement changed GS state");
    }
    hud::retired_observer.store(nullptr);
}
void packed_primitive_barrier() {
    fresh_hud(0);
    auto stream=reglist(0x510,{0x146,0x80808080,xyz(20,30)}); // authentic A, count=1
    const auto middle=stream.size();stream.resize(middle+32);
    put(stream,unsigned(middle),0x8001ull|(1ull<<46)|(0x146ull<<47)|(1ull<<60));
    put(stream,unsigned(middle)+8,5);put(stream,unsigned(middle)+16,xyz(400,200));
    const auto tail=reglist(5,{xyz(100,38)});const auto second=unsigned(stream.size()+16);
    stream.insert(stream.end(),tail.begin(),tail.end());copy_source(0,stream);stage_pair(0,stream,32,second);
    ps2::dma_fixture::deliver(2,0x80000000u,unsigned(stream.size()/16));flush();
    // PACKED PRE reset the primitive and replaced the first GS vertex with an
    // unauthenticated C. A and B must not form a pair across that transition.
    assert_no_scope();expect(ps2::gs::g_state.count==0,"mixed PACKED/REGLIST primitive was not retired");
}
void portrait_rollover() {
    constexpr std::array<unsigned,2> qwc{505,352};
    std::array<Bytes,2> banks{Bytes(qwc[0]*16),Bytes(qwc[1]*16)};
    // Captured split size and order, with distinguishable original 80-byte
    // REGLIST packets in otherwise legal zero-length EOP tags.
    for(unsigned part=0;part<11;++part) {
        const auto p=packet(part+1);
        const unsigned b=part==10, off=b?0:(qwc[0]-50)*16+part*80;
        std::memcpy(banks[b].data()+off,p.data(),p.size());
    }
    for(unsigned mode=0;mode<3;++mode)for(unsigned variant=0;variant<6;++variant) {
        fresh_hud(mode);
        const auto deliver=[&](unsigned bank) {
            ps2::dma_fixture::deliver(2,0x80000000u|((1-bank)*8192u),qwc[bank]);
        };
        copy_source(8192,banks[0]);copy_source(0,banks[1]);
        deliver(0);deliver(1);flush();
        const auto baseline=ps2::gs::writes;
        expect(baseline.size()==88,"unannotated rollover did not execute all original writes");

        fresh_hud(mode);copy_source(8192,banks[0]);copy_source(0,banks[1]);
        const auto born=hud::epoch.load();
        // Replay a delayed producer holding a pre-reset invocation. The
        // byte and write-revision checks still match; its lifetime must not.
        if(variant==5)native::reset();
        for(unsigned part=0;part<11;++part) {
            const unsigned b=part==10, off=b?0:(qwc[0]-50)*16+part*80;
            const unsigned base=(1-b)*8192+off;
            const auto stamp=ps2::scratch_revision::snapshot80(base);
            for(unsigned xyz_at:{48u,64u}) {
                auto v=witness(base+xyz_at,get(banks[b],off+xyz_at),0,hud::Family::portrait_left);
                v.original=v.actual;v.reserved=22;v.epoch=born;v.portrait={1001,static_cast<std::uint16_t>(part),7};
                if(variant==2 && b && xyz_at==64) ++v.portrait.invocation;
                if(variant==3 && b && xyz_at==64) --v.portrait.ordinal;
                expect(hud::stage(v,stamp)==(variant!=5),"portrait endpoint accepted in the wrong producer epoch");
            }
        }
        if(variant==1)ps2::scratch_revision::written(56,1); // equal UV bytes before seal
        deliver(0);
        // After seal the scratch bank can be reused with no effect on the copy.
        ps2::scratch_revision::written(8192,qwc[0]*16);
        if(variant==4)native::reset();
        deliver(1);flush();
        std::vector<unsigned> ordinals;
        for(const auto &w:ps2::gs::hud_writes) if(w.portrait) {
            expect(w.reg==5 && w.before==1 && !w.pair,"portrait intent escaped its second XYZ2");
            expect(w.portrait->first.portrait==w.portrait->second.portrait,
                   "two different intents were joined as one sprite");
            ordinals.push_back(w.portrait->first.portrait.ordinal);
        }
        const unsigned expected_count=variant==5 ? 0 : variant==4 ? (mode?0:10) : variant ? 10 : 11;
        expect(ordinals.size()==expected_count,"validated fragments did not survive the original DMA split");
        for(unsigned i=0;i<ordinals.size();++i)expect(ordinals[i]==i,"source ordering changed");
        expect(ps2::gs::writes==baseline,"portrait intents changed original GS register writes");
        expect(!hud::active && !hud::active_portrait,"source scope escaped its draw");
    }
}
}
int main(){try{
    at1::native_ui::packet_consumer::consume.store(ps2::gs::consume_native_packet);
    at1::native_ui::packet_consumer::invalidate_claims.store(at1::native_packets::reset);
    hud_test::immutable_and_short_packets();hud_test::coherence_and_lane_revisions();hud_test::sparse_bank_boundaries();
    hud_test::terminal_fallback();hud_test::reset_replay_and_rejected_envelopes();
    hud_test::caption_coexistence();hud_test::retired_encounter_target();hud_test::packed_primitive_barrier();hud_test::portrait_rollover();
    std::cout<<"NATIVE_HUD_TRANSPORT PASS "<<hud_test::assertions<<" checks / "<<hud_test::scenarios
             <<" scenarios; actual DMA/GIF/GsSink; immutable EE-VU-render; GS PRIM/count/XYZ2 boundary; no GPU/game claim\n";
}catch(const std::exception &e){std::cerr<<"NATIVE_HUD_TRANSPORT FAIL "<<e.what()<<'\n';return 1;}}
