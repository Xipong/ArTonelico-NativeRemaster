#include "ps2/fpu.hpp"
#define main unused_full_ui_main
#include "../native_ui_text_test.cpp"
#undef main

namespace {
struct Glyph {
    std::uint16_t pair;
    float x,y,z;
    std::uint32_t cell;
    bool operator==(const Glyph &) const = default;
};
std::vector<Glyph> glyphs;
constexpr unsigned owner=0x1600000, slot=0xc3f958, terminator=0x1fff000;
}
namespace gen {
void save_location_source(Cpu&);
void save_location_draw(Cpu&,bool);
void unit_0004(Cpu&,unsigned,unsigned);
void unit_000B(Cpu&,unsigned,unsigned);

void unit_000C(Cpu &c,unsigned entry,unsigned) {
    // The font-cache warmup runs before the first projected glyph.
    check(entry==103 && c.r[31].w[0]==0x12c2ec,"unexpected font warmup");
    c.pc=c.r[31].w[0];
}
}
void record_save_glyph(Cpu &c) {
    // This is the original run renderer's boundary to the projected glyph
    // packet writer. Record its full input, with no GPU or font upload.
    const auto p=c.r[5].w[0];
    glyphs.push_back({std::uint16_t(ld8(p)*256+ld8(p+1)),std::bit_cast<float>(c.f[12]),
        std::bit_cast<float>(c.f[13]),std::bit_cast<float>(c.f[14]),c.r[6].w[0]});
    c.pc=c.r[31].w[0];
}
void load_save_fixture_elf(const Bytes &elf) {
    const auto ph=at1_text::word(elf,28);
    const auto count=elf[44]|(unsigned(elf[45])<<8);
    for(unsigned i=0;i<count;++i) {
        const auto off=ph+i*32;
        if(at1_text::word(elf,off)!=1)continue;
        const auto src=at1_text::word(elf,off+4), va=at1_text::word(elf,off+8), n=at1_text::word(elf,off+16);
        check(va+n<=kRamSize && src+n<=elf.size(),"save fixture ELF segment range");
        std::copy_n(elf.begin()+src,n,g_ram+va);
    }
}
unsigned save_location_source(unsigned area) {
    st16(slot+16,area);
    st32(owner+32768+28872,slot);
    Cpu c{};baseline(c);c.r[12].w[0]=8;c.r[18].w[0]=owner;
    gen::save_location_source(c);
    const auto source=ld32(0x844418+4*area);
    check(ld32(0x42b1a8)==source && ld32(0x42b778)==source,"retail save lookup did not set both location widgets");
    return source;
}
std::vector<Glyph> draw(unsigned widget,bool translated) {
    Cpu c{};baseline(c);c.r[4].w[0]=packet_context;c.r[5].w[0]=widget;
    c.r[6].w[0]=0x1760000;c.r[31].w[0]=terminator;
    glyphs.clear();
    gen::save_location_draw(c,translated);
    check(c.pc==0x12d640,"save fixture did not run the original 3D text loop");
    return glyphs;
}
void assert_drawn(std::span<const Glyph> run,std::span<const std::uint8_t> text) {
    check(run.size()*2+1==text.size(),"wrong number of projected glyphs");
    for(std::size_t i=0;i<run.size();++i) {
        check(run[i].pair==text[2*i]*256+text[2*i+1],"wrong projected glyph pair");
        check(run[i].cell==run[0].cell && run[i].x==run[0].x+i*run[0].cell,
              "glyph spacing left the stock projection");
    }
}
void verify_time_captions() {
    constexpr unsigned source=0x94d2d8, descriptor_size=48;
    const auto row=ui::find_source(source);
    check(row<ui::state.targets.size(),"time caption absent from campaign package");
    const auto &target=ui::state.targets[row];
    for(const auto widget:{0x42b1c0u,0x42b790u}) {
        const auto numeric=widget+descriptor_size;
        Bytes original_descriptors(ram_access_range(widget,2*descriptor_size),
                                   ram_access_range(widget,2*descriptor_size)+2*descriptor_size);
        check(ld16(numeric+12)==20,"time number type drift");
        const auto stock=draw(widget,false), localized=draw(widget,true);
        assert_drawn(stock,target.original);assert_drawn(localized,target.target);
        check(localized[0].x==stock[0].x && localized[0].y==stock[0].y &&
              localized[0].z==stock[0].z,"time caption changed authored projection");
        check(localized.size()*localized[0].cell<=ld16(numeric+4)-ld16(widget+4)-12,
              "time caption overlaps the numeric rail");
        ui::state.mode=Mode::observe_only;
        check(draw(widget,true)==stock,"observe-only time caption changed the Japanese run");
        ui::state.mode=Mode::present;
        check(equal_guest(widget,original_descriptors),"time or numeric descriptor changed");
        // Even a translated static literal cannot enter this slot if its
        // real numeric neighbor is no longer the expected owner.
        st16(numeric+12,15);
        check(draw(widget,true)==stock,"unrecognized numeric owner admitted a time caption");
        st16(numeric+12,20);
    }
    std::cout<<"SAVE_TIME both_type15_templates=PASS stock_projection=PASS numeric_rail=PASS\n";
}
int main(int argc,char **argv) {try {
    check(argc==3 || argc==4,"ELF PACKAGE [SLOT_HEADER]");
    const auto elf=at1_text::read_file(argv[1],16u<<20);
    load_save_fixture_elf(elf);
    at1_text::NativeFontConfig font;std::string why;
    check(ui::configure(argv[2],elf,Mode::observe_only,font,why),why.c_str());
    ui::state.mode=Mode::present;
    std::copy(ui::state.blob.begin(),ui::state.blob.end(),g_ram+0xe00000);
    check(ui::publish(0xe00000,why),why.c_str());
    verify_time_captions();
    if(argc==3)return 0;
    const auto header=at1_text::read_file(argv[3],48);
    check(header.size()==48 && header[0] && header[8]==10 && header[16]+256*header[17]==681,
          "QA slot 01 header drift");
    std::copy(header.begin(),header.end(),g_ram+slot);
    for(const auto area:{681u,683u}) {
        const auto source=save_location_source(area);
        check(source==(area==681?0xa1bc08u:0xa1bc20u),"unexpected pinned save area");
        const auto row=ui::find_source(source);
        check(row<ui::state.targets.size(),"location missing from campaign package");
        const auto &target=ui::state.targets[row];
        for(const auto widget:{0x42b190u,0x42b760u}) {
            const auto stock=draw(widget,false), localized=draw(widget,true);
            assert_drawn(stock,target.original);assert_drawn(localized,target.target);
            check(localized[0].x==stock[0].x && localized[0].y==stock[0].y &&
                  localized[0].z==stock[0].z && ld32(widget+24)==source,
                  "localized save location changed the stock anchor or descriptor");
            check(localized.size()*localized[0].cell<=ld16(widget+52)-ld16(widget+4)-12,
                  "localized save location overlaps the play-time label");
            ui::state.mode=Mode::observe_only;
            check(draw(widget,true)==stock,"observe-only save text changed the original run");
            ui::state.mode=Mode::present;
        }
    }
    st16(slot+16,681);check(equal_guest(slot,header),"save header changed while drawing");
    std::cout<<"SAVE_LOCATION area=681/683 both_widgets=PASS source_projection_measurement=PASS\n";
    return 0;
}catch(const std::exception &error){std::cerr<<error.what()<<'\n';return 1;}}
