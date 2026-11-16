// Production source-bound draw leaf, original ELF identity, decoded GIF pixels.
#include "../native/at1_input_prompts.cpp"
#include <fstream>
#include <iostream>
#include <set>
namespace ps2 {
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false; std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*){throw std::runtime_error("watch");}
std::uint8_t slow_ld8(std::uint32_t){throw std::runtime_error("slow load");}
std::uint32_t slow_ld32(std::uint32_t){throw std::runtime_error("slow load");}
void slow_st8(std::uint32_t,std::uint8_t){throw std::runtime_error("slow store");}
void slow_st16(std::uint32_t,std::uint16_t){throw std::runtime_error("slow store");}
void slow_st32(std::uint32_t,std::uint32_t){throw std::runtime_error("slow store");}
void slow_st64(std::uint32_t,std::uint64_t){throw std::runtime_error("slow store");}
}
int main(int argc,char **argv) { try {
    using namespace ps2; namespace ip=ps2::at1_input_prompts;
    auto check=[](bool ok){if(!ok)throw std::runtime_error("native icon contract");};
    check(argc==2||argc==3);std::ifstream elf(argv[1],std::ios::binary);
    std::vector<unsigned char> data((std::istreambuf_iterator<char>(elf)),{});
    check(data.size()==9974324);
    auto word=[&](unsigned p){return std::uint32_t(data.at(p))|std::uint32_t(data.at(p+1))<<8|std::uint32_t(data.at(p+2))<<16|std::uint32_t(data.at(p+3))<<24;};
    for(unsigned i=0;i<(data[44]|unsigned(data[45])<<8);++i){auto p=word(28)+32*i;if(word(p)!=1)continue;
        auto off=word(p+4),va=word(p+8),n=word(p+16);check(va+n<=kRamSize&&off+n<=data.size());std::copy_n(data.begin()+off,n,g_ram+va);}
    const std::vector<ip::Label> icons={
        {ip::Mark::enter,"ENTER"},{ip::Mark::space,"SPACE"},{ip::Mark::backspace,"BKSP"},
        {ip::Mark::tab,"TAB"},{ip::Mark::shift,"LSHIFT"},{ip::Mark::shift,"RSHIFT"},
        {ip::Mark::mouse_left,"M1"},{ip::Mark::mouse_right,"M2"},{ip::Mark::mouse_middle,"M3"},
        {ip::Mark::mouse_x1,"MX1"},{ip::Mark::mouse_x2,"MX2"},{ip::Mark::wheel_up,"WUP"},{ip::Mark::wheel_down,"WDOWN"},
        {ip::Mark::letter,"A"},{ip::Mark::letter,"B"},{ip::Mark::cross,{}},{ip::Mark::circle,{}},
        {ip::Mark::keycap,"ESC"},{ip::Mark::keycap,"Q"},{ip::Mark::keycap,"KPENT"}};
    constexpr unsigned object=0x1600000,context=0x1610000,queue=0x1620000,packet=0x1630000,stack=0x1e00000;
    const auto &source=ip::sources[0];const std::string token="IM00";
    const auto at=std::search(source.original.begin(),source.original.end(),token.begin(),token.end());
    check(at!=source.original.end());std::set<std::vector<unsigned char>> unique;
    std::ofstream preview;if(argc==3){preview.open(argv[2],std::ios::binary);preview<<"P5\n20 "<<22*icons.size()<<"\n255\n";}
    ip::accepted_input(ip::Device::keyboard_mouse);
    for(const auto &icon:icons){
        check(ip::drawable(icon));ip::publish_bindings({icon,ip::Label{ip::Mark::keycap,"ESC"}});
        st32(object,source.pointer);Cpu c{};c.r[28].w[0]=0xa7ea70;c.r[29].w[0]=stack;c.r[5].w[0]=object;
        ip::observe(c,0x13233c,source.pointer);
        c.r[29].w[0]-=2496;c.r[20].w[0]=object;c.r[17].w[0]=context;c.r[22].w[0]=queue;c.r[23].w[0]=0x413430;
        c.r[19].w[0]=1824*16;c.r[21].w[0]=320;c.r[18].w[0]=352;c.r[2].d[0]=0x80000000;
        st32(context+36,source.pointer+unsigned(at-source.original.begin()));st32(context+16,1728*16);
        st32(queue,packet);st32(queue+4,packet);st32(queue+48,0);
        const auto replacements=ip::counters().replacements;
        check(ip::observe(c,0x133400)&&c.pc==0x13342c&&ip::counters().replacements==replacements+1);
        check(!ip::direct_contract_verified&&ip::counters().native_draws==0);
        const auto count=ld64(packet)&0x7fff;check(count>0&&count<200&&ld64(packet+8)==0x5510);
        std::vector<unsigned char> pixels(20*22);
        for(unsigned r=0;r<count;++r){auto base=packet+16+r*32;check(ld64(base)==0x146);
            const auto first=ld64(base+16),last=ld64(base+24);
            const int x0=((int(first&0xffff)-1728*16)+15)/16,y0=((int((first>>16)&0xffff)-1824*16)+15)/16;
            const int x1=((int(last&0xffff)-1728*16)+15)/16,y1=((int((last>>16)&0xffff)-1824*16)+15)/16;
            check(x0>=0&&y0>=0&&x1<=20&&y1<=22);
            for(int y=y0;y<y1;++y)for(int x=x0;x<x1;++x)pixels[y*20+x]=255;
        }
        check(unique.insert(pixels).second);check(std::count(pixels.begin(),pixels.end(),255)>10);
        if(preview)preview.write(reinterpret_cast<const char*>(pixels.data()),pixels.size());
        c.r[29].w[0]=stack-2160;c.r[16].w[0]=object;ip::observe(c,0x1324fc);
    }
    check(!ip::drawable({ip::Mark::keycap,"UNKNOWN KEY"}));
    check(ip::label(ip::Snapshot{0,ip::Device::unknown_pad,{}},0).mark==ip::Mark::none);
    std::cout<<"PASS native icons="<<icons.size()<<" original-source GIF packet pixels unique; unsafe direct path disabled; NOT live gameplay\n";
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
