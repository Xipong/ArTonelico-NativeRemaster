// Source-bound producer, scratch DMA claims and canvas/bridge oracles.
#include "../native/at1_input_prompts.cpp"
#include "gs/gpu/at1_native_ui_bridge.hpp"
#include <fstream>
#include <iostream>
namespace ps2 {
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false; std::uint32_t g_watch_base=0,g_watch_end=0;
void watch_hit(std::uint32_t,std::uint32_t,const char*){throw std::runtime_error("watch");}
std::uint8_t slow_ld8(std::uint32_t){throw std::runtime_error("slow load");}
std::uint32_t slow_ld32(std::uint32_t){throw std::runtime_error("slow load");}
std::uint64_t slow_ld64(std::uint32_t){throw std::runtime_error("unexpected 64-bit load outside fixture RAM");}
void slow_st8(std::uint32_t,std::uint8_t){throw std::runtime_error("slow");}
void slow_st16(std::uint32_t,std::uint16_t){throw std::runtime_error("slow");}
void slow_st32(std::uint32_t,std::uint32_t){throw std::runtime_error("slow");}
void slow_st64(std::uint32_t,std::uint64_t){throw std::runtime_error("slow");}
}
namespace {
unsigned checks=0,submissions=0;bool accept=true;
at1::native_ui::Canvas captured;
void check(bool b){++checks;if(!b)throw std::runtime_error("prompt canvas "+std::to_string(checks));}
bool sink(const at1::native_ui::Canvas &c){++submissions;captured=c;return accept;}
}
int main(int argc,char**argv){try{
    using namespace ps2;namespace ip=ps2::at1_input_prompts;namespace ui=at1::native_ui;
    std::vector<ui::Canvas> captures;
    check(argc==2||argc==3);
    if(std::string_view(argv[1])=="--pinned-witnesses") {
        // Exercise the source-to-claim contract off-platform with explicit
        // pinned retail witnesses, not an ELF or a substitute for gameplay.
        for(const auto &s:ip::sources) {
            std::copy(s.original.begin(),s.original.end(),g_ram+s.pointer);
            st32(s.producer,s.high);st32(s.producer+4,0x0c0b1555);st32(s.producer+8,s.low);
        }
        st32(0x132af0,0x27bdf780);st32(0x13233c,0x27bdf790);st32(0x133400,0x3c0f0080);
        st32(0x58dfc8,0x413430);st32(0x58dfcc,0x413458);
        for(unsigned at:{0x413430u,0x413458u}){st16(at+10,20);st16(at+12,22);}
    } else {
        std::ifstream f(argv[1],std::ios::binary);
        std::vector<std::uint8_t>b((std::istreambuf_iterator<char>(f)),{});check(b.size()==9974324);
        auto u32=[&](unsigned p){return std::uint32_t(b.at(p))|std::uint32_t(b.at(p+1))<<8|std::uint32_t(b.at(p+2))<<16|std::uint32_t(b.at(p+3))<<24;};
        for(unsigned i=0;i<(b[44]|unsigned(b[45])<<8);++i){auto p=u32(28)+32*i;if(u32(p)!=1)continue;auto off=u32(p+4),va=u32(p+8),n=u32(p+16);check(va+n<=kRamSize&&off+n<=b.size());std::copy_n(b.begin()+off,n,g_ram+va);}
    }
    constexpr unsigned object=0x1600000,context=0x1610000,queue=0x1620000,packet=0x1630000,stack=0x1e00000;
    ui::install(sink,nullptr);
    ui::packet_consumer::consume.store(+[](std::uint64_t,std::span<const std::uint8_t>) -> bool {
        throw std::runtime_error("producer called the renderer before DMA");
    });
    ip::publish_bindings({ip::Label{ip::Mark::keycap,"ENTER"},ip::Label{ip::Mark::keycap,"ESC"}});
    unsigned cases=0;
    for(auto device:{ip::Device::keyboard_mouse,ip::Device::playstation,ip::Device::xbox})
    for(const auto &src:ip::sources) for(unsigned id=0;id<2;++id){
        const std::string token=id?"IM01":"IM00";
        auto at=std::search(src.original.begin(),src.original.end(),token.begin(),token.end());
        if(at==src.original.end())continue;
        ++cases;ip::accepted_input(device);st32(object,src.pointer);Cpu c{};
        c.r[28].w[0]=0xa7ea70;c.r[29].w[0]=stack;c.r[5].w[0]=object;
        check(!ip::observe(c,0x13233c,src.pointer));
        c.r[29].w[0]-=2496;c.r[20].w[0]=object;c.r[17].w[0]=context;c.r[22].w[0]=queue;c.r[23].w[0]=id?0x413458:0x413430;
        c.r[19].w[0]=1824*16+30*16+7;c.r[21].w[0]=320;c.r[18].w[0]=352;c.r[2].d[0]=0x40000000;
        st32(context+36,src.pointer+unsigned(at-src.original.begin()));st32(context+16,1728*16+62*16+3);
        st32(queue,packet);st32(queue+4,packet);st32(queue+48,0);
        const auto original=c;const auto calls=submissions;
        auto staged=ip::counters().staged_draws;
        // Independently derive the canvas to compare to the sealed claim.
        auto rects=ip::rectangles(ip::label(ip::snapshot(),id));
        ui::Canvas direct;
        check(ip::native_canvas(rects,int(ld32(context+16)),int(c.r[19].w[0]),
            int(c.r[21].w[0]),int(c.r[18].w[0]),64,ld32(0xa7a798),direct));
        check(direct.sprite_state&&ui::valid(direct));captured=direct;captures.push_back(direct);
        // Even an installed accepting sink with an empty batch MUST emit the
        // exact existing packet and retain its later original flush lifecycle.
        check(ip::observe(c,0x133400)&&c.pc==0x13342c&&submissions==calls);
        const auto bytes=ld32(queue)-packet;
        check(bytes>0&&ld32(queue+48)==bytes/16);
        std::vector<std::uint8_t> fallback(g_ram+packet,g_ram+packet+bytes);
        auto expected_cpu=c;
        c=original;st32(queue,packet);st32(queue+48,0);accept=false;
        check(ip::observe(c,0x133400)&&c.pc==0x13342c&&submissions==calls);accept=true;
        check(!std::memcmp(&c,&expected_cpu,sizeof c)&&ld32(queue)==packet+bytes&&ld32(queue+48)==bytes/16);
        check(std::equal(fallback.begin(),fallback.end(),g_ram+packet));
        const auto count=ld64(packet)&0x7fff;check(count>0&&ld64(packet+8)==0x5510);
        std::vector<unsigned> expected(direct.rgba.size());
        for(unsigned i=0;i<count;++i){
            check(ld64(packet+16+i*32)==0x146);
            const auto color=unsigned(ld64(packet+24+i*32));auto a=ld64(packet+32+i*32),z=ld64(packet+40+i*32);
            int x0=(int(a&65535)-1728*16+15)/16,y0=(int((a>>16)&65535)-1824*16+15)/16;
            int x1=(int(z&65535)-1728*16+15)/16,y1=(int((z>>16)&65535)-1824*16+15)/16;
            for(int y=y0;y<y1;++y)for(int x=x0;x<x1;++x)expected.at((y-direct.y)*direct.width+x-direct.x)=color;
        }
        check(expected==direct.rgba);
        // A nonempty ordinary batch stays on the old packet route: no new
        // artificial flush/yield (and no widened host-pending state exposure).
        c=original;st32(queue,packet);st32(queue+4,packet);st32(queue+48,1);auto not_drained=submissions;
        check(ip::observe(c,0x133400)&&c.pc==0x13342c&&submissions==not_drained&&ld32(queue)>packet);
        // Existing capacity flush resumes at an actually drained boundary.
        c=original;st32(queue,packet);st32(queue+4,packet);st32(queue+48,511);auto before=submissions;
        check(ip::observe(c,0x133400)&&c.pc==0x10694c&&submissions==before);
        st32(queue+48,0);c.r[2].d[0]=0; // controlled return clobber; original alpha restored
        check(ip::observe(c,0x133400)&&c.pc==0x13342c&&submissions==before&&ld32(queue)==packet+bytes&&ld32(queue+48)==bytes/16);
        check(std::equal(fallback.begin(),fallback.end(),g_ram+packet));
        c=original;c.r[2].d[0]=0;st32(queue+48,0);st32(queue,packet);before=submissions;
        check(ip::observe(c,0x133400)&&submissions==before&&ld32(queue)>packet); // alpha0 packet fallback
        // After a full real-bank packet and the original overflow continuation,
        // a fresh bank must stage at its actual cursor, not draw immediately.
        const unsigned bank=cases%2?8192:0, base=kScratchpadBase+bank;
        c=original;st32(queue,base+511*16);st32(queue+4,base);st32(queue+48,511);
        check(ip::observe(c,0x133400)&&c.pc==0x10694c&&ip::counters().staged_draws==staged);
        const unsigned next_bank=bank^8192, next_base=kScratchpadBase+next_bank;
        st32(queue,next_base);st32(queue+4,next_base);st32(queue+48,0);c.r[2].d[0]=0;
        check(ip::observe(c,0x133400)&&!std::memcmp(&c,&expected_cpu,sizeof c));
        check(ld32(queue)==next_base+bytes&&ld32(queue+48)==bytes/16&&submissions==0);
        check(ip::counters().staged_draws==staged+1&&std::equal(fallback.begin(),fallback.end(),g_spr+next_bank));
        at1::native_packets::Message message;
        check(at1::native_packets::seal(next_bank,{g_spr+next_bank,bytes},message));
        check(message.claim_count==1&&message.claims[0].offset==0&&message.claims[0].qwc==bytes/16);
        ui::Canvas sealed;
        check(at1::native_packets::take(message.claims[0].token,{message.packet.data(),bytes},sealed));
        check(sealed.rgba==direct.rgba&&sealed.x==direct.x&&sealed.y==direct.y&&sealed.sprite_state);
        c=original;st32(queue,next_base+16);st32(queue+48,1);
        check(ip::observe(c,0x133400)&&ld32(queue+48)==bytes/16+1&&ip::counters().staged_draws==staged+2);
        check(at1::native_packets::seal(next_bank,{g_spr+next_bank,bytes+16},message));
        check(message.claim_count==1&&message.claims[0].offset==16&&message.claims[0].qwc==bytes/16);
        at1::native_packets::drop_message(message);
        c=original;c.r[2].d[0]=0;st32(queue,next_base);st32(queue+48,0);
        check(ip::observe(c,0x133400)&&!at1::native_packets::has_staged(next_bank)&&ld32(queue)==next_base+bytes);
        c.r[29].w[0]=stack-2160;c.r[16].w[0]=object;check(!ip::observe(c,0x1324fc));
    }
    check(submissions==0&&ip::counters().staged_draws==2*cases);
    using namespace ps2::gs;namespace bridge=ps2::gs::gpu::native_ui_bridge;
    State state{};state.prmodecont=1;state.ctx[0].frame=2ull<<16;state.ctx[0].xyoffset=1728*16ull|(1824*16ull<<32);state.ctx[0].scissor=127ull<<16|63ull<<48;
    state.ctx[0].alpha=0x44;state.ctx[0].zbuf=1ull<<32;bridge::Target target;
    check(bridge::admit(state,captured,target));const auto good=state;
    for(unsigned fault=0;fault<6;++fault){state=good;
        if(fault==0)state.ctx[0].alpha=0;
        if(fault==1)state.ctx[0].test=1;
        if(fault==2)state.ctx[0].test=1<<14;
        if(fault==3)state.ctx[0].zbuf=0;
        if(fault==4)state.ctx[0].fba=1;
        if(fault==5)state.pabe=1;
        check(!bridge::admit(state,captured,target));}
    state=good;state.ctx[0].test=3u<<16;check(bridge::admit(state,captured,target));
    state.ctx[0].test=5u<<16;check(!bridge::admit(state,captured,target));
    if(argc==3){
        std::ofstream output(argv[2],std::ios::binary);
        auto word=[&](unsigned v){output.write(reinterpret_cast<const char*>(&v),4);};
        word(unsigned(captures.size()));
        for(const auto &v:captures){word(v.x);word(v.y);word(v.width);word(v.height);for(auto p:v.rgba)word(p);}
        check(bool(output));
    }
    std::cout<<"{\"checks\":"<<checks<<",\"source_device_cases\":"<<cases<<",\"game_launched\":false}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
