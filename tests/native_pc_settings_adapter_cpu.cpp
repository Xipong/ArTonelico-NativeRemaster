#include "../native/at1_system_menu.cpp"
#include <cassert>
#include <iostream>
namespace ps2 {
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*){std::abort();}
void slow_st8(std::uint32_t,std::uint8_t){std::abort();}
}
int main() {
    using namespace ps2;namespace menu=ps2::at1_system_menu;
    constexpr unsigned owner=0x1800000,bytes=1600,h=owner+bytes;
    menu::PageBinding binding{};binding.owner_bytes=bytes;binding.wrapper_return_offset=1584;
    binding.wrapper_caller=0x1234;binding.prepare_continuation=0x5678;binding.global_pointer=0xa7ea70;binding.selected_offset=20;
    auto put32=[](unsigned p,unsigned v){std::memcpy(g_ram+p,&v,4);};
    auto put64=[](unsigned p,std::uint64_t v){std::memcpy(g_ram+p,&v,8);};
    put32(h,menu::magic);put32(h+4,owner);put32(h+8,h+menu::extra_bytes);put32(h+12,2);
    put64(h+40,binding.wrapper_caller);put64(owner+binding.wrapper_return_offset,binding.wrapper_caller);
    Cpu c{};c.r[17].d[0]=owner;c.r[29].d[0]=owner-32;c.r[31].d[0]=binding.prepare_continuation;c.r[28].d[0]=binding.global_pointer;
    menu::HostView host;host.available=true;host.width=1280;host.height=720;host.fullscreen=true;host.fps=120;
    auto line=[](unsigned index){
        std::string result;
        const auto address=h+menu::strings_offset+index*menu::string_bytes;
        for(unsigned i=0;i<menu::line_glyphs && g_ram[address+2*i];++i) {
            const auto pair=std::uint16_t(g_ram[address+2*i]*256u+g_ram[address+2*i+1]);
            const auto it=std::find(menu::page_glyphs.begin(),menu::page_glyphs.end(),pair);
            assert(it!=menu::page_glyphs.end());result+=char(32+it-menu::page_glyphs.begin());
        }
        return result;
    };
    for(unsigned selected=0;selected<7;++selected) {
        g_ram[owner+20]=selected;menu::host_publish(host);
        const Cpu cpu=c;const auto before=std::vector<std::uint8_t>(g_ram+owner,g_ram+h+menu::extra_bytes);
        menu::decorate_page(c,binding);assert(!std::memcmp(&c,&cpu,sizeof c));
        const auto expected=at1::pc_settings::build(host,selected);
        for(unsigned i=0;i<7;++i)assert(line(i+1)==expected.rows[i].substr(0,30));
        assert(line(8).empty());
        for(unsigned i=0;i<before.size();++i) {
            const auto p=owner+i;
            if(p<h+menu::strings_offset+menu::string_bytes || p>=h+menu::strings_offset+9*menu::string_bytes)
                assert(g_ram[p]==before[i]);
        }
    }
    std::u32string translated;assert(menu::pc_line(3,line(3),translated) && translated==U"  Частота показа: 120");
    put64(h+24,4);menu::decorate_page(c,binding);assert(line(8)=="Waiting for host...");
    put64(h+24,0);std::snprintf(host.note.data(),host.note.size(),"REVERT FAILED: error");
    menu::host_publish(host);menu::decorate_page(c,binding);assert(line(8)=="REVERT FAILED: error");
    put32(h+12,1);menu::decorate_page(c,binding);assert(line(9)=="> PC settings");
    const auto before=std::vector<std::uint8_t>(g_ram+h,g_ram+h+menu::extra_bytes);
    c.r[31].d[0]^=4;menu::decorate_page(c,binding);assert(std::equal(before.begin(),before.end(),g_ram+h));
    std::cout<<"PASS actual PC settings decorator: source admission, rows, note, root entry, untouched CPU/ownership\n";
}
