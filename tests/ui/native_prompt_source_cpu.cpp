// Source-bound prompt producer: exact coverage, alpha/depth and continuation.
#include "../../native/at1_input_prompts.cpp"
#include "../native_prompt_draw_capture.hpp"
#include <fstream>
#include <iostream>
namespace ps2 {
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false; std::uint32_t g_watch_base=0,g_watch_end=0;
void watch_hit(std::uint32_t,std::uint32_t,const char*){throw std::runtime_error("watch");}
std::uint8_t slow_ld8(std::uint32_t){throw std::runtime_error("slow load");}
std::uint16_t slow_ld16(std::uint32_t){throw std::runtime_error("slow load");}
std::uint32_t slow_ld32(std::uint32_t){throw std::runtime_error("slow load");}
std::uint64_t slow_ld64(std::uint32_t){throw std::runtime_error("unexpected 64-bit load outside fixture RAM");}
void slow_st8(std::uint32_t,std::uint8_t){throw std::runtime_error("slow");}
void slow_st16(std::uint32_t,std::uint16_t){throw std::runtime_error("slow");}
void slow_st32(std::uint32_t,std::uint32_t){throw std::runtime_error("slow");}
void slow_st64(std::uint32_t,std::uint64_t){throw std::runtime_error("slow");}
}
namespace {
unsigned checks=0;
void check(bool b){++checks;if(!b)throw std::runtime_error("prompt source "+std::to_string(checks));}
}
int main(int argc,char**argv){try{
    using namespace ps2;namespace ip=ps2::at1_input_prompts;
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
    screen_source::submit.store(native_prompt_capture::receive);
    ip::publish_bindings({ip::Label{ip::Mark::keycap,"ENTER"},ip::Label{ip::Mark::keycap,"ESC"}});
    unsigned cases=0,draws=0;
    for(auto device:{ip::Device::keyboard_mouse,ip::Device::playstation,ip::Device::xbox})
    for(const auto &src:ip::sources) for(unsigned id=0;id<2;++id){
        const std::string token=id?"IM01":"IM00";
        auto at=std::search(src.original.begin(),src.original.end(),token.begin(),token.end());
        if(at==src.original.end())continue;
        ++cases;ip::accepted_input(device);st32(object,src.pointer);Cpu c{};
        c.r[28].w[0]=0xa7ea70;c.r[29].w[0]=stack;c.r[5].w[0]=object;
        check(!ip::observe(c,0x13233c,src.pointer));
        c.r[29].w[0]-=2496;c.r[20].w[0]=object;c.r[17].w[0]=context;c.r[22].w[0]=queue;c.r[23].w[0]=id?0x413458:0x413430;
        constexpr unsigned x=1728*16+3,y=1824*16+7,w=333,h=367;
        c.r[19].w[0]=y;c.r[21].w[0]=w;c.r[18].w[0]=h;
        st32(context+36,src.pointer+unsigned(at-src.original.begin()));st32(context+16,x);
        st32(queue,packet);st32(queue+4,packet);st32(queue+48,511);
        st32(0xa7a798,0xdeadbeef);
        const auto bitmap=ip::raster(ip::label(ip::snapshot(),id));
        for(unsigned alpha:{0u,64u,128u,255u}) {
            c.r[2].d[0]=std::uint64_t(alpha)<<24;c.pc=0x133400;
            const auto before=c;
            native_prompt_capture::spans.clear();
            check(ip::observe(c,0x133400) && c.pc==0x13342c);
            auto expected_cpu=before;expected_cpu.pc=0x13342c;
            check(!std::memcmp(&c,&expected_cpu,sizeof c));
            check(!native_prompt_capture::spans.empty());
            std::array<unsigned,32*32> expected{},actual{};
            const auto left=[](unsigned value){return (value+15)/16;};
            const auto color=0xffffffu|(alpha<<24);
            for(unsigned row=0;row<22;++row)for(unsigned column=0;column<ip::raster_width;++column)if(bitmap[row][column]) {
                const auto x0=left(3+column*w/ip::raster_width),x1=left(3+(column+1)*w/ip::raster_width);
                const auto y0=left(7+row*h/22),y1=left(7+(row+1)*h/22);
                for(unsigned yy=y0;yy<y1;++yy)for(unsigned xx=x0;xx<x1;++xx)expected.at(yy*32+xx)=color;
            }
            for(const auto &span:native_prompt_capture::spans) {
                check(span[2]==0xdeadbeef && span[6]==0xdeadbeef && span[3]==color && span[7]==color);
                const auto x0=left(span[0]-1728*16),x1=left(span[4]-1728*16);
                const auto y0=left(span[1]-1824*16),y1=left(span[5]-1824*16);
                for(unsigned yy=y0;yy<y1;++yy)for(unsigned xx=x0;xx<x1;++xx)actual.at(yy*32+xx)=color;
            }
            check(actual==expected);++draws;
        }
        // A missing or rejecting native consumer is an explicit error. The
        // same logical draw cannot silently switch to a second renderer.
        for(bool missing:{false,true}) {
            c.pc=0x133400;const auto before=c;
            if(missing)screen_source::submit.store(nullptr);else native_prompt_capture::accept=false;
            native_prompt_capture::spans.clear();bool rejected=false;
            try{(void)ip::observe(c,0x133400);}catch(const std::runtime_error&){rejected=true;}
            check(rejected && !std::memcmp(&c,&before,sizeof c) && native_prompt_capture::spans.empty());
            native_prompt_capture::accept=true;screen_source::submit.store(native_prompt_capture::receive);
        }
        c.r[29].w[0]=stack-2160;c.r[16].w[0]=object;check(!ip::observe(c,0x1324fc));
        c.r[29].w[0]-=336;native_prompt_capture::spans.clear();
        check(!ip::observe(c,0x133400) && native_prompt_capture::spans.empty());
    }
    if(argc==3){std::ofstream f(argv[2],std::ios::binary);f.write(reinterpret_cast<const char*>(&cases),sizeof cases);}
    std::cout<<"{\"checks\":"<<checks<<",\"source_device_cases\":"<<cases<<",\"source_draw_cases\":"<<draws<<"}\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
