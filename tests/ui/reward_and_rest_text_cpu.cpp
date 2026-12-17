#define main unused_ui_fixture_main
#define UI_TEST_DIALOGUE_ADMISSION
#include "../native_ui_text_test.cpp"
#undef main
#include "units.hpp"
#include "ui/text/help_art.hpp"

namespace {
constexpr unsigned end=0x1fff000, owner=0x1900000, inputs=0x1901000, widget=0x4a4788;
constexpr unsigned copy_slot=0xc3fb98, text=copy_slot+64, heap=0xe00000;
bool recording{};
std::vector<unsigned> drawn;

std::vector<unsigned> glyphs(std::span<const std::uint8_t> characters) {
    std::vector<unsigned> pairs;
    for (std::size_t i=0;i+1<characters.size();i+=2)
        pairs.push_back(256u*characters[i]+characters[i+1]);
    return pairs;
}

void run(Cpu &c,unsigned entry,unsigned stop=end) {
    c.pc=entry;c.r[31].w[0]=stop;
    for (unsigned turns=0;c.pc!=stop && turns<200;++turns) {
        c.pc&=~kUnwind;
        ps2::dispatch(c,0,0);
    }
    check(c.pc==stop,"retail EE slice did not reach its continuation");
}

void cache(std::span<const std::uint8_t> characters,std::span<const std::uint8_t> original={}) {
    ui::Target fixture;
    for (const auto line:{characters,original})
        for (const auto pair:glyphs(line)) {
            fixture.ordinary.push_back(unsigned(fixture.target.size()));
            fixture.target.insert(fixture.target.end(),{std::uint8_t(pair>>8),std::uint8_t(pair)});
        }
    prepare_cache(fixture);drawn.clear();
}

void rewards() {
    const auto row=owner+96,name=row+12;
    for (const auto enemy:{0u,95u}) for (int variant=-1;variant<=3;++variant) {
        const auto source=ld32(0x6f2620+enemy*64);
        const auto &entry=ui::state.targets.at(ui::find_source(source));
        auto original=entry.original, translated=entry.target;
        if (variant>=0) for (auto *line:{&original,&translated})
            line->insert(line->end()-1,{0x82,std::uint8_t(0x60+variant)});
        st16(inputs,enemy);st16(inputs+4,std::uint16_t(variant));
        Cpu c;baseline(c);
        c.r[4].w[0]=owner;c.r[5].w[0]=1;c.r[6].w[0]=inputs;c.r[7].w[0]=inputs+4;
        c.r[8].sd[0]=-1; // no reward items, same enemy-name formatter
        run(c,0x323ab4);
        check(ui::equal(name,original),"unexpected bytes from the original reward formatter");
        for (const auto russian:{true,false}) {
            ui::state.mode=russian?Mode::present:Mode::observe_only;
            const auto &expected=russian?translated:original;
            cache(translated,original);baseline(c);
            c.r[19].w[0]=owner;c.r[22].w[0]=0;c.r[23].w[0]=packet_context;
            st32(owner+52,(1728+60)*16);st32(owner+56,(1824+78)*16);st8(0xc265dc,128);
            recording=true;
            run(c,0x323cd8,0x323e8c);
            recording=false;
            check(drawn==glyphs(expected) && ld32(packet_context)>packets,
                  "reward glyph packets used the wrong name or suffix");
            check(ld32(widget+24)==name && ui::equal(name,original) && ui::state.scopes.empty(),
                  "reward text scope changed the canonical row or descriptor");
        }
    }
}

void choice_rows() {
    ui::state.mode=Mode::present;
    using namespace menu_draw_fixture;
    constexpr unsigned table=0x417c30,caption=table+3*48,list=owner+1048,commands=list+1080;
    st32(list,table);st32(list+12,2);st32(list+16,1);st32(list+20,0);st32(list+24,commands);
    st8(0xc265dc,96);
    native::install(submit,nullptr);
    ui::label_font=raster;
    // Distinct shop producers use separate Buy/Sell C-strings for this widget.
    for(const auto labels:{0xa3c800u,0xa3eb38u})for(unsigned row=0;row<2;++row) {
        const auto source=ld32(labels+4*row);
        const auto command=commands+8*row;
        st32(command,0x00030003);st32(command+4,source);
        st32(caption+24,source);
        const auto &entry=ui::state.targets.at(ui::find_source(source));
        for(bool stale:{false,true}) {
            if(stale)st32(command+4,ld32(labels+4*(1-row)));
            const auto before=draws;
            rasterized.clear();
            cache(entry.target);
            Cpu c;baseline(c);
            c.r[16].w[0]=list;c.r[17].w[0]=row;
            c.r[4].w[0]=packet_context;c.r[5].w[0]=table;
            c.r[6].w[0]=400;c.r[7].w[0]=224+25*row;
            recording=true;
            run(c,0x119060,0x2bedf4);
            recording=false;
            check(ld32(caption+24)==source && ui::state.scopes.empty(),"choice changed the widget");
            if(stale) {
                check(draws==before && !drawn.empty(),"stale choice accepted native ink");
                continue;
            }
            check(draws==before+1 && drawn.empty() && ld32(packet_context)==packets &&
                  rasterized==(row?U"Продать":U"Купить") && presented.raster_scale==4 &&
                  presented.x>=410 && presented.x+presented.width<=580 &&
                  presented.y>=224+25*row && presented.y+presented.height<=247+25*row,
                  "choice failed to use the native 4x label renderer within its own row");
        }
    }
    native::install(nullptr,nullptr);
}

void town_rows() {
    using namespace menu_draw_fixture;
    constexpr unsigned table=0x895570,shadow=table+2*48,face=table+3*48;
    constexpr unsigned list=owner+1036,commands=list+1080;
    st32(list,table);st32(list+4,413);st32(list+8,20);
    st32(list+12,4);st32(list+16,3);st32(list+20,0);st32(list+24,commands);
    st8(0xc265dc,96);
    native::install(submit,nullptr);
    ui::label_font=raster;
    for(unsigned item=0;item<=24;++item) {
        const auto row=item==24?3:item%3,command=commands+24*row;
        const auto source=item==24?0xa398a8:ld32(0x895450+12*item);
        st32(command,0x00030002);st32(command+4,source);
        st32(command+8,0x00030003);st32(command+12,source);
        st32(command+16,0);st32(command+20,row==3);
        st32(shadow+24,source);st32(face+24,source);
        const auto &entry=ui::state.targets.at(ui::find_source(source));
        const auto before=draws;
        rasterized.clear();
        cache(entry.target);
        Cpu c;baseline(c);
        c.r[16].w[0]=list;c.r[17].w[0]=row;
        c.r[4].w[0]=packet_context;c.r[5].w[0]=table;
        c.r[6].w[0]=413;c.r[7].w[0]=20+30*row;
        recording=true;
        run(c,0x119060,0x2bedf4);
        recording=false;
        const int center=413+99,top=20+30*int(row);
        check(draws==before+2 && drawn.empty() && ld32(packet_context)==packets &&
              presented.raster_scale==4 && presented.x>=center-90 &&
              presented.x+int(presented.width)<=center+90 &&
              std::abs(2*(presented.x-center)+int(presented.width))<=1 &&
              presented.y>=top+2 && presented.y+int(presented.height)<=top+26 &&
              rasterized.size()==2*entry.ordinary.size(),
              "town title/shadow failed to fit the 200x30 plate");
        if(item==1)check(rasterized.starts_with(U"Гостиница «Под башней»"),"town quotes lost");
    }
    native::install(nullptr,nullptr);
}

void help_plates() {
    namespace art=ps2::at1_save_phase_art;
    namespace help=ps2::at1_ui_text::help_art;
    using namespace menu_draw_fixture;
    constexpr unsigned rgb=0x1430000;
    check(art::illustrated_help==help::localize,"Help title hook was not installed");
    const auto source=help::topics.row(2,0)-8;
    const auto accepted=ld32(source);
    st32(source,ld32(help::topics.row(0,0)-8));
    check(help::title(2).empty(),"redirected Help title accepted");
    st32(source,accepted);
    for(unsigned i=0;i<help::topics.topics;++i)
        check(!help::title(i).empty(),"missing translated Help title");
    const auto page=std::find_if(std::begin(help::pages),std::end(help::pages),
        [](auto p){return p.topic==2 && p.inn_and_camp;});
    check(page!=std::end(help::pages),"missing synthesis Help resource");
    std::vector<std::uint8_t> original(art::bytes,0x55);
    original[0]=17;original[1]=14;original[2]=19;
    copy_to_ram(rgb,original.data(),original.size());
    st32(0x58e058,rgb-0x6b640);st32(0xa7d628,640);st32(0xa7d62c,448);st32(0xa7d630,1);
    Cpu c{};baseline(c);
    c.r[23].w[0]=rgb;c.r[31].w[0]=0x134248;
    art::before_pack(c);
    check(ui::equal(rgb,original),"non-Help image matching only the first pixel was rewritten");

    // Exercise post-admission drawing without shipping any game artwork.
    refused_glyph=U'Л';
    help::paint_page(rgb,*page);
    check(ui::equal(rgb,original),"failed third caption left a half-localized page");
    refused_glyph=0;
    rasterized.clear();
    help::paint_page(rgb,*page);
    check(rasterized==U"ГрасмелкГостиницаЛагерь","incomplete synthesis Help labels");
    for(unsigned y=0;y<art::height;++y)for(unsigned x=0;x<art::width;++x) {
        const auto i=art::offset(x,y);
        const bool panel=(15<=y && y<50 && 248<=x && x<592) ||
            (70<=y && y<107 && ((132<=x && x<258) || (396<=x && x<510)));
        check(ld8(rgb+i+3)==original[i+3] && (panel || !std::memcmp(g_ram+rgb+i,original.data()+i,3)),
              "Help caption touched alpha, illustration or page counter");
    }
    check(!ui::equal(rgb,original),"Help caption emitted no ink");
}

void popup(unsigned operand) {
    const auto source=ld32(operand);
    const auto &entry=ui::state.targets.at(ui::find_source(source));
    ui::state.mode=Mode::present;
    Cpu c;baseline(c);c.r[4].w[0]=text;
    run(c,0x131a8c);
    st16(copy_slot,0);st16(text+22,352);st16(text+24,352);st8(text+30,13);
    baseline(c);c.r[29].w[0]-=112;st64(c.r[29].w[0]+104,0x13f4ac);
    c.r[17].w[0]=copy_slot;c.r[30].w[0]=source;
    run(c,0x13f2ac,0x13f2f4);
    const auto derived=ld32(text);
    check(ui::equal(copy_slot+244,entry.original) && derived==ps2::at1_text::slots[0].pointer &&
          derived!=copy_slot+244,"popup lost its source at the stock copy");
    const auto &layout=ps2::at1_text::slots[0].layout;
    auto visible=[](std::span<const std::uint8_t> bytes) {
        auto pairs=glyphs(bytes);
        std::erase(pairs,translated_glyph_cp932(U' '));
        std::erase(pairs,0x4352u); // wrapping may replace a blank with CR
        return pairs;
    };
    check(visible(layout)==visible(entry.target),"copy changed the localized text or button control");
    // IM00 is drawn by the prompt renderer, outside the ordinary glyph slice.
    if(!entry.controls.empty() && std::ranges::find(entry.controls,"IM00")!=entry.controls.end())return;
    cache(entry.target);baseline(c);
    c.r[4].w[0]=packet_context;c.r[5].w[0]=text;st8(text+31,255);
    recording=true;run(c,0x13233c);recording=false;
    std::erase(drawn,translated_glyph_cp932(U' '));
    check(drawn==visible(entry.target) && ld32(packet_context)>packets &&
          ld32(text)==derived && ui::state.scopes.empty(),
          "popup did not draw the localized layout");
}
}

