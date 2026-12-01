// Real portrait roots and list/texture authors publish native screen values.
// The only controlled boundaries are resource residency and prior-work flush.
#include "at1_battle_hud.hpp"
#include "at1_widescreen.hpp"
#include "at1_ui_screen.hpp"
#include "at1_texture_labels.hpp"
#include "at1_system_menu.hpp"
#include "at1_text_overlay.hpp"
#include "at1_window_ui.hpp"
#include "at1_dialogue_scene.hpp"
#include "ps2/generated.hpp"
#include <fstream>
#include <iostream>
#include <iterator>

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on{};std::uint32_t g_watch_base{},g_watch_end{};
std::uint64_t frame_count(){return 14823;}
[[noreturn]] void bad(const char *s){throw std::runtime_error(s);}
void watch_hit(std::uint32_t,std::uint32_t,const char*){bad("watch");}
#define LOAD(N,T) T slow_ld##N(std::uint32_t){bad("slow load");}
#define STORE(N,T) void slow_st##N(std::uint32_t,T){bad("slow store");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
#undef LOAD
#undef STORE
void slow_ld128(unsigned,Reg128&){bad("slow quad load");}
void slow_st128(unsigned,const Reg128&){bad("slow quad store");}
bool preempt(Cpu&){bad("unexpected yield");}
void breakpoint(Cpu&,unsigned){bad("guest breakpoint");}
std::uint32_t cfc2(Cpu&,unsigned){bad("unexpected cfc2");}
void ctc2(Cpu&,unsigned,std::uint32_t){bad("unexpected ctc2");}
}
namespace gen {
using namespace ps2;
constexpr unsigned display=0x1f00000,stack=0x1e00000,owner=0x573ee0,gp=0x1d08000,prefix_qwc=461;
constexpr at1_texture_labels::Binding at1_texture_label_binding{};
constexpr at1_system_menu::PageBinding at1_system_page_binding{};
std::vector<screen_source::Draw> draws;
unsigned flushes{};
bool capture(Cpu&,const screen_source::Draw &draw){
    if(ld32(display)!=ld32(display+4))bad("portrait overtook prior source work");
    draws.push_back(draw);return true;
}
void unit_0004(Cpu&,unsigned,unsigned);
void unit_0005(Cpu&,unsigned,unsigned);
void unit_0006(Cpu&,unsigned,unsigned);
void unit_0009(Cpu&,unsigned,unsigned);
void unit_0022(Cpu&,unsigned,unsigned);
void unit_0033(Cpu&,unsigned,unsigned);
enum class Control {ordinary,missing_begin,missing_first,missing_finish,reordered,malformed,duplicate_last,refresh,reset,rollover};
Control control;
unsigned callbacks,expected_parts;
std::uint64_t frame=14824;
constexpr at1::ui_coordinates::DisplayMetrics resized{1600,900,1600,900,17};
bool fixture_begin(){return control!=Control::missing_begin;}
bool fixture_finish(){return control!=Control::missing_finish;}
void fixture_writer(Cpu &c,unsigned sprite,unsigned kind,screen_source::Draw &draw){
    const unsigned index=callbacks++;
    auto &patch=at1_widescreen::session();
    if(!index && control==Control::missing_first)return;
    if(!index && (control==Control::reordered || control==Control::malformed)){
        const auto at=c.r[29].w[0]+(kind==3?80:0)+2240,desc=ld32(at);
        st32(at,control==Control::reordered?desc+48:1);
        patch.portrait_draw(c,kind,draw);st32(at,desc);
    }
    patch.screen_draw(c,sprite,kind,draw);
    if(index+1==expected_parts && control==Control::duplicate_last)patch.portrait_draw(c,kind,draw);
    if(!index && control==Control::refresh){++frame;at1::window_ui::publish_display(resized);}
    if(!index && control==Control::reset)at1::hud_source::reset();
}
void unit_0001(Cpu &c,unsigned entry,unsigned){
    if(entry!=259 || control!=Control::rollover || flushes++ || !draws.empty() ||
       ld32(display)!=kScratchpadBase+8192+prefix_qwc*16)bad("unexpected preceding source flush");
    st32(display,kScratchpadBase);st32(display+4,kScratchpadBase);st32(display+48,0);
    ++frame;at1::window_ui::publish_display(resized);c.pc=c.r[31].w[0];
}
void unit_000F(Cpu&,unsigned,unsigned){bad("unexpected portrait animation call");}
void unit_0003(Cpu &c,unsigned entry,unsigned){
    if(entry!=247 && entry!=249 && entry!=175 && entry!=203 && entry!=245 && entry!=225)
        bad("unexpected source material leaf");
    c.pc=c.r[31].w[0];
}
void unit_000A(Cpu&,unsigned,unsigned){bad("transformed list");}
void unit_000B(Cpu&,unsigned,unsigned){bad("alternate portrait");}
void unit_00B5(Cpu&,unsigned,unsigned){bad("unselected graphics producer");}
void unit_00B2(Cpu&,unsigned,unsigned){bad("unselected raster preparation");}
#include "portrait_screen_aot.inc"
}
namespace {
using namespace ps2;
namespace hud=at1::hud_source;
using gen::Control;
struct Draw {std::vector<screen_source::Draw> values;std::vector<hud::Vertex> intent;unsigned flushes;};
unsigned list_size(unsigned desc){unsigned count=0;while(count<64 && ld32(desc+48*count))++count;
    if(!count || count==64)bad("source list has no bounded nonempty roster");return count;}
Draw draw(unsigned side,unsigned id,bool observe,unsigned mode,unsigned bank_index=0,unsigned ret=0x1cf5f8,
          Control control=Control::ordinary,bool same_epoch=false,bool jack_atlas=false){
    (void)mode;if(!same_epoch)hud::reset();
    gen::draws.clear();gen::flushes=0;
    screen_source::submit=gen::capture;
    gen::frame=14824;gen::control=control;gen::callbacks=0;
    gen::expected_parts=list_size(ld32(0x56e2a0+16*(3*id+side)))+
                        list_size(side==1?0x417420:side==2?0x417510:0x4172d0);
    hud::enabled.store(observe);
    const unsigned bank_offset=8192*bank_index, bank=kScratchpadBase+bank_offset;
    std::memset(g_spr,0xa5,kScratchpadSize);
    std::memset(g_ram+gen::stack-4096,0,4096);
    const unsigned prefix=control==Control::rollover?gen::prefix_qwc:0;
    if (prefix) {
        if (bank_index!=1 || gen::expected_parts!=11) bad("rollover fixture requires 11 pieces from bank 1");
        // A preceding source span must be released before the first native
        // portrait. The controlled flush boundary rotates its storage bank.
    }
    st32(gen::display,bank+prefix*16);st32(gen::display+4,bank);
    st32(gen::display+48,prefix);
    for(unsigned s=0;s<3;++s){
        const auto p=gen::owner+256*s;
        std::memset(g_ram+p,0,256);
        st32(p,id);st8(p+4,s==side);
        st32(p+16,255);st32(p+20,224);
        st16(p+170,0xffff);
        st32(p+224,0x43000000);st32(p+240,0x43000000);
    }
    // Pre-resident texture state, not a replacement for the source list/writer.
    for(unsigned i=0;i<2048;++i){
        auto t=0xadeae0+320*i;
        st64(t+32,0x201585061e408e00ull);
    }
    if (jack_atlas) for (unsigned id:{466u,467u}) {
        const auto t=0xadeae0+320*id;
        // Resident dimensions from the 256x256 TIM2 via the 0x109FAC parser
        // (width store at 0x10A00C). The replay does not claim a live allocation.
        st16(t+22,256);
        st16(t+24,256);
        st64(t+32,0x621313000ull);
    }
    std::memset(g_ram+gen::display+52,0,48);
    st32(gen::display+64,bank_index);st32(gen::display+100,0);
    st32(0xc265d0,128);st32(0xc265d4,128);st32(0xc265d8,128);st32(0xc265dc,128);
    st64(0xa7a778,0x80808080);st32(0xa7a798,0);
    st32(0xa7a78c,0);st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);
    Cpu c{};c.budget=1000000;c.r[4].w[0]=gen::display;c.r[29].w[0]=gen::stack;c.r[31].w[0]=ret;
    c.r[28].w[0]=gen::gp;
    if(ret==0x1cf5f8 || ret==0x1cf5f9) {
        c.r[22].w[0]=gen::display;
        const auto code=ld32(0x1cf5f4);
        if(ret==0x1cf5f9) st32(0x1cf5f4,code^1u);
        gen::unit_0033(c,411,0);
        if(ret==0x1cf5f9) {st32(0x1cf5f4,code);ret=0x1cf5f8;}
    } else if(ret==0x18bb80 || ret==0x18bb81) {
        // Real 18BB2C entry in the existing 18B828 frame. Only the
        // requested index has a resident slot. r16 is not the side.
        constexpr unsigned dialogue=0x1d00000;
        st32(dialogue+1156,0);
        for (unsigned i=0;i<3;++i) st32(dialogue+1160+4*i,i==side?0:UINT32_MAX);
        c.r[16].w[0]=0x1ff3b7c;
        c.r[18].w[0]=dialogue;c.r[19].w[0]=gen::display;
        const auto code=ld32(0x18bb60);
        if(ret==0x18bb81) st32(0x18bb60,code^1u); // foreign resident delay slot
        gen::unit_0022(c,449,0);
        if(ret==0x18bb81) {st32(0x18bb60,code); ret=0x18bb80;}
    } else if(ret==0x18baa0 || ret==0x123450) {
        // 125610 is the separate scaled wrapper, refused even at zero
        // scale operand; a foreign return through 1255F4 is also refused.
        c.r[5].w[0]=side;c.r[17].w[0]=side;
        gen::unit_0009(c,ret==0x18baa0?93:91,0);
    } else gen::unit_0009(c,85,0);
    if(c.pc!=ret || c.r[29].w[0]!=gen::stack) bad("retail exit/stack");
    if(ld32(gen::display)!=ld32(gen::display+4) || gen::flushes!=bool(prefix) ||
       !std::all_of(g_spr,g_spr+kScratchpadSize,[](auto x){return x==0xa5;}))bad("portrait retained old packet generation");
    Draw result{gen::draws,{},gen::flushes};
    for(const auto &value:result.values)if(value.hud && hud::portrait_family(value.hud->first.family)){
        result.intent.push_back(value.hud->first);result.intent.push_back(value.hud->second);
    }
    return result;
}
void same_geometry(const Draw &a,const Draw &b){
    if(a.values.size()!=b.values.size() || a.flushes!=b.flushes)bad("portrait native submission order changed");
    for(unsigned i=0;i<a.values.size();++i){
        const auto &x=a.values[i],&y=b.values[i];
        if(x.count!=y.count || x.topology!=y.topology || x.texture!=y.texture)bad("portrait source material changed");
        for(unsigned v=0;v<x.count;++v)if(std::memcmp(&x.vertices[v],&y.vertices[v],sizeof(screen_source::Vertex)))
            bad("portrait source geometry changed");
    }
}
std::uint64_t check_roster(const Draw &d,unsigned side,unsigned id,at1::ui_coordinates::DisplayMetrics display,unsigned owner){
    const auto portraits=list_size(ld32(0x56e2a0+16*(3*id+side)));
    const auto count=portraits+list_size(side==1?0x417420:0x417510);
    if(d.values.size()!=count || d.intent.size()!=2*count)bad("native source roster size");
    const auto &first=d.intent.front();
    if(!first.portrait.invocation || first.owner!=owner || first.frame!=14824 ||
       first.epoch!=hud::epoch.load() || first.display!=display)bad("source invocation ownership");
    for(unsigned i=0;i<count;++i)for(unsigned endpoint=0;endpoint<2;++endpoint){
        const auto &v=d.intent[2*i+endpoint];const auto xyz=at1_ui_screen::xyz(d.values[i].vertices[endpoint]);
        if(v.actual!=xyz || v.original!=xyz || v.reserved!=2*count || v.frame!=first.frame || v.display!=first.display ||
           v.owner!=first.owner || v.epoch!=first.epoch ||
           v.family!=(side==1?hud::Family::portrait_left:hud::Family::portrait_right) ||
           v.portrait!=hud::PortraitTicket{first.portrait.invocation,std::uint16_t(i),std::uint16_t(portraits)})
            bad("inexact ordered native endpoint ticket");
    }
    if(at1::dialogue_scene::producer::portraits[side-1].link.invocation!=first.portrait.invocation)
        bad("validated wrapper return did not publish its complete source roster");
    return first.portrait.invocation;
}
}
int main(int argc,char **argv) try {
    if(argc!=2) return 2;
    std::ifstream in(argv[1],std::ios::binary);
    std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(in)),{});
    if(elf.size()!=9974324) return 2;
    std::memcpy(ps2::g_ram+0x100000,elf.data()+0x1000,9938616);
    auto &patch=ps2::at1_widescreen::session();
    std::string error;
    if(!patch.bind_cold_boot(elf,error)) throw std::runtime_error(error);
    if(!patch.begin_frame(14824)) ps2::bad("source frame");
    hud::frame_provider.store(+[]()->std::uint64_t{return gen::frame;});
    std::uint64_t previous=0;
    for(unsigned mode:{0u,2u}) for(const auto metrics:{at1::ui_coordinates::DisplayMetrics{1920,1080,1920,1080,1},
                    at1::ui_coordinates::DisplayMetrics{2559,1439,2559,1439,2}}) {
        at1::window_ui::publish_display(metrics);
        for (auto [side,id] : {std::pair{0u,1u}, std::pair{1u,1u}, std::pair{2u,1u}, std::pair{1u,94u}}) {
            const auto baseline=draw(side,id,false,mode,mode?1:0);
            if (!baseline.intent.empty()) ps2::bad("disabled observer emitted intent");
            const auto candidate=draw(side,id,true,mode,mode?1:0);
            same_geometry(baseline,candidate);
            if (!side) {
                if (!candidate.intent.empty()) ps2::bad("central slot acquired side intent");
                continue;
            }
            const auto invocation=check_roster(candidate,side,id,metrics,gen::stack-144);
            if (invocation<=previous) ps2::bad("source invocation reused across draws/reset");
            previous=invocation;
            for (unsigned ret:{0x123456u,0x1cf5f9u}) {
                const auto wrong=draw(side,id,true,mode,mode?1:0,ret);
                same_geometry(baseline,wrong);
                if (!wrong.intent.empty()) ps2::bad("foreign world root acquired intent");
            }
        }
    }
    const at1::ui_coordinates::DisplayMetrics metrics{1920,1080,1920,1080,16};
    for(unsigned side:{1u,2u}) {
        at1::window_ui::publish_display(metrics);
        const auto baseline=draw(side,1,false,0,0,0x18bb80);
        const auto live_epoch=hud::epoch.load();
        for (const auto control:{Control::ordinary,Control::ordinary,Control::refresh}) {
            const auto live=draw(side,1,true,0,0,0x18bb80,control,true);
            same_geometry(baseline,live);
            const auto invocation=check_roster(live,side,1,metrics,gen::stack-112);
            if (invocation<=previous || hud::epoch.load()!=live_epoch)
                ps2::bad("same slot/stack/frame/epoch reused invocation");
            previous=invocation;
        }
        at1::window_ui::publish_display(metrics);
        for (const auto control:{Control::missing_begin,Control::missing_first,Control::reordered,
                                Control::malformed,Control::duplicate_last,Control::missing_finish,Control::reset}) {
            const auto invalid=draw(side,1,true,0,0,0x18bb80,control);
            same_geometry(baseline,invalid);
            const auto &published=at1::dialogue_scene::producer::portraits[side-1].link;
            if(published.invocation && published.epoch==hud::epoch.load())
                ps2::bad("invalid continuation published a complete current source roster");
        }
        const auto tampered=draw(side,1,true,0,0,0x18bb81);
        same_geometry(baseline,tampered);
        if (!tampered.intent.empty()) ps2::bad("foreign resident loop admitted");
        for(unsigned ret:{0x18baa0u,0x123450u}) {
            const auto a=draw(side,1,false,0,0,ret);
            const auto b=draw(side,1,true,0,0,ret);
            same_geometry(a,b);
            if (!b.intent.empty()) ps2::bad("foreign/scaled caller admitted");
        }
    }
    for (const auto ret:{0x1cf5f8u,0x18bb80u}) for (unsigned mode:{0u,2u}) {
        at1::window_ui::publish_display(metrics);
        const auto baseline=draw(1,1,false,mode,1,ret,Control::rollover);
        at1::window_ui::publish_display(metrics);
        const auto split=draw(1,1,true,mode,1,ret,Control::rollover);
        same_geometry(baseline,split);
        if(split.flushes!=1 || split.values.size()!=11)ps2::bad("native ordered flush lost a portrait member");
        const auto invocation=check_roster(split,1,1,metrics,gen::stack-(ret==0x1cf5f8?144:112));
        if (invocation<=previous) ps2::bad("rollover reused invocation");
        previous=invocation;
    }
    const auto jack=draw(1,304,false,0,0,0x18bb80,Control::ordinary,false,true);
    const auto uv=[](unsigned u,unsigned v){return (u*16u+8u)|(std::uint64_t(v*16u+8u)<<16);};
    if(jack.values[1].texture.tex0!=0x621313000ull || jack.values[2].texture.tex0!=0x621313000ull ||
       at1_ui_screen::uv(jack.values[1].vertices[0])!=uv(447,0) || at1_ui_screen::uv(jack.values[1].vertices[1])!=uv(255,102) ||
       at1_ui_screen::uv(jack.values[2].vertices[0])!=uv(301,205) || at1_ui_screen::uv(jack.values[2].vertices[1])!=uv(255,256))
        ps2::bad("BucJack00L source native UV repeat-period changed");
    std::cout<<"PASS exact retail 1CF5F0 and 18BB5C native screen writers: ordered source roster, preserved geometry and zero GS packet writes\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
