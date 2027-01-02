// Exercise the actual dialogue adapter, with RAM/metrics as explicit inputs.
// Unused configure/render/allocator sections are removed at link time; no mocks
// replace the production planner or the source control parser.
#include "../native/at1_text_overlay.cpp"
#include <cassert>
#include <iostream>
#define AT1_FIXTURE_ABORT_MMIO
#include "fixtures/ee_ram_only.hpp"
int main(int argc,char **argv) {
    using namespace ps2;using namespace ps2::at1_text;
    constexpr unsigned text=0x150000;
    auto put16=[](unsigned p,unsigned v){g_ram[p]=v;g_ram[p+1]=v>>8;};
    put16(text+22,24);put16(text+24,24);put16(text+28,2);
    put16(text+174,100);put16(text+176,100);g_ram[text+30]=1;
    config.metrics.fill({10,10});config.metrics[kRussianCount]={4,0};config.blank={4,0};
    if(argc==5) {
        // Python supplies the compiler's exact synthetic EVD row, exported
        // AT1TEXT1 and package. Authenticate the edit header and every part.
        const auto package=read_file(argv[1],1u<<20);
        const auto edits=read_edits(argv[2],hash(package.data(),package.size()));
        const auto original=read_file(argv[3],4096);
        Target row;row.original=original;row.replacement=read_file(argv[4],4096);
        const auto wire=row.replacement;
        const FontIndex font({0x81,0x67,0x81,0x68});
        validate_target(row,font,true);
        assert(edits.size()==1 && !apply_edits(row,edits.begin()->second,font) && row.replacement==wire);
        prepare_prose_quotes(row);
        assert(row.replacement==wire);
        if(row.typed_quotes) {
            g_ram[text+30]=13;
            const auto planned=plan_layout(row,text);
            Bytes ink;
            for(auto at:planned.offsets)ink.insert(ink.end(),planned.layout.begin()+at,planned.layout.begin()+at+2);
            Bytes expected;
            for(std::size_t i=0;i+1<wire.size();i+=2)if(wire[i]>=128)
                expected.insert(expected.end(),wire.begin()+i,wire.begin()+i+2);
            assert(ink==expected);
        }
        std::cout<<(row.typed_quotes?"typed":"legacy")<<" exact roundtrip\n";
        return 0;
    }
    assert(argc==1);
    Target t;t.virtual_ascii=true;
    t.replacement={0x84,0x50,0xf0,0x40,'C','L','R','E',0x84,0x51,0x84,0x52,0};
    auto out=plan_layout(t,text);
    assert((out.layout==Bytes{0x84,0x50,0xf0,0x40,'C','R','C','L','R','E',0x84,0x51,0x84,0x52,0}));
    assert((out.offsets==std::vector<std::uint32_t>{0,2,10,12}));
    assert((out.advances==std::vector<std::uint32_t>{10,0,10,10}));
    assert(out.d==24 && out.h==24 && out.v==2 && out.metric);
    // Punctuation owns the nearest nonblank glyph across ordinary spaces and
    // colour controls. A preferred word break cannot strand either side.
    t.replacement={0x84,0x50,0x84,0x51,0xf0,0x40,0xf0,0x41,0};
    auto closing=plan_layout(t,text);
    assert((closing.layout==Bytes{0x84,0x50,'C','R',0x84,0x51,0xf0,0x40,0xf0,0x41,0}));
    assert((closing.offsets==std::vector<std::uint32_t>{0,4,6,8}));
    assert((closing.advances==std::vector<std::uint32_t>{10,10,4,10}));
    t.replacement={0xf0,0x48,0xf0,0x40,0x84,0x50,0x84,0x51,0};
    auto opening=plan_layout(t,text);
    assert((opening.layout==Bytes{0xf0,0x48,0xf0,0x40,0x84,0x50,'C','R',0x84,0x51,0}));
    assert((opening.offsets==std::vector<std::uint32_t>{0,2,4,8}));
    assert((opening.advances==std::vector<std::uint32_t>{10,4,10,10}));
    t.replacement={0x84,0x50,0x84,0x51,0xf0,0x40,'C','L','R','E',0xf0,0x41,0};
    auto controlled=plan_layout(t,text);
    assert((controlled.layout==Bytes{0x84,0x50,'C','R',0x84,0x51,0xf0,0x40,'C','L','R','E',0xf0,0x41,0}));
    assert((controlled.offsets==std::vector<std::uint32_t>{0,4,6,12}));
    assert(controlled.advances==closing.advances && preflight(controlled.layout,255)==1);
    auto pair=[](Bytes &b,std::uint16_t p){b.push_back(p>>8);b.push_back(p);};
    t.replacement.clear();for(int i=0;i<7;++i)pair(t.replacement,russian_cp932(U'Ж'));t.replacement.push_back(0);
    auto word=plan_layout(t,text);
    assert((word.offsets==std::vector<std::uint32_t>{0,2,6,8,12,14,18}));
    assert(word.advances.size()==7 && preflight(word.layout,255)==3);
    // A linked word or a grouped amount that fits intact travels to the
    // next row. Retain every glyph, control and authored CR in source order.
    g_ram[text+30]=3;
    const auto lower=[&](std::u32string_view value) {
        Bytes b;
        for(auto ch:value) {
            if(ch==U'|')b.insert(b.end(),{'C','R'});
            else if(ch==U'#')b.insert(b.end(),{'C','L','R','E'});
            else pair(b,translated_glyph_cp932(ch));
        }
        b.push_back(0);return b;
    };
    const auto wrapped=[&](std::u32string_view input,std::u32string_view expected) {
        t.replacement=lower(input);
        const auto actual=plan_layout(t,text);
        if(actual.layout!=lower(expected)) {
            std::cerr<<"flow input and result (U+hex, | is CR):";
            for(char32_t cp:input)std::cerr<<' '<<std::hex<<unsigned(cp);
            std::cerr<<" ->";
            for(std::size_t i=0;i+1<actual.layout.size();) {
                const auto c=actual.layout[i];
                if(c>=128){std::cerr<<' '<<std::hex<<unsigned(translated_glyph_scalar(c*256u+actual.layout[i+1]));i+=2;}
                else {const auto control=at1_story_controls::parse(actual.layout,i,t.grammar);assert(control);std::cerr<<' '<<(control.kind==at1_story_controls::Kind::newline?'|':'#');i+=control.consumed;}
            }
            std::cerr<<'\n';std::abort();
        }
        const auto glyphs=std::count_if(input.begin(),input.end(),[](char32_t c){return c!=U'|' && c!=U'#';});
        assert(actual.offsets.size()==std::size_t(glyphs));
    };
    wrapped(U"слово и удар",U"слово |и удар");
    wrapped(U"тест #Н#а дом",U"тест |#Н#а дом");
    wrapped(U"цена 10 #000",U"цена |10 #000");
    wrapped(U"слово и |удар",U"слово и |удар");
    wrapped(U"слово и игрушка",U"слово и |игрушка"); // too wide together
    // The full retail Karulu lines stay at three/two rows, with all source
    // words and typewriter operations intact. Optional shape cannot add rows.
    g_ram[text+30]=9;
    wrapped(U"Так вот какие деревни в нижнем мире… Совсем не как в Платине.",
            U"Так вот какие деревни |в нижнем мире… |Совсем не как в Платине.");
    g_ram[text+30]=7;
    wrapped(U"Да. Это моя история.",U"Да. Это |моя история.");
    g_ram[text+30]=10;
    wrapped(U"Жизнь здесь, похоже, так и кипит.",U"Жизнь здесь, похоже, |так и кипит.");
    wrapped(U"Жизнь здесь, похоже, #так и кипит.",U"Жизнь здесь, похоже, |#так и кипит.");
    wrapped(U"Жизнь здесь,|похоже, так и кипит.",U"Жизнь здесь,|похоже, так и кипит.");
    // Plain English and the separate UI-grammar lane retain the old greedy
    // grouping even when their glyphs happen to live in the translation atlas.
    wrapped(U"Life here, perhaps, so it boils.",U"Life here, perhaps, so it |boils.");
    t.grammar=Grammar::interface_text;
    wrapped(U"Жизнь здесь, похоже, так и кипит.",U"Жизнь здесь, похоже, так |и кипит.");
    t.grammar=Grammar::dialogue;
    // If a valid candidate cannot keep a whole oversized word (or this
    // balloon mixes translated and original Japanese glyphs), keep all the
    // measured metrics/offsets from the existing non-prose path.
    const auto same_as_baseline=[&] {
        auto story=plan_layout(t,text);
        t.grammar=Grammar::interface_text;
        const auto baseline=plan_layout(t,text);
        t.grammar=Grammar::dialogue;
        assert(story.layout==baseline.layout && story.advances==baseline.advances && story.offsets==baseline.offsets);
    };
    g_ram[text+30]=3;
    t.replacement=lower(U"И сверхдлинноеимяперсонажа не потеряно.");
    same_as_baseline();
    g_ram[text+30]=10;
    t.replacement=lower(U"Жизнь здесь, похоже, так и кипит.");
    t.replacement.insert(t.replacement.end()-1,{0x82,0xa0});
    same_as_baseline();
    // Only the real common style-0 RAM slot opts into modest width. Verify
    // the same two lines, authored CR, glyph operations and colour bytes.
    constexpr unsigned common_text=0xc3fbd8;
    put16(common_text+22,24);put16(common_text+24,24);put16(common_text+28,2);
    put16(common_text+174,100);put16(common_text+176,100);g_ram[common_text+30]=5;
    // At 130 units the final word misses a 120-unit balloon by less
    // than one cell. A fixed panel must still respect its original width.
    t.replacement=lower(U"HP и MP восстановлены");
    const auto intact=plan_layout(t,common_text);
    assert(intact.layout==lower(U"HP и MP |восстановлены") && intact.offsets.size()==21 &&
           intact.adaptive_width_extra>0 && intact.adaptive_width_extra<=12 &&
           intact.d==24 && intact.h==24 && intact.v==2);
    g_ram[common_text-64+18]=1;
    const auto narrow=plan_layout(t,common_text);
    assert(!narrow.adaptive_width_extra && narrow.layout==lower(U"HP и MP |восстановлен|ы") &&
           narrow.offsets.size()==intact.offsets.size());
    g_ram[common_text-64+18]=0;
    t.replacement=lower(U"HP и MP|восстановлены");
    const auto authored=plan_layout(t,common_text);
    assert(authored.layout==t.replacement && authored.adaptive_width_extra<=12);
    // Event/199.evd:dialogue/2. The word fits at 130, but keeping its
    // short preposition with it would require 164. Release that optional
    // link before accepting an emergency cut inside the word.
    t.replacement=lower(U"для строительства");
    const auto linked=plan_layout(t,common_text);
    assert(linked.layout==lower(U"для |строительства") && linked.offsets.size()==17 &&
           linked.adaptive_width_extra>0 && linked.adaptive_width_extra<=12);
    t.replacement=lower(U"восстановлены!");
    const auto beyond_cap=plan_layout(t,common_text);
    assert(!beyond_cap.adaptive_width_extra && beyond_cap.layout.size()>t.replacement.size());
    t.replacement=lower(U"HP и MP|восстановлены!");
    const auto failed=plan_layout(t,common_text);
    assert(!failed.adaptive_width_extra && failed.layout==lower(U"HP и MP|восстановлен|ы!"));
    t.replacement=lower(U"друг сказал #бы вслепую.");
    const auto expanded=plan_layout(t,common_text);
    assert(expanded.adaptive_width_extra>0 && expanded.adaptive_width_extra<=12);
    assert(expanded.layout==lower(U"друг сказал #бы |вслепую."));
    assert(expanded.d==24 && expanded.h==24 && expanded.v==2 && expanded.offsets.size()==23);
    g_ram[common_text-64+18]=1;
    const auto alternate_style=plan_layout(t,common_text);
    assert(alternate_style.adaptive_width_extra==0 && alternate_style.layout==lower(U"друг сказал |#бы вслепую."));
    assert(alternate_style.offsets.size()==expanded.offsets.size());
    g_ram[common_text-64+18]=0;
    g_ram[common_text+30]=6;
    const auto wide_enough=plan_layout(t,common_text);
    assert(wide_enough.adaptive_width_extra==0 && wide_enough.layout==expanded.layout);
    g_ram[common_text+30]=5;
    t.replacement=lower(U"друг сказал |#бы вслепую.");
    const auto explicit_break=plan_layout(t,common_text);
    assert(explicit_break.adaptive_width_extra==0 && explicit_break.layout==t.replacement);
    // A tall ordinary balloon may fit entirely on its authored rows by
    // using slightly more space. Do not silently drop any control/glyph or
    // stretch a fixed panel, and keep the original plan above the cap.
    t.replacement=lower(U"пример номер два|первый пример|вот ещё пример");
    const auto compact=plan_layout(t,common_text);
    assert(compact.layout==t.replacement && compact.adaptive_width_extra<=40 &&
           compact.adaptive_width_extra>0 && compact.offsets.size()==43);
    g_ram[common_text-64+18]=1;
    const auto panel=plan_layout(t,common_text);
    assert(panel.adaptive_width_extra==0 && panel.layout.size()>t.replacement.size() &&
           panel.offsets.size()==compact.offsets.size());
    g_ram[common_text-64+18]=0;
    t.replacement=lower(U"и ещё совсем другой пример|первый пример|вот ещё пример");
    const auto constrained=plan_layout(t,common_text);
    assert(constrained.layout.size()>t.replacement.size() && constrained.adaptive_width_extra<=12);

    // Keep retail and alternate/mixed glyph ownership intact. The same
    // quote pair in plain story text is measured as two native glyphs.
    assert(!translated_glyph_scalar(0x8167) && !translated_glyph_scalar(0x8168));
    auto quoted=encode_edit("«Да»,");quoted.push_back(0);
    t.replacement=quoted;t.virtual_ascii=true;
    prepare_prose_quotes(t);
    assert(t.replacement==lower(U"«Да»,"));
    assert(plan_layout(t,common_text).advances==std::vector<std::uint32_t>(5,10));
    // A source-owned button sprite is not a foreign glyph: keep the
    // original four command bytes and render the adjacent quotes at their
    // measured width rather than through the full-width stock tile.
    auto button=quoted;
    button.insert(button.end()-1,{'I','M','0','0'});
    t.replacement=button;
    prepare_prose_quotes(t);
    auto native_button=lower(U"«Да»,");
    native_button.insert(native_button.end()-1,{'I','M','0','0'});
    assert(t.replacement==native_button);
    st32(0x58dfc8,0x413430);
    put16(0x413430+10,20);put16(0x413430+12,22);
    // Use real icon dimensions and a normal dialogue glyph cell.
    put16(text+22,352);put16(text+24,352);g_ram[text+30]=16;
    config.metrics[kCloseQuoteIndex]={6,5};
    const auto icon=plan_layout(t,text);
    assert(icon.layout==native_button && icon.offsets.size()==5 && icon.advances[3]==88);
    // Russian source prose can contain the intentional CP932 bar without
    // forcing both quote glyphs back to full-width stock spacing.
    auto dash=quoted;
    dash.insert(dash.begin(),{0x81,0x5c,0xf0,0x40});
    t.replacement=dash;prepare_prose_quotes(t);
    auto native_dash=lower(U"«Да»,");
    native_dash.insert(native_dash.begin(),{0x81,0x5c,0xf0,0x40});
    assert(t.replacement==native_dash);
    const auto mixed_dash=plan_layout(t,text);
    assert(mixed_dash.layout==native_dash && mixed_dash.advances.front()==352 && mixed_dash.advances[5]==88);
    put16(text+22,24);put16(text+24,24);
    const auto unchanged=[&](Bytes mixed) {
        t.replacement=mixed;
        prepare_prose_quotes(t);
        assert(t.replacement==mixed);
    };
    t.grammar=Grammar::interface_text;unchanged(quoted);
    t.copied_prose=true;
    t.replacement=quoted;prepare_prose_quotes(t);
    assert(t.replacement==lower(U"«Да»,"));
    auto positioned=quoted;
    positioned.insert(positioned.begin(),{'S','P','0','8'});
    unchanged(positioned);
    t.copied_prose=false;t.grammar=Grammar::dialogue;
    t.ordinal=0x80000000u;unchanged(quoted);t.ordinal=0;
    auto foreign=quoted;foreign.insert(foreign.end()-1,{0x82,0xa0});unchanged(foreign);
    auto unmatched=quoted;unmatched.erase(unmatched.begin()+6,unmatched.begin()+8);unchanged(unmatched);
    auto special=quoted;special.insert(special.begin(),{'#','1','M'});unchanged(special);
    auto unknown_image=button;unknown_image[unknown_image.size()-2]='F';unchanged(unknown_image);

    // Neither raw 8167 nor a stock edit implies the direction of an inner quote.
    const auto legacy=encode_edit("«Имя „слово“»");
    assert(legacy==encode_edit("“Имя “слово“”"));
    assert(!translated_glyph_scalar(inner_open_pair) && !translated_glyph_scalar(inner_close_pair));
    assert(dialogue_glyph_scalar(inner_open_pair)==U'„' && dialogue_glyph_scalar(inner_close_pair)==U'“');
    const Bytes source{0x83,0x41,0};
    Target nested;nested.original=source;
    nested.replacement=encode_edit("«Имя „слово“»",true);nested.replacement.push_back(0);
    const FontIndex font({0x81,0x67,0x81,0x68});
    const auto rejects=[](auto operation){try{operation();}catch(const std::runtime_error&){return true;}return false;};
    assert(rejects([&]{auto copy=nested;validate_target(copy,font,false);}));
    assert(rejects([&]{auto copy=nested;copy.ordinal=0x80000000u;validate_target(copy,font,true);}));
    assert(rejects([&]{FontIndex collision({0xf0,0xa7});}));
    validate_target(nested,font,true);
    assert(nested.typed_quotes && apply_edits(nested,{{0,{1,"«Имя „слово“»"}}},font)==0);
    assert(apply_edits(nested,{{0,{1,"«Имя „новое“»"}}},font)==1);
    assert(rejects([&]{auto copy=nested;apply_edits(copy,{{0,{1,"«Имя „новое»»"}}},font);}));
    assert(rejects([&]{auto copy=nested;copy.replacement[0]=0x81;copy.replacement[1]=0x67;validate_target(copy,font,true);}));
    g_ram[text+30]=2;
    const auto rows=plan_layout(nested,text);
    std::u32string visible;
    for(unsigned i=0;i<rows.offsets.size();++i) {
        const auto at=rows.offsets[i];
        const auto ch=dialogue_glyph_scalar(rows.layout[at]*256u+rows.layout[at+1]);
        if(ch==U'„')assert(i+1<rows.offsets.size() && rows.offsets[i+1]==at+2);
        if(ch==U'“')assert(i && rows.offsets[i-1]+2==at);
        visible+=ch;
    }
    assert(visible==U"«Имя „новое“»");

    // Original Japanese metrics and kinsoku punctuation remain source-native.
    // Here two fullwidth glyphs fit per row: the comma travels with its owner.
    g_ram[text+30]=2;
    t.replacement={0x82,0xa0,0x82,0xa2,0x82,0xa4,0x81,0x41,0x82,0xa6,0};
    auto japanese=plan_layout(t,text);
    assert((japanese.layout==Bytes{0x82,0xa0,0x82,0xa2,'C','R',0x82,0xa4,0x81,0x41,'C','R',0x82,0xa6,0}));
    assert(std::all_of(japanese.advances.begin(),japanese.advances.end(),[](auto a){return a==24;}));
    // A source CS30 command occupies two ordinary slots but cannot be split.
    g_ram[text+30]=1;t.replacement={'C','S','3','0',0};bool compound_refused=false;
    try{plan_layout(t,text);}catch(const std::runtime_error&){compound_refused=true;}
    assert(compound_refused);
    g_ram[text+30]=2;assert(plan_layout(t,text).layout==t.replacement);
    // Blank trimming retains its source token and published metric offset.
    g_ram[text+30]=1;config.metrics[kRussianCount]={8,0};
    t.replacement={0x84,0x50,0x84,0x51,0xf0,0x40,0};
    auto blank=plan_layout(t,text);assert(blank.layout==t.replacement && blank.advances.back()==0 && blank.offsets.back()==4);
    // Oversized text still fails before publication at the native line limit.
    t.replacement.clear();for(int i=0;i<41;++i)pair(t.replacement,russian_cp932(U'Ж'));t.replacement.push_back(0);
    bool capacity_refused=false;try{plan_layout(t,text);}catch(const std::runtime_error&){capacity_refused=true;}
    assert(capacity_refused);
    // The source adapter retains the existing geometry guard before planning.
    put16(text+26,1);bool refused=false;
    try{plan_layout(t,text);}catch(const std::runtime_error&){refused=true;}
    assert(refused);
    std::cout<<"PASS actual native dialogue flow: long Russian, Japanese kinsoku, controls, blank metrics, limits\n";
    return 0;
}
