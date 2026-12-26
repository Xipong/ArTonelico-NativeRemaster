// Executes the production validators without a game, renderer or font rasterizer.
// The synthetic original alphabet tests membership, not retail source binding.
#include "../../native/at1_text_overlay.cpp"
#include "../native_ui_text_fixture.hpp"
#include <iostream>
#include <set>

namespace story=ps2::at1_text;
namespace ui=ps2::at1_ui_text;
using Bytes=std::vector<std::uint8_t>;

static void check(bool ok,const char *why) { if(!ok)throw std::runtime_error(why); }
template<class F> static void rejects(F fn,const char *expected) {
    try { fn(); } catch(const std::runtime_error &e) {
        if(std::string_view(e.what())!=expected)
            throw std::runtime_error(std::string("expected '")+expected+"', got '"+e.what()+"'");
        return;
    }
    throw std::runtime_error("invalid text/font was accepted");
}
static void pair(Bytes &out,std::uint16_t value) {
    out.push_back(std::uint8_t(value>>8));out.push_back(std::uint8_t(value));
}
static Bytes original_font() {
    Bytes result;
    // The test alphabet has the production FontList's 2279-pair extent and
    // includes ordinary Japanese punctuation, while excluding owned glyphs.
    for(unsigned p=0x8140;result.size()<4558;++p) {
        if((p&255)<0x40 || (p&255)==0x7f || story::translated_glyph_scalar(std::uint16_t(p)))continue;
        pair(result,std::uint16_t(p));
    }
    return result;
}

int main(int argc,char **argv) { try {
    if(argc==3) {
        const auto elf=story::read_file(argv[1],16u<<20);
        story::NativeFontConfig config;std::string why;
        check(ui::configure(argv[2],elf,story::Mode::observe_only,config,why),why.c_str());
        std::set<std::uint16_t> expected;
        for(std::size_t i=0;i<ui::state.font.size();i+=2)
            expected.insert(std::uint16_t(ui::state.font[i]*256+ui::state.font[i+1]));
        for(unsigned p=0;p<65536;++p)
            check(ui::original_pair(std::uint16_t(p))==expected.contains(std::uint16_t(p)),"bound UI font domain changed");
        std::cout<<"RETAIL_UI targets="<<ui::state.targets.size()<<" exact_65536=PASS\n";
        return 0;
    }
    check(argc==1,"optional arguments: ELF UI_PACKAGE");
    const auto font=original_font();
    std::set<std::uint16_t> expected;
    for(std::size_t i=0;i<font.size();i+=2)expected.insert(std::uint16_t(font[i]*256+font[i+1]));
    const story::FontIndex index(font);
    ui::state.font=font;ui::index_original_font();
    for(unsigned p=0;p<65536;++p) {
        check(index.pairs.test(p)==expected.contains(std::uint16_t(p)),"story original alphabet changed");
        check(ui::original_pair(std::uint16_t(p))==expected.contains(std::uint16_t(p)),"UI original alphabet changed");
    }
    for(int i=66;i<story::kGlyphCount;++i) {
        auto collision=font;pair(collision,story::translated_glyph_cp932(story::glyph_scalar(i)));
        rejects([&]{story::FontIndex invalid(collision);},
                "virtual ASCII collision with bound main FontList (including punctuation)");
    }
    for(int i=0;i<story::kGlyphCount;++i) {
        ui::state.font=font;pair(ui::state.font,story::translated_glyph_cp932(story::glyph_scalar(i)));
        rejects([]{ui::index_original_font();},"UI owned/original glyph collision");
    }
    ui::state.font=font;ui::index_original_font();

    // Original punctuation and native controls remain admissible alongside
    // every owned Cyrillic/Latin glyph. The index must not reinterpret either.
    const Bytes original{0x81,0x48,'C','R',0x81,0x40,0};
    story::Target target;target.original=original;
    pair(target.replacement,0x8148);
    target.replacement.insert(target.replacement.end(),{'C','R'});
    for(int i=0;i<story::kGlyphCount;++i)pair(target.replacement,story::translated_glyph_cp932(story::glyph_scalar(i)));
    target.replacement.push_back(0);
    const auto unchanged=target.replacement;
    story::validate_target(target,index);
    check(target.virtual_ascii && target.replacement==unchanged,"story validation changed glyph bytes");
    story::validate_target(target,font);
    check(target.virtual_ascii && target.replacement==unchanged,"dynamic story validator diverged");
    auto bad=target;bad.replacement={0xef,0xfc,'C','R',0};
    rejects([&]{story::validate_target(bad,index);},"unsupported target glyph");
    bad=target;bad.replacement.erase(bad.replacement.begin()+2,bad.replacement.begin()+4);
    rejects([&]{story::validate_target(bad,index);},"protected source controls missing");

    ui::Target row;row.original=original;row.target=unchanged;
    ui::parse(row,false);ui::parse(row,true);
    check(row.controls==std::vector<std::string>{"CR"} && row.ordinary.size()==1+story::kGlyphCount,
          "UI mixed alphabet/control parse changed");
    row.original={0xef,0xfc,0};
    rejects([&]{ui::parse(row,false);},"UI glyph absent from owned/original FontList");
    row.original=original;ui::parse(row,false);row.target={0xef,0xfc,'C','R',0};
    rejects([&]{ui::parse(row,true);},"UI glyph absent from owned/original FontList");

    // Rebinding the controlled source must replace the table, never accumulate
    // glyphs across a rejected or newly configured alphabet.
    ui::state.font={0x81,0x40};ui::index_original_font();
    check(ui::original_pair(0x8140) && !ui::original_pair(0x8148),"UI font index leaked old members");

    // Two authenticated source positions may contain non-rendered CP932
    // pairs. Neither a malformed source nor unowned output inherits that right.
    ui::Target missing;missing.source=0x8c87e8+0xff000;
    missing.original=missing.target={0x81,0x40,0x81,0x40,0x81,0x40,0x93,0xda,0};
    const auto retail=missing.original;
    ui::parse_authenticated_elf_source(missing,retail);
    rejects([&]{ui::parse(missing,true);},"UI glyph absent from owned/original FontList");
    missing.source=0xa00000;
    missing.original={0x81,0x40,0x93,0xda,'C','R',0};
    const auto other=missing.original;
    ui::parse_authenticated_elf_source(missing,other);
    check(missing.controls==std::vector<std::string>{"CR"},"opaque source swallowed a protected control");
    rejects([&]{ui::parse(missing,false);},"UI glyph absent from owned/original FontList");
    rejects([&]{ui::parse_authenticated_elf_source(missing,retail);},"UI actual ELF C-string drift");
    missing.original={0x93,0x7f,0};
    const auto malformed=missing.original;
    rejects([&]{ui::parse_authenticated_elf_source(missing,malformed);},"UI glyph absent from owned/original FontList");
    missing.external=true;missing.original=other;
    rejects([&]{ui::parse_authenticated_elf_source(missing,other);},"UI actual ELF C-string drift");
    std::cout<<"FONT_VALIDATION exact_65536=PASS owned_collisions=PASS mixed_text=PASS controls=PASS reset=PASS\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;} }
