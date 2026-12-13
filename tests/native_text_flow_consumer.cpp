// Exercise the actual dialogue adapter, with RAM/metrics as explicit inputs.
// Unused configure/render/allocator sections are removed at link time; no mocks
// replace the production planner or the source control parser.
#include "../native/at1_text_overlay.cpp"
#include <cassert>
#include <iostream>
#define AT1_FIXTURE_ABORT_MMIO
#include "fixtures/ee_ram_only.hpp"
int main() {
    using namespace ps2;using namespace ps2::at1_text;
    constexpr unsigned text=0x150000;
    auto put16=[](unsigned p,unsigned v){g_ram[p]=v;g_ram[p+1]=v>>8;};
    put16(text+22,24);put16(text+24,24);put16(text+28,2);
    put16(text+174,100);put16(text+176,100);g_ram[text+30]=1;
    config.metrics.fill({10,10});config.metrics[kRussianCount]={4,0};config.blank={4,0};
    Target t;t.virtual_ascii=true;
    t.replacement={0x84,0x50,0xf0,0x40,'C','L','R','E',0x84,0x51,0x84,0x52,0};
    auto out=plan_layout(t,text);
    assert((out.layout==Bytes{0x84,0x50,0xf0,0x40,'C','R','C','L','R','E',0x84,0x51,0x84,0x52,0}));
    assert((out.offsets==std::vector<std::uint32_t>{0,2,10,12}));
    assert((out.advances==std::vector<std::uint32_t>{10,4,10,10}));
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
    const auto wrapped=[&](std::u32string_view input,std::u32string_view expected) {
        const auto lower=[&](std::u32string_view value) {
            Bytes b;
            for(auto ch:value) {
                if(ch==U'|')b.insert(b.end(),{'C','R'});
                else if(ch==U'#')b.insert(b.end(),{'C','L','R','E'});
                else pair(b,translated_glyph_cp932(ch));
            }
            b.push_back(0);return b;
        };
        t.replacement=lower(input);
        assert(plan_layout(t,text).layout==lower(expected));
    };
    wrapped(U"слово и удар",U"слово |и удар");
    wrapped(U"тест #Н#а дом",U"тест |#Н#а дом");
    wrapped(U"цена 10 #000",U"цена |10 #000");
    wrapped(U"слово и |удар",U"слово и |удар");
    wrapped(U"слово и игрушка",U"слово и |игрушка"); // too wide together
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
}
