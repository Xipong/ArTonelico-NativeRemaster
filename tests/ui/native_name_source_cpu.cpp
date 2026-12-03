// Actual retail source identities and production native name/painter owners.
// The font and output sink are controlled; this is not a production-font pixel gate.
#include "../native_ink_reference.hpp"
#include "../../native/at1_ui_text.cpp"
#include "../../native/at1_name_text.cpp"
#include <fstream>
#include <iostream>
#include <iterator>
#include <source_location>
namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
#define LOAD(N,T) T slow_ld##N(std::uint32_t){throw std::runtime_error("unexpected MMIO read");}
#define STORE(N,T) void slow_st##N(std::uint32_t,T){throw std::runtime_error("unexpected MMIO write");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
#undef LOAD
#undef STORE
}
namespace {
using namespace ps2;
namespace names=at1_name_text;
namespace labels=at1_ui_text;
namespace ui=at1::native_ui;
unsigned checks{},cases{},submissions{};
bool accept=true;
ui::Canvas captured;
void check(bool value,std::source_location at=std::source_location::current()) {
    ++checks;if(!value)throw std::runtime_error("name source case "+std::to_string(cases)+" line "+std::to_string(at.line()));
}
bool font(char32_t scalar,ui::HighGlyph &tile,int &advance) {
    advance=40+int(scalar%8);
    const int bottom=scalar==U'р'?96:80;
    for(int y=16;y<bottom;++y)for(int x=4;x<30;++x)
        tile[y*48+x/2]|=(x==4 || y==16?8:15)<<(4*(x&1));
    return true;
}
bool wide_font(char32_t scalar,ui::HighGlyph &tile,int &advance) {
    font(scalar,tile,advance);
    advance=96;
    return true;
}
bool submit(ui::Canvas canvas) {
    check(ui::valid(canvas));++submissions;captured=std::move(canvas);return accept;
}
constexpr unsigned frame=0x1700000,ctx=0x1720000;
constexpr std::u32string_view translated[]{U"Лайнер",U"Орика",U"Миша",U"Джек",U"Круше",U"Радольф",
    U"Аятанэ",U"Клэр",U"Шурелия",U"Леард",U"Рейватель"};
constexpr std::uint16_t colors[]{0x1918,0x5138,0x592e,0x2a26,0x09f8,0x2a26,0x592e,0x5138,0x65a6,0x39ce,0x09f8};
Cpu prepare(unsigned index,bool right,unsigned opacity,bool fixed=false) {
    const auto slot=names::slot_base+(index%5)*480;
    const auto panel=fixed?names::fixed_panel:names::panel;
    const auto record=fixed?names::fixed_record:names::record;
    st32(names::panel_table+(fixed?20:0),panel);st32(panel+16,fixed?470:300);
    if(fixed)st32(panel+20,100);
    st32(record,names::sprite);st16(record+4,fixed?159:right?163:21);st16(record+6,fixed?17:7);
    const auto id=names::state.rows[index].id;
    st32(record+8,id-1);st32(record+12,0);
    st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);
    st16(slot,1);st8(slot+16,right?1:0);st8(slot+18,fixed?1:0);st16(slot+28,100);st16(slot+42,id);
    st8(0xc265dc,opacity);st32(frame+8,slot+16);st32(frame+32,0x11907c);st32(frame+48,0x1401ec);
    // All former packet fields contain unusable addresses/counts. Only the
    // source's independent suppression flag is meaningful to this owner.
    std::memset(g_ram+ctx,0xff,104);st32(ctx+100,0);
    Cpu c{};c.pc=0x116588;c.budget=17;
    c.r[29].d[0]=frame;c.r[31].d[0]=0x1163f4;c.r[28].d[0]=0xa7ea70;
    c.r[4].d[0]=c.r[19].d[0]=ctx;c.r[5].d[0]=c.r[16].d[0]=record;
    c.r[6].d[0]=c.r[18].d[0]=(1728+40)*16+3;
    c.r[7].d[0]=c.r[17].d[0]=(1824+90)*16+5;
    return c;
}
void accepted(unsigned index,bool right,unsigned opacity,bool fixed=false) {
    ++cases;auto c=prepare(index,right,opacity,fixed);auto expected_cpu=c;expected_cpu.pc=0x1163f4;
    const auto &row=names::state.rows[index];
    const std::vector<std::uint8_t> ram(g_ram,g_ram+kRamSize),spr(g_spr,g_spr+kScratchpadSize);
    const auto before=submissions;
    check(names::draw_high(c)==2 && submissions==before+1 && !std::memcmp(&c,&expected_cpu,sizeof(c)));
    check(std::equal(ram.begin(),ram.end(),g_ram) && std::equal(spr.begin(),spr.end(),g_spr));
    const int x=(40+(fixed?159:right?163:21))*16+3,y=(fixed?100:90)*16+5;
    unsigned rgb=0;
    for(unsigned channel=0;channel<3;++channel) {
        const auto color=index<std::size(colors)?colors[index]:row.fill;
        const unsigned tint=(((color>>(channel*5))&31)*128+15)/31;
        rgb|=std::min(255u,(tint*255+64)/128)<<(8*channel);
    }
    ui::Canvas expected;
    check(at1::text_renderer::make_label_ink(row.text,ui::LabelRole::speaker_name,x+116*8,y+6*16,
          {x/16,y/16+7,x/16+116,y/16+31},rgb,labels::bundled_label_glyph,expected,0,false));
    expected.ink_opacity=opacity;
    if (!fixed) {
        constexpr int retail_name_inset=38;
        // The original reference measures outer stroke to the speaker-side
        // panel edge. Short and long names keep the same near edge when space permits.
        const auto pinned=right ? 340-retail_name_inset-int(expected.width) : 40+retail_name_inset;
        expected.x=std::clamp(pinned,x/16,x/16+116-int(expected.width));
    }
    const auto actual_pixels=ink_reference::raster(captured),expected_pixels=ink_reference::raster(expected);
    check(actual_pixels.x==expected_pixels.x && actual_pixels.y==expected_pixels.y &&
          actual_pixels.width==expected_pixels.width && actual_pixels.height==expected_pixels.height &&
          actual_pixels.rgba==expected_pixels.rgba);
}
}
int main(int argc,char **argv)try {
    check(argc==2);std::ifstream input(argv[1],std::ios::binary);
    const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
    check(elf.size()==9974324);std::memcpy(g_ram+0x100000,elf.data()+4096,elf.size()-4096);
    source_memory_revision::replace_ram(g_ram);std::memset(g_spr,0xa5,kScratchpadSize);
    // Configuration is controlled here. Every source instruction, C-string and
    // descriptor is copied from the independently authenticated retail ELF.
    names::state.configured=true;names::state.mode=at1_text::Mode::present;
    for(unsigned i=0;i<std::size(names::names);++i) {
        names::Name row;row.id=names::names[i][0];row.source=names::names[i][1];row.text=translated[i];
        row.fill=colors[i];
        const auto end=std::find(g_ram+row.source,g_ram+row.source+128,0);check(end<g_ram+row.source+128);
        row.original.assign(g_ram+row.source,end+1);
        row.image.assign(g_ram+names::sprite+(row.id-1)*20,g_ram+names::sprite+row.id*20);
        names::state.rows.push_back(std::move(row));
    }
    for(const auto &name:names::campaign_names) {
        names::Name row;row.id=name.id;row.fill=name.fill;row.text=name.text;
        row.image.assign(g_ram+names::sprite+(row.id-1)*20,g_ram+names::sprite+row.id*20);
        names::state.rows.push_back(std::move(row));
    }
    check(labels::label_renderer.bind(font,80));labels::label_font=labels::bundled_label_glyph;
    ui::install(submit,nullptr);
    for(unsigned index=0;index<11;++index)for(bool right:{false,true})for(unsigned opacity:{64u,128u})
        accepted(index,right,opacity);
    check(names::state.rows.size()==162);
    unsigned oversized=0;
    for(unsigned index=11;index<names::state.rows.size();++index) {
        const auto &text=names::state.rows[index].text;
        unsigned width=26;
        for(std::size_t i=0;i+1<text.size();++i)width+=40+unsigned(text[i]%8);
        const bool fits=width*24<=114*96;
        for(bool right:{false,true}) {
            ++cases;auto instance=prepare(index,right,128);const auto before=submissions;
            const auto original=instance;
            if(fits) {
                check(names::draw_high(instance)==2 && instance.pc==0x1163f4 && submissions==before+1);
                check(captured.width<=116 && captured.height<=24 && captured.ink);
                for(const auto &glyph:captured.ink->glyphs)
                    check(glyph.cell_x==24*16 && glyph.cell_y==24*16);
            } else {
                check(names::draw_high(instance)==0 && submissions==before &&
                      !std::memcmp(&instance,&original,sizeof(instance)));
            }
        }
        oversized+=!fits;
        if(names::state.rows[index].id==140)check(!fits);
    }
    check(oversized>0 && oversized<std::size(names::campaign_names));
    accepted(names::state.rows.size()-1,true,64);
    accepted(0,false,128,true);
    accepted(names::state.rows.size()-1,false,64,true);
    const auto fixed_name=unsigned(std::find_if(names::state.rows.begin(),names::state.rows.end(),
        [](const auto &row){return row.id==91;})-names::state.rows.begin());
    check(fixed_name<names::state.rows.size());
    const auto authentic=prepare(fixed_name,false,128,true);
    auto widened=authentic;
    const auto before_fixed=submissions;
    check(names::draw_high(widened)==2 && widened.pc==0x1163f4 && submissions==before_fixed+1);
    check(captured.width>116 && captured.x>=199 && captured.x+int(captured.width)<=333);
    const auto header_child=names::fixed_panel+2*48;
    const auto authentic_anchor=ld32(header_child+4);
    st32(header_child+4,authentic_anchor+1);
    widened=authentic;
    check(names::draw_high(widened)==0 && submissions==before_fixed+1 &&
          !std::memcmp(&widened,&authentic,sizeof(widened)));
    st32(header_child+4,authentic_anchor);
    const auto long_name=unsigned(std::find_if(names::state.rows.begin(),names::state.rows.end(),
        [](const auto &row){return row.id==140;})-names::state.rows.begin());
    check(long_name<names::state.rows.size());
    const auto frame_width=ld32(names::name_frame+16);
    for(bool right:{false,true}) {
        ++cases;auto instance=prepare(long_name,right,128);const auto original=instance;
        st32(names::name_frame+16,293);
        const auto before=submissions;
        check(names::draw_high(instance)==2 && instance.pc==0x1163f4 && submissions==before+1);
        check(captured.width>116 && captured.x>=61 && captured.x+int(captured.width)<=319 && captured.ink);
        for(const auto &glyph:captured.ink->glyphs)check(glyph.cell_x==24*16 && glyph.cell_y==24*16);

        // A contradictory frame must not reuse an extended canvas for the
        // same exact text and fractional anchor.
        st32(names::name_frame+16,292);instance=original;
        check(names::draw_high(instance)==0 && submissions==before+1 &&
              !std::memcmp(&instance,&original,sizeof(instance)));
        st32(names::name_frame+16,frame_width);
    }
    // The width instruction substitutes one register value. The ordinary
    // balloon and its clickable body read their untouched guest descriptors.
    for(bool right:{false,true}) {
        ++cases;auto instance=prepare(long_name,right,128);
        instance.r[6].d[0]=instance.r[18].d[0]=(1728+40)*16;
        instance.r[7].d[0]=instance.r[17].d[0]=(1824+90)*16;
        st32(names::panel+16,180);st32(names::name_frame+16,173);
        st16(names::record+4,right?43:21);
        for(unsigned child=3;child<=8;++child)st32(names::panel+child*48+8,0xffff);
        auto writer=instance;
        writer.r[21].d[0]=names::name_frame;
        writer.r[22].d[0]=instance.r[6].d[0];writer.r[23].d[0]=ctx;writer.r[30].d[0]=instance.r[7].d[0];
        writer.r[29].d[0]=frame-names::child_frame_bytes;writer.r[31].d[0]=0x117d78;
        st64(writer.r[29].w[0]+2216,0x1163f4);
        const auto packet_before=writer;
        const std::vector<std::uint8_t> ram(g_ram,g_ram+kRamSize);
        auto replay=instance;
        check(names::draw_high(replay)==0 && !std::memcmp(&replay,&instance,sizeof(replay)));
        const auto actual=names::frame_width_pixels(writer,173);
        check(actual>173 && actual<=632-40-5 && std::equal(ram.begin(),ram.end(),g_ram));
        check(!std::memcmp(&writer,&packet_before,sizeof(writer)));
        const auto before=submissions;
        check(names::draw_high(instance)==2 && instance.pc==0x1163f4 && submissions==before+1);
        check(captured.width>116 && captured.x>=61 && captured.x+int(captured.width)<=40+5+int(actual)-19);
        check(std::equal(ram.begin(),ram.end(),g_ram));
        for(const auto &glyph:captured.ink->glyphs)check(glyph.cell_x==24*16 && glyph.cell_y==24*16);
        check(names::draw_high(replay)==0 && submissions==before+1); // a previous width is not reusable
        const auto tail=names::panel+3*48;
        st32(tail+8,0);st16(tail+4,181);st16(tail+6,10);
        check(names::frame_width_pixels(writer,173)==173); // active tail meets the added strip
        st32(tail+8,0xffff);
    }
    auto foreign=prepare(0,false,128,true);const auto foreign_before=foreign;
    st8(names::slot_base+18,0);const auto before_foreign=submissions;
    check(names::draw_high(foreign)==0 && submissions==before_foreign &&
          !std::memcmp(&foreign,&foreign_before,sizeof(foreign)));
    // The chosen face supplies the width; a different face cannot inherit a
    // successful admission for an identical translated string.
    check(labels::label_renderer.bind(wide_font,80));
    auto wide=prepare(0,false,128);const auto wide_before=wide;const auto before_wide=submissions;
    check(names::draw_high(wide)==0 && submissions==before_wide && !std::memcmp(&wide,&wide_before,sizeof(wide)));
    check(labels::label_renderer.bind(font,80));
    accepted(0,false,128);
    auto c=prepare(0,false,128);const auto retained=ink_reference::raster(captured);
    const auto unowned=[&](auto mutate,auto repair) {
        ++cases;c=prepare(0,false,128);mutate();const auto before=c;const auto count=submissions;
        const std::vector<std::uint8_t> ram(g_ram,g_ram+kRamSize);
        check(names::draw_high(c)==0 && submissions==count && !std::memcmp(&c,&before,sizeof(c)));
        check(std::equal(ram.begin(),ram.end(),g_ram));repair();
    };
    unowned([&]{c.r[31].d[0]+=4;},[]{});
    unowned([&]{c.r[5].d[0]+=48;},[]{});
    unowned([]{st32(frame+32,0);},[]{});
    const auto source=names::state.rows[0].source,descriptor=names::sprite;
    const auto original=ld8(source);
    unowned([&]{st8(source,original^1);},[&]{st8(source,original);});
    const auto pixel=ld8(descriptor);
    unowned([&]{st8(descriptor,pixel^1);},[&]{st8(descriptor,pixel);});
    const auto last_descriptor=names::sprite+(165-1)*20;
    const auto last_pixel=ld8(last_descriptor);
    unowned([&]{st8(last_descriptor,last_pixel^1);},[&]{st8(last_descriptor,last_pixel);});
    unowned([]{st32(names::record+8,60-1);st16(names::slot_base+42,60);},[]{});
    const auto opcode=ld32(0x116588);
    unowned([&]{st32(0x116588,opcode^1);},[&]{st32(0x116588,opcode);});
    accepted(0,false,128);
    // Restore invalidates proof even when the RAM allocation keeps its address.
    std::memcpy(g_ram+0x116588,&opcode,4);g_ram[0x116588]^=1;source_memory_revision::replace_ram(g_ram);
    c=prepare(0,false,128);check(names::draw_high(c)==0);
    std::memcpy(g_ram+0x116588,&opcode,4);source_memory_revision::replace_ram(g_ram);
    accepted(0,false,128);
    c=prepare(0,false,128);const auto before=c;accept=false;bool failed=false;
    try{(void)names::draw_high(c);}catch(const std::runtime_error &){failed=true;}
    check(failed && !std::memcmp(&c,&before,sizeof(c)));
    ui::submitter=nullptr;failed=false;
    try{(void)names::draw_high(c);}catch(const std::runtime_error &){failed=true;}
    check(failed && !std::memcmp(&c,&before,sizeof(c)));
    c=prepare(0,false,0);const auto count=submissions;
    check(names::draw_high(c)==2 && c.pc==0x1163f4 && submissions==count);
    check(!retained.rgba.empty());
    std::cout<<"native name source: "<<cases<<" cases, "<<checks<<" checks; synthetic font, actual retail owners\n";
} catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
