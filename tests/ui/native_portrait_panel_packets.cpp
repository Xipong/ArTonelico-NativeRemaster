// The Python driver extracts authenticated original AOT and the production DMA/GIF parser.
#define AT1_PACKET_TRANSPORT_HELPERS_ONLY
#include "native_packet_transport_runtime.hpp"
#include "at1_battle_hud.hpp"
#include "at1_widescreen.hpp"
#include "at1_window_ui.hpp"
#include "ps2/generated.hpp"
#include <fstream>
#include <iterator>

namespace ps2 {
[[noreturn]] void bad(const char *s) {throw std::runtime_error(s);}
// The shared production transport fixture owns its memory/watch boundaries.
// These additional operations are referenced by the retail AOT slices only.
std::uint8_t slow_ld8(unsigned){bad("slow byte load");}
void slow_st8(unsigned,std::uint8_t){bad("slow byte store");}
void slow_st64(unsigned,std::uint64_t){bad("slow doubleword store");}
void slow_ld128(unsigned,Reg128&){bad("slow quad load");}
void slow_st128(unsigned,const Reg128&){bad("slow quad store");}
bool preempt(Cpu&){bad("unexpected yield");}
void breakpoint(Cpu&,unsigned){bad("guest breakpoint");}
std::uint32_t cfc2(Cpu&,unsigned){bad("unexpected cfc2");}
void ctc2(Cpu&,unsigned,std::uint32_t){bad("unexpected ctc2");}
}
namespace gen {
using namespace ps2;
constexpr unsigned display=0x1f00000, stack=0x1e00000, owner=0x573ee0;
constexpr unsigned gp=0x1d08000, prefix_qwc=461;
struct DmaBank {
    unsigned offset, prefix;
    std::vector<std::uint8_t> raw;
    std::vector<at1::hud_packets::Vertex> intent;
};
std::vector<DmaBank> transfers;
void submit_bank(unsigned offset,unsigned qwc,unsigned prefix=0){
    auto &transfer=transfers.emplace_back(DmaBank{offset,prefix,{g_spr+offset,g_spr+offset+qwc*16},{}});
    {
        std::lock_guard lock(at1::hud_packets::mutex);
        for (const auto &item:at1::hud_packets::pending[offset/8192])
            if (at1::hud_packets::portrait_family(item.vertex.family)) transfer.intent.push_back(item.vertex);
    }
    dma_fixture::deliver(2,0x80000000u|offset,qwc);
}
void unit_0001(Cpu&,unsigned,unsigned);
void unit_0004(Cpu&,unsigned,unsigned);
void unit_0005(Cpu&,unsigned,unsigned);
void unit_0006(Cpu&,unsigned,unsigned);
void unit_0009(Cpu&,unsigned,unsigned);
void unit_0022(Cpu&,unsigned,unsigned);
void unit_0033(Cpu&,unsigned,unsigned);
enum class Control { ordinary, missing_begin, missing_first, missing_finish, reordered, malformed, duplicate_last, refresh, reset, rollover };
Control control;
unsigned callbacks, expected_parts;
std::uint64_t frame=14824;
constexpr at1::ui_coordinates::DisplayMetrics resized{1600,900,1600,900,17};
bool fixture_begin(){return control!=Control::missing_begin;}
bool fixture_finish(){return control!=Control::missing_finish;}
void fixture_writer(Cpu &c,unsigned kind){
    const unsigned index=callbacks++;
    auto &patch=at1_widescreen::session();
    if (index==0 && control==Control::missing_first) return;
    if (index==0 && (control==Control::reordered || control==Control::malformed)) {
        const auto at=c.r[29].w[0]+(kind==3?80:0)+2240;
        const auto desc=ld32(at);
        st32(at,control==Control::reordered?desc+48:1);
        patch.portrait_packet_store(c,kind);
        st32(at,desc);
    }
    patch.portrait_packet_store(c,kind);
    if (index+1==expected_parts && control==Control::duplicate_last) patch.portrait_packet_store(c,kind);
    if (!index && control==Control::refresh) {
        ++frame;
        at1::window_ui::publish_display(resized);
    }
    if (!index && control==Control::reset) at1::hud_packets::reset();
}
void unit_000F(Cpu&,unsigned,unsigned){bad("unexpected portrait animation call");}
void unit_008B(Cpu &c,unsigned entry,unsigned){
    if (entry!=123 || control!=Control::rollover) bad("unexpected DMA wait");
    c.pc=c.r[31].w[0];
}
void unit_008F(Cpu &c,unsigned entry,unsigned){
    if (control!=Control::rollover) bad("unexpected AOT rollover");
    if (entry==239) { // transport boundary: execute production DMA/GIF on original MADR/QWC
        if (!transfers.empty() || c.r[5].w[0]!=0x80002000 || c.r[6].w[0]!=511)
            bad("unexpected rollover bank/span");
        submit_bank(8192,c.r[6].w[0],prefix_qwc*16);
        ++frame;
        at1::window_ui::publish_display(resized);
    } else if (entry!=253 && entry!=132) bad("unexpected DMA entry");
    c.pc=c.r[31].w[0];
}
void unit_0003(Cpu&c,unsigned e,unsigned){
    if(e!=247 && e!=249 && e!=175 && e!=203 && e!=245 && e!=225) {
        std::cerr<<"GS state entry="<<e<<" ret="<<std::hex<<c.r[31].w[0]<<'\n';
        bad("unexpected GS state submission");
    }
    c.pc=c.r[31].w[0];
}
void unit_000A(Cpu&,unsigned,unsigned){bad("transformed list");}
void unit_000B(Cpu&,unsigned,unsigned){bad("alternate portrait");}
void unit_00B5(Cpu&,unsigned,unsigned){bad("unselected graphics producer");}
void unit_00B2(Cpu&,unsigned,unsigned){bad("unselected raster preparation");}
#include "portrait_packet_aot.inc"
}
namespace {
using namespace ps2;
namespace hud=at1::hud_packets;
using gen::Control;
struct Draw {
    std::vector<std::uint8_t> bank;
    decltype(gs::writes) words;
    std::vector<hud::Vertex> intent;
    std::vector<gen::DmaBank> transfers;
};
unsigned list_size(unsigned desc) {
    unsigned size=0;
    while (size<64 && ld32(desc+48*size)) ++size;
    if (!size || size==64) bad("fixture source list has no bounded nonempty roster");
    return size;
}
Draw draw(unsigned side,unsigned id,bool observe,unsigned mode,unsigned bank_index=0,unsigned ret=0x1cf5f8,
          Control control=Control::ordinary,bool same_epoch=false,bool jack_atlas=false) {
    if (same_epoch) {gs::writes.clear();gs::g_state={};}
    else fresh(mode);
    gs::portrait_kicks=0;
    gen::transfers.clear();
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
        // Empty GIF tags occupy the already-written prefix. The real writer
        // adds 5 QWC per sprite and calls 10694C while reserving sprite 10.
        std::memset(g_spr+bank_offset,0,prefix*16);
        st32(gen::gp-32408,kScratchpadBase);st32(gen::gp-32404,kScratchpadBase+8192);
        st32(gen::gp-32400,0x80000000);st32(gen::gp-32396,0x80002000);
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
    const auto tail=ld32(gen::display+4), size=ld32(gen::display)-tail;
    if(!size || size>8192 || size%80 || tail!=(prefix?kScratchpadBase:bank) || gen::transfers.size()!=bool(prefix))
        bad("retail ordered sprite packet count");
    gen::submit_bank(tail-kScratchpadBase,size/16);
    flush();
    Draw result{{},gs::writes,{},std::move(gen::transfers)};
    for (const auto &transfer:result.transfers) {
        result.bank.insert(result.bank.end(),transfer.raw.begin()+transfer.prefix,transfer.raw.end());
        result.intent.insert(result.intent.end(),transfer.intent.begin(),transfer.intent.end());
    }
    if(gs::portrait_kicks!=result.bank.size()/80) bad("real parser sprite count");
    return result;
}

void same_gif(const Draw &a,const Draw &b) {
    if (a.bank!=b.bank || a.words!=b.words) bad("canonical DMA/GIF bytes or register order changed");
    if (a.transfers.size()!=b.transfers.size()) bad("canonical DMA roster changed");
    for (unsigned i=0;i<a.transfers.size();++i)
        if (a.transfers[i].offset!=b.transfers[i].offset || a.transfers[i].raw!=b.transfers[i].raw)
            bad("canonical DMA bank bytes changed");
}

std::uint64_t check_roster(const Draw &d,unsigned side,unsigned id,
                           at1::ui_coordinates::DisplayMetrics display,unsigned owner) {
    const auto portraits=list_size(ld32(0x56e2a0+16*(3*id+side)));
    const auto stones=list_size(side==1?0x417420:0x417510);
    const auto count=portraits+stones;
    if (d.bank.size()!=80*count || d.intent.size()!=2*count) {
        std::cerr<<"side="<<side<<" id="<<id<<" gif="<<d.bank.size()/80<<" endpoints="<<d.intent.size()<<'\n';
        bad("source roster size");
    }
    const auto &first=d.intent.front();
    if (!first.portrait.invocation || first.owner!=owner || first.frame!=14824 ||
        first.epoch!=hud::epoch.load() || first.display!=display) bad("source invocation ownership");
    unsigned i=0;
    for (const auto &transfer:d.transfers)
    for (unsigned cursor=transfer.prefix;cursor<transfer.raw.size();cursor+=80,++i)
    for (unsigned endpoint=0;endpoint<2;++endpoint) {
        const auto &v=d.intent[2*i+endpoint];
        const auto offset=80*i+48+16*endpoint;
        std::uint64_t xyz{};
        std::memcpy(&xyz,d.bank.data()+offset,8);
        if (v.offset!=transfer.offset+cursor+48+16*endpoint || v.actual!=xyz || v.original!=xyz ||
            v.reserved!=2*count || v.frame!=first.frame || v.display!=first.display ||
            v.owner!=first.owner || v.epoch!=first.epoch ||
            v.family!=(side==1?hud::Family::portrait_left:hud::Family::portrait_right) ||
            v.portrait!=hud::PortraitTicket{first.portrait.invocation,std::uint16_t(i),std::uint16_t(portraits)})
            bad("inexact ordered endpoint ticket");
    }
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
            same_gif(baseline,candidate);
            if (!side) {
                if (!candidate.intent.empty()) ps2::bad("central slot acquired side intent");
                continue;
            }
            const auto invocation=check_roster(candidate,side,id,metrics,gen::stack-144);
            if (invocation<=previous) ps2::bad("source invocation reused across draws/reset");
            previous=invocation;
            for (unsigned ret:{0x123456u,0x1cf5f9u}) {
                const auto wrong=draw(side,id,true,mode,mode?1:0,ret);
                same_gif(baseline,wrong);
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
            same_gif(baseline,live);
            const auto invocation=check_roster(live,side,1,metrics,gen::stack-112);
            if (invocation<=previous || hud::epoch.load()!=live_epoch)
                ps2::bad("same slot/stack/frame/epoch reused invocation");
            previous=invocation;
        }
        at1::window_ui::publish_display(metrics);
        for (const auto control:{Control::missing_begin,Control::missing_first,Control::reordered,
                                Control::malformed,Control::duplicate_last,Control::missing_finish,Control::reset}) {
            const auto invalid=draw(side,1,true,0,0,0x18bb80,control);
            same_gif(baseline,invalid);
            const auto prefix=(control==Control::duplicate_last || control==Control::missing_finish)?
                2*(invalid.bank.size()/80-1):0;
            if (invalid.intent.size()!=prefix || std::any_of(invalid.intent.begin(),invalid.intent.end(),
                [prefix](const auto &v){return v.portrait.ordinal>=prefix/2;}))
                ps2::bad("invalid continuation emitted a complete/new roster");
        }
        const auto tampered=draw(side,1,true,0,0,0x18bb81);
        same_gif(baseline,tampered);
        if (!tampered.intent.empty()) ps2::bad("foreign resident loop admitted");
        for(unsigned ret:{0x18baa0u,0x123450u}) {
            const auto a=draw(side,1,false,0,0,ret);
            const auto b=draw(side,1,true,0,0,ret);
            same_gif(a,b);
            if (!b.intent.empty()) ps2::bad("foreign/scaled caller admitted");
        }
    }
    for (const auto ret:{0x1cf5f8u,0x18bb80u}) for (unsigned mode:{0u,2u}) {
        at1::window_ui::publish_display(metrics);
        const auto baseline=draw(1,1,false,mode,1,ret,Control::rollover);
        at1::window_ui::publish_display(metrics);
        const auto split=draw(1,1,true,mode,1,ret,Control::rollover);
        same_gif(baseline,split);
        if (split.transfers[0].intent.size()!=20 || split.transfers[1].intent.size()!=2)
            ps2::bad("real 10+1 rollover lost a source endpoint");
        const auto invocation=check_roster(split,1,1,metrics,gen::stack-(ret==0x1cf5f8?144:112));
        if (invocation<=previous) ps2::bad("rollover reused invocation");
        previous=invocation;
    }
    const auto jack=draw(1,304,false,0,0,0x18bb80,Control::ordinary,false,true);
    const auto read=[&](unsigned n,unsigned byte) {
        std::uint64_t q{};
        std::memcpy(&q,jack.bank.data()+80*n+byte,8);
        return q;
    };
    const auto uv=[](unsigned uf,unsigned vf){return uf*16u+8u|(std::uint64_t(vf*16u+8u)<<16);};
    if (read(1,16)!=0x156 || read(2,16)!=0x156 || read(1,24)!=0x621313000ull || read(2,24)!=0x621313000ull ||
        read(1,40)!=uv(447,0) || read(1,56)!=uv(255,102) ||
        read(2,40)!=uv(301,205) || read(2,56)!=uv(255,256))
        ps2::bad("BucJack00L original type-3 TEX0/UV packets disagree with the repeat-period replay");
    std::cout<<"PASS exact retail 1CF5F0 and 18BB5C original writers (including 10+1 rollover): ordered source intent, identical DMA/GIF bytes and register order\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
