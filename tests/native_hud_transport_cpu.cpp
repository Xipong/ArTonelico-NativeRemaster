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
Bytes bar() {return reglist(0x5510,{0x146,0x3f800000807f3f1full,xyz(20,30),xyz(100,38)});}
Vertex witness(unsigned offset,std::uint64_t actual,unsigned index=0) {
    Vertex v{};v.offset=offset;v.owner=0x2e75c0;v.family=hud::Family::party;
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
void stage_pair(unsigned bank,std::span<const std::uint8_t> p,unsigned first,unsigned second) {
    stage_vertex(witness(bank+first,get(p,first)));stage_vertex(witness(bank+second,get(p,second),1));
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
            Message m;std::memcpy(&m,queue.front().bytes.data(),sizeof m);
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
        if(mismatch==4)second.family=hud::Family::encounter;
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
void terminal_fallback() {
    const auto p=bar();
    for(unsigned mode=0;mode<3;++mode)for(unsigned reason=0;reason<6;++reason) {
        fresh_hud(mode);copy_source(0,p);stage_pair(0,p,32,40);
        if(reason==0)ps2::gif::g_held.masked=true;
        if(reason==1)ps2::gif::g_held.flowing=true;
        if(reason==2)ps2::gif::g_paths[1].active=true;
        if(reason==3)ps2::gif::g_paths[2].active=true;
        if(reason==4){auto &path=ps2::gif::g_paths[3];path.active=true;path.flg=2;path.nloop=3;}
        if(reason==5)ps2::ee::live::loaded=true;
        ps2::dma_fixture::deliver(2,0x80000000u,3);drain(true);
        if(reason==0) {
            expect(ps2::gif::g_held.data==p,"masked fallback lost exact original bytes");
            ps2::gif::g_held.masked=false;ps2::gif::release(false);
        }
        flush();assert_no_scope();
        expect(reason==4?ps2::gs::image_qwords==3:ps2::gs::writes.size()==4,"fallback changed original path consumption");
        // A second ordinary DMA cannot recover the discarded producer metadata.
        for(auto &path:ps2::gif::g_paths)path={};
        ps2::ee::live::loaded=false;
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
    for(unsigned mode=0;mode<3;++mode)for(unsigned variant=0;variant<3;++variant) {
        fresh_hud(mode);const auto p=packet(8);copy_source(0,p);stage_pair(0,p,48,64);
        expect(native::stage(0,p,canvas(p)),"caption+HUD source stage failed");
        Message m;expect(native::seal(0,p,m) && m.claim_count==1 && m.hud.count==2,"envelope dropped one metadata family");
        if(variant==1)ps2::gs::reject_gpu=true;
        if(variant==2)m.hud.vertices[0].actual^=1;
        ps2::gif::transfer_native(m);flush();
        expect(ps2::gs::writes==expected(p),"HUD changed caption replacement/fallback retirement");
        expect(ps2::gs::native_draws==(variant==1?0u:1u),"HUD changed legacy caption admission");
        expect(ps2::gs::caption_hud.size()==(variant==0?1u:0u),"caption scope accepted corrupted HUD endpoint bytes");
        expect(ordinary_pairs().size()==(variant==1?1u:0u),"caption fallback did not preserve the ordinary HUD endpoint route");
        expect(hud::active==nullptr,"caption scope escaped its callback");
    }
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
}
int main(){try{
    at1::native_ui::packet_consumer::consume.store(ps2::gs::consume_native_packet);
    at1::native_ui::packet_consumer::invalidate_claims.store(at1::native_packets::reset);
    hud_test::immutable_and_short_packets();hud_test::coherence_and_lane_revisions();
    hud_test::terminal_fallback();hud_test::reset_replay_and_rejected_envelopes();
    hud_test::caption_coexistence();hud_test::packed_primitive_barrier();
    std::cout<<"NATIVE_HUD_TRANSPORT PASS "<<hud_test::assertions<<" checks / "<<hud_test::scenarios
             <<" scenarios; actual DMA/GIF/GsSink; immutable EE-VU-render; GS PRIM/count/XYZ2 boundary; no GPU/game claim\n";
}catch(const std::exception &e){std::cerr<<"NATIVE_HUD_TRANSPORT FAIL "<<e.what()<<'\n';return 1;}}