namespace gen {
void record_glyph(Cpu &c) {
    if(recording) {
        const auto current=ld32(c.r[16].w[0]+36);
        drawn.push_back(256u*ld8(current)+ld8(current+1));
    }
}
}

namespace ps2 {
void bad_entry(Cpu &,unsigned pc) {throw std::runtime_error("unexpected generated entry "+std::to_string(pc));}
void call(Cpu &c,unsigned address,unsigned depth) {c.pc=address;dispatch(c,0,depth);}
void dispatch(Cpu &c,unsigned,unsigned depth) {
    const auto address=c.pc&~kUnwind, entry=(address&0x3fff)/4;
    switch(address&~0x3fff) {
    case 0x114000:gen::unit_0005(c,gen::entries_0005[entry],depth);return;
    case 0x118000:gen::unit_0006(c,gen::entries_0006[entry],depth);return;
    case 0x130000:gen::unit_000C(c,gen::entries_000C[entry],depth);return;
    case 0x13c000:gen::unit_000F(c,gen::entries_000F[entry],depth);return;
    case 0x320000:gen::unit_0088(c,gen::entries_0088[entry],depth);return;
    case 0x3d0000:gen::unit_00B4(c,gen::entries_00B4[entry],depth);return;
    case 0x3d4000:gen::unit_00B5(c,gen::entries_00B5[entry],depth);return;
    case 0x3d8000:gen::unit_00B6(c,gen::entries_00B6[entry],depth);return;
    case 0x3dc000:gen::unit_00B7(c,gen::entries_00B7[entry],depth);return;
    default:bad_entry(c,address);
    }
}
}

