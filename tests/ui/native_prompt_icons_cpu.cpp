// Production source-bound draw leaf, original ELF identity, native rectangle pixels.
#include "../../native/at1_input_prompts.cpp"
#include "../native_prompt_draw_capture.hpp"
#include <fstream>
#include <iostream>
#include <set>
#include "../fixtures/ee_ram_only.hpp"

// A keycap has to communicate its binding. A different hash alone cannot
// distinguish three readable letters from three letters squeezed together.
static unsigned letter_count(const std::vector<unsigned char> &pixels) {
    unsigned letters=0;
    for(int y=4;y<18;) {
        const auto row=[&](int i) {
            return std::any_of(pixels.begin()+20*i+1,pixels.begin()+20*i+18,
                               [](auto cell){return cell!=0;});
        };
        if(!row(y)){++y;continue;}
        const int first=y;
        do {++y;} while(y<18 && row(y));
        bool inside=false;
        for(int x=1;x<18;++x) {
            bool ink=false;
            for(int i=first;i<y;++i)ink|=pixels[20*i+x]!=0;
            if(ink && !inside)++letters;
            inside=ink;
        }
    }
    return letters;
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
        {ip::Mark::keycap,"ESC"},{ip::Mark::keycap,"Q"},{ip::Mark::keycap,"KPENT"},
        {ip::Mark::keycap,"PGDN"},{ip::Mark::keycap,"CAPS"},{ip::Mark::keycap,"LCTRL"},
        {ip::Mark::keycap,"RCTRL"},{ip::Mark::keycap,"PRTSC"},{ip::Mark::keycap,"NUMLOCK"},
        {ip::Mark::keycap,"KP8"},{ip::Mark::keycap,"KP0"},
        {ip::Mark::keycap,"O"},{ip::Mark::keycap,"8"}};
    constexpr unsigned object=0x1600000,context=0x1610000,queue=0x1620000,packet=0x1630000,stack=0x1e00000;
    const auto &source=ip::sources[0];const std::string token="IM00";
    const auto at=std::search(source.original.begin(),source.original.end(),token.begin(),token.end());
    check(at!=source.original.end());std::set<std::vector<unsigned char>> unique;
    std::ofstream preview;if(argc==3){preview.open(argv[2],std::ios::binary);preview<<"P5\n20 "<<22*icons.size()<<"\n255\n";}
    ip::accepted_input(ip::Device::keyboard_mouse);
    screen_source::submit.store(native_prompt_capture::receive);
    for(const auto &icon:icons){
        native_prompt_capture::spans.clear();
        check(ip::drawable(icon));ip::publish_bindings({icon,ip::Label{ip::Mark::keycap,"ESC"}});
        st32(object,source.pointer);Cpu c{};c.r[28].w[0]=0xa7ea70;c.r[29].w[0]=stack;c.r[5].w[0]=object;
        ip::observe(c,0x13233c,source.pointer);
        c.r[29].w[0]-=2496;c.r[20].w[0]=object;c.r[17].w[0]=context;c.r[22].w[0]=queue;c.r[23].w[0]=0x413430;
        c.r[19].w[0]=1824*16;c.r[21].w[0]=320;c.r[18].w[0]=352;c.r[2].d[0]=0x80000000;
        st32(context+36,source.pointer+unsigned(at-source.original.begin()));st32(context+16,1728*16);
        st32(queue,packet);st32(queue+4,packet);st32(queue+48,0);
        const auto replacements=ip::counters().replacements;
        check(ip::observe(c,0x133400)&&c.pc==0x13342c&&ip::counters().replacements==replacements+1);
        const auto &spans=native_prompt_capture::spans;check(!spans.empty()&&spans.size()<200);
        std::vector<unsigned char> pixels(20*22);
        for(const auto &span:spans){
            const int x0=((int(span[0])-1728*16)+15)/16,y0=((int(span[1])-1824*16)+15)/16;
            const int x1=((int(span[4])-1728*16)+15)/16,y1=((int(span[5])-1824*16)+15)/16;
            check(x0>=0&&y0>=0&&x1<=20&&y1<=22);
            for(int y=y0;y<y1;++y)for(int x=x0;x<x1;++x){
                check(!pixels[y*20+x]); // even translucent strokes are painted exactly once
                pixels[y*20+x]=255;
            }
        }
        if(icon.mark==ip::Mark::keycap && letter_count(pixels)!=icon.text.size())
            throw std::runtime_error("merged or missing letters in " + icon.text);
        check(unique.insert(pixels).second);check(std::count(pixels.begin(),pixels.end(),255)>10);
        if(preview)preview.write(reinterpret_cast<const char*>(pixels.data()),pixels.size());
        c.r[29].w[0]=stack-2160;c.r[16].w[0]=object;ip::observe(c,0x1324fc);
    }
    // The same retail button art also appears in tutorials. Admit only the
    // package-certified page/hide commands and revalidate the live leaf.
    const auto action=[&](unsigned address,unsigned id,ip::Device device,
                          bool certified=true,bool changed=false) {
        const auto begin=g_ram+address;
        const std::span<const unsigned char> bytes(begin,std::size_t(std::find(begin,begin+256,0)-begin+1));
        const auto tag="IM0"+std::to_string(id);
        const auto pos=std::search(bytes.begin(),bytes.end(),tag.begin(),tag.end());
        check(pos!=bytes.end());
        ip::accepted_input(device);
        st32(object,address);
        Cpu c{};c.r[28].w[0]=0xa7ea70;c.r[29].w[0]=stack;c.r[5].w[0]=object;
        ip::observe(c,0x13233c,certified ? ip::SourceIdentity(address,bytes) : ip::SourceIdentity(address));
        ip::accepted_input(ip::Device::unknown_pad); // no mid-layout change
        st32(context+36,address+unsigned(pos-bytes.begin()));
        c.r[29].w[0]-=2496;c.r[20].w[0]=object;c.r[17].w[0]=context;
        c.r[23].w[0]=ld32(0x58dfc8+4*id);
        c.r[19].w[0]=1824*16;c.r[21].w[0]=320;c.r[18].w[0]=352;c.r[2].d[0]=0x80000000;
        const unsigned width=c.r[23].w[0]+10;
        if(changed)st16(width,19);
        native_prompt_capture::spans.clear();
        const bool ok=ip::observe(c,0x133400);
        check(ok==!native_prompt_capture::spans.empty());
        if(changed)st16(width,20);
        c.r[29].w[0]=stack-2160;c.r[16].w[0]=object;ip::observe(c,0x1324fc);
        return native_prompt_capture::spans;
    };
    ip::Bindings keys{};
    keys[2]={ip::Mark::keycap,"Z"};keys[3]={ip::Mark::tab,"TAB"};
    ip::publish_bindings(keys);
    using D=ip::Device;
    const auto page=ip::load_keyboard_page_icon();
    check(page && page->width==20 && page->height==22);
    const auto tab=action(0xa2ce80,3,D::keyboard_mouse);
    const auto z=action(0xa3adc8,2,D::keyboard_mouse);
    check(!tab.empty() && !z.empty() && z!=tab);
    for(const auto addr:{0xa2ce30u,0xa2cec0u,0xa3ad80u,0xa3adc8u})
        check(action(addr,3,D::keyboard_mouse)==tab);
    for(const auto addr:{0xa3ae58u,0xa3bcd0u})check(action(addr,2,D::keyboard_mouse)==z);
    for(auto id:{2u,3u}) {
        check(action(0xa3adc8,id,D::keyboard_mouse,false).empty());
        check(action(0xa3adc8,id,D::keyboard_mouse,true,true).empty());
        for(auto pad:{D::playstation,D::unknown_pad,D::xbox,D::nintendo_labels,D::nintendo_position})
            check(action(0xa3adc8,id,pad).empty());
    }
    check(action(0xa2d648,2,D::keyboard_mouse).empty()); // unrelated magic level
    check(action(0xa2ce80,4,D::keyboard_mouse).empty()); // native item directions
    std::swap(keys[2],keys[3]);ip::publish_bindings(keys);
    check(action(0xa2ce80,3,D::keyboard_mouse)==z && action(0xa3adc8,2,D::keyboard_mouse)==tab);
    const auto rebound=ip::load_keyboard_page_icon();
    check(rebound && rebound->blocks!=page->blocks);
    ip::publish_bindings({});
    check(!ip::load_keyboard_page_icon());
    check(action(0xa2ce80,3,D::keyboard_mouse).empty());
    check(!ip::drawable({ip::Mark::keycap,"UNKNOWN KEY"}));
    check(ip::label(ip::Snapshot{0,ip::Device::unknown_pad,{}},0).mark==ip::Mark::none);
    std::cout<<"PASS native icons="<<icons.size()<<" source-owned native rectangle pixels unique; NOT live gameplay\n";
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
