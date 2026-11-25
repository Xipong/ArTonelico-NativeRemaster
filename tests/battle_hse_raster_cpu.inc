// Use the actual DMA/GIF/GS bodies from the transport fixture. Only the
// producer, surrounding GS state, CPU queue pumping and WebGPU ABI are controlled.
#include <fstream>
#include <cassert>
namespace ps2::gs::gpu {
void fixture_init();
void fixture_step(const char *);
void fixture_submit(bool open);
void fixture_finish(bool success,bool per_submit);
void fixture_verify();
}
namespace {
using namespace ps2;
namespace cap=at1_scene_capture;
using Packet=std::array<std::uint8_t,176>;
unsigned frame=77;
Packet quad(bool adc3,bool adc4,bool culled) {
    Packet p{};
    store<std::uint64_t>(p.data(),0xa0aa400000008001ull);
    store<std::uint64_t>(p.data()+8,0xffffff5353535316ull);
    store<std::uint64_t>(p.data()+16,0x191003000ull); // controlled CT32 texture, away from framebuffer
    for(unsigned i=0;i<4;++i){
        store<unsigned>(p.data()+32+4*i,0x80+i);
        auto *q=p.data()+48+32*i;
        store<unsigned>(q,i%2*16);store<unsigned>(q+4,i/2*16);
        store<unsigned>(q+16,24000+16*(40+10*(i%2)));
        store<unsigned>(q+20,32000+16*(40+(culled?0:10*(i/2))));
        store<unsigned>(q+24,0x4321+i);
        store<unsigned>(q+28,((i==2&&adc3)||(i==3&&adc4))?0x8000:0);
    }
    return p;
}
void report(){std::fputs("{\"fixture\":true",stdout);cap::battle_hse.report(stdout);std::puts("}");}
}
int main(int argc,char **argv) {
    assert(argc>=2);
    const std::string_view scenario=argv[1];
    const unsigned mode=scenario=="split"||scenario=="retail"||scenario=="unowned"?2:1;
    fresh(mode);
    cap::configure(true,+[]{return std::uint64_t(frame);});
    auto packet=quad(scenario=="adc3"||scenario=="adc34",scenario=="adc4"||scenario=="adc34",scenario=="culled");
    unsigned address=0x80000000,qwc=11,offset=0;
    if(scenario=="retail"){
        assert(argc==3);
        std::ifstream in(argv[2],std::ios::binary);
        std::array<unsigned,4> prefix{};
        assert(in.read(reinterpret_cast<char *>(prefix.data()),sizeof prefix).read(reinterpret_cast<char *>(packet.data()),packet.size()));
        frame=prefix[0];address=prefix[1];qwc=prefix[2];offset=prefix[3];
        assert(in.peek()==EOF);
    }
    gs::build_tables();
    gs::trace::frame_start(frame);
    gs::gpu::fixture_init();
    gs::write(0x1a,1);
    gs::write(0x18,24000ull|(32000ull<<32));
    gs::write(0x40,(639ull<<16)|(447ull<<48));
    gs::write(0x4c,32ull|(10ull<<16));
    gs::write(0x4e,128ull|(1ull<<32));
    if(scenario=="never")gs::write(0x47,1ull<<16);
    if(scenario=="split")gs::gpu::fixture_step("split");
    if(scenario=="carry")gs::gpu::fixture_step("carry");
    const unsigned bank=address&16383u;
    assert((bank==0||bank==8192)&&qwc<=512&&offset+176<=qwc*16);
    scratch_revision::written(bank,qwc*16);
    std::memset(g_spr+bank,0,qwc*16);
    std::memcpy(g_spr+bank+offset,packet.data(),packet.size());
    if(scenario=="retail"){
        const auto neighbor=offset>=176?offset-176:offset+176;
        assert(neighbor+176<=qwc*16);
        std::memcpy(g_spr+bank+neighbor,packet.data(),packet.size());
    }
    cap::BattleHsePacket witness{};
    witness.source_frame=frame;witness.scratch_offset=bank+offset;witness.packet=packet;
    witness.completed_writes={scratch_revision::snapshot80(bank+offset),scratch_revision::snapshot80(bank+offset+80),scratch_revision::snapshot80(bank+offset+96)};
    cap::battle_hse.remember(witness);
    dma_fixture::g_ch[2].chcr=1;dma_fixture::deliver(2,address,qwc);
    if(scenario=="unowned")cap::reset_battle_hse();
    flush();
    report();
    if(scenario=="carry")gs::gpu::fixture_submit(true);
    gs::gpu::fixture_submit(false);
    gs::gpu::fixture_verify();
    if(scenario=="stale")cap::reset_battle_hse();
    gs::gpu::fixture_finish(scenario!="failed",scenario=="carry");
    report();
}