int main(int argc,char **argv) {
    try {
        check(argc==3,"ELF PACKAGE");
        const auto elf=ps2::at1_text::read_file(argv[1],16u<<20);
        const auto ph=ps2::at1_text::word(elf,28);
        const auto size=ps2::at1_text::word(elf,ph+16);
        std::copy_n(elf.begin()+ps2::at1_text::word(elf,ph+4),size,g_ram+ps2::at1_text::word(elf,ph+8));
        std::string why;
        attempted=true;config.mode=Mode::present;config.targets.emplace_back();config.blob.resize(32);
        check(ui::configure(argv[2],elf,Mode::present,{},why),why.c_str());
        ui::state.proportional=true;seed_ui_fixture_metrics({5,0});
        config.proportional=true;config.virtual_ascii=true;config.font=ui::state.font;
        for(auto &metric:config.metrics)metric={10,10};
        config.blank={5,0};config.guest_blob=heap;
        std::copy(config.blob.begin(),config.blob.end(),g_ram+heap);
        check(ui::publish(heap+ui::state.pool_offset,why),why.c_str());
        rewards();
        choice_rows();
        help_plates();
        town_rows();
        popup(0x8949d4); // post-rest recovery
        popup(0x82fb34); // plaza cat
        // Complete retail shop, five inn, and synthesis tutorial tables.
        // Each has its own pointer entries, independent of EVD translations.
        for(unsigned i=0;i<13;++i)popup(0x896f98+4*i);
        for(unsigned i=0;i<18;++i)
            for(unsigned j=0;j<11;++j)popup(0x715448+52*i+4*j);
        for(unsigned i=0;i<5;++i)
            for(unsigned j=0;j<5;++j)popup(0x8971d0+28*i+4*j);
        for(unsigned i=0;i<17;++i)popup(0x8bdaac+8*i);
        return 0;
    } catch (const std::exception &error) {
        std::cerr<<error.what()<<'\n';return 1;
    }
}
