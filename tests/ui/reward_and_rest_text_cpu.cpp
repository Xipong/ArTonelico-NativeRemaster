#define main unused_ui_fixture_main
#define UI_TEST_DIALOGUE_ADMISSION
#define UI_TEST_CORE_HAS_SHARED_HEAP
#include "../native_ui_text_test.cpp"
#undef main
#include "units.hpp"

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

void rest_popup() {
    const auto source=ld32(0x8949d4);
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
          derived!=copy_slot+244,"rest message lost its source at the stock copy");
    cache(entry.target);baseline(c);
    c.r[4].w[0]=packet_context;c.r[5].w[0]=text;st8(text+31,255);
    recording=true;run(c,0x13233c);recording=false;
    const auto expected=glyphs(entry.target);
    // Spaces have advance but need not issue glyph packets.
    auto without_spaces=[](std::vector<unsigned> pairs) {
        std::erase(pairs,translated_glyph_cp932(U' '));return pairs;
    };
    check(without_spaces(drawn)==without_spaces(expected) && ld32(packet_context)>packets &&
          ld32(text)==derived && ui::state.scopes.empty(),
          "rest message did not draw the localized layout");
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
        rest_popup();
        return 0;
    } catch (const std::exception &error) {
        std::cerr<<error.what()<<'\n';return 1;
    }
}
