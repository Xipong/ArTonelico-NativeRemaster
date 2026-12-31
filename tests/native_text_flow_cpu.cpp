#include "../native/at1_text_flow.hpp"
#include <array>
#include <cassert>
#include <iostream>
#include <string>
namespace flow=at1::text_flow;
using Bytes=std::vector<std::uint8_t>;
int main() {
    // Two measured words, one source colour control and one authored line break.
    const Bytes source{'A','B',' ', 'C','L','R','E', 'C','D', 'C','R', 'E',0};
    std::vector<flow::Token> tokens{
        {0,1,7,8,1,1,true},{1,1,7,7,1,1,true},{2,1,3,0,1,1,true,true},
        {3,4},{7,1,7,7,1,1,true},{8,1,7,7,1,1,true},
        {9,2,0,0,0,0,false,false,true},{11,1,7,7,1,1,true}};
    flow::Layout out;
    assert(flow::plan(source,tokens,22,out)==flow::Error::none);
    const Bytes expected{'A','B',' ', 'C','R', 'C','L','R','E', 'C','D','C','R','E',0};
    assert(out.bytes==expected && out.lines==3);
    assert((out.offsets==std::vector<std::uint32_t>{0,1,2,9,10,13}));
    assert((out.advances==std::vector<std::uint32_t>{7,7,3,7,7,7}));
    // A soft ellipsis is only a usable sentence boundary before a Russian
    // uppercase continuation. Avoid inventing breaks after decimals/initials.
    const auto preferred=[](std::u32string_view text) {
        std::vector<flow::Token> glyphs;
        for(unsigned i=0;i<text.size();++i)
            glyphs.push_back(flow::glyph(i*2,0,text[i],8,text[i]==U' '?0:8));
        flow::mark_dialogue_prose(glyphs,[&](unsigned byte){return text[byte/2];});
        return std::count_if(glyphs.begin(),glyphs.end(),[](const auto &g){return g.prose_break==flow::ProseBreak::sentence;});
    };
    assert(preferred(U"В нижнем мире… Совсем не как дома.")==1);
    assert(preferred(U"Я немного… устала.")==0);
    assert(preferred(U"П. Сидоров, маршрут 3. Москва")==0);
    assert(preferred(U"Правда?! Потом проверим.")==1);
    // An ellipsis introducing the next word must not veto the only legal
    // wrap. A standalone pause still belongs to the preceding text.
    {
        constexpr std::u32string_view text=U"Что?! …Мне?!";
        Bytes source(text.size()*2,'X');source.push_back(0);
        std::vector<flow::Token> glyphs;
        for(unsigned i=0;i<text.size();++i)
            glyphs.push_back(flow::glyph(i*2,0,text[i],1,text[i]==U' '?0:1));
        flow::mark_dialogue_prose(glyphs,[&](unsigned byte){return text[byte/2];});
        flow::Layout planned;
        assert(flow::plan(source,glyphs,6,planned,flow::Wrap::dialogue_prose,2)==flow::Error::none);
        assert(planned.lines==2 && planned.offsets.size()==text.size() && planned.offsets[6]==14);
        assert(glyphs[5].prose_break==flow::ProseBreak::sentence);
        assert(glyphs[6].glue_right && !glyphs[6].sentence_end);
    }
    assert(preferred(U"Что?! … Мне?!")==1);
    // A weak boundary preference can settle a tie between two legal
    // wraps, but must never veto the only break. No dialogue text is golden.
    const auto soft_break=[](std::u32string_view text,unsigned width,unsigned at) {
        Bytes source(text.size()*2,'X');source.push_back(0);
        std::vector<flow::Token> glyphs;
        for(unsigned i=0;i<text.size();++i)
            glyphs.push_back(flow::glyph(i*2,0,text[i],1,text[i]==U' '?0:1));
        glyphs[at].prose_break=flow::ProseBreak::discouraged;
        flow::Layout planned;
        assert(flow::plan(source,glyphs,width,planned,flow::Wrap::dialogue_prose,2)==flow::Error::none);
        assert(planned.lines==2 && planned.advances.size()==text.size());
        const auto cut=std::find(planned.bytes.begin(),planned.bytes.end(),'C');
        assert(cut!=planned.bytes.end() && cut[1]=='R');
        const auto offset=std::size_t(cut-planned.bytes.begin());
        planned.bytes.erase(cut,cut+2);
        assert(planned.bytes==source);
        return offset;
    };
    assert(soft_break(U"aaa aaa aaa",7,7)==8);
    assert(soft_break(U"aaa aaa",3,3)==8);
    // Separator ownership is at the automatic break, not the next row or
    // the visible bounds of the centered balloon. Authored/final spaces,
    // source bytes, and typewriter operations remain intact.
    const Bytes with_space{'A','B',' ','C','R','C','D',' ','E','F',' ',0};
    const std::vector<flow::Token> with_space_tokens{
        {0,1,7,7,1,1,true},{1,1,7,7,1,1,true},{2,1,3,0,1,1,true,true,false,true},
        {3,2,0,0,0,0,false,false,true},
        {5,1,7,7,1,1,true},{6,1,7,7,1,1,true},{7,1,3,0,1,1,true,true,false,true},
        {8,1,7,7,1,1,true},{9,1,7,7,1,1,true},{10,1,3,0,1,1,true,true,false,true}};
    flow::Layout separators;
    assert(flow::plan(with_space,with_space_tokens,20,separators,flow::Wrap::dialogue_prose,3)==flow::Error::none);
    assert((separators.bytes==Bytes{'A','B',' ','C','R','C','D',' ','C','R','E','F',' ',0}));
    assert((separators.advances==std::vector<std::uint32_t>{7,7,3,7,7,0,7,7,3}));
    // A native inline sprite is a measured, indivisible source token, not
    // an ordinary glyph or a zero-width control. Keep its following period.
    const Bytes prompt{'A','B',' ','I','M','0','0','.',' ','D','E',0};
    std::vector<flow::Token> prompt_tokens{
        {0,1,7,7,1,1,true},{1,1,7,7,1,1,true},{2,1,3,0,1,1,true,true,false,true},
        {3,4,10,10,1,0,false},{7,1,5,5,1,1,true,false,false,false,true},
        {8,1,3,0,1,1,true,true,false,true},{9,1,7,7,1,1,true},{10,1,7,7,1,1,true}};
    prompt_tokens[3].inline_object=true;
    flow::Layout inline_prompt;
    assert(flow::plan(prompt,prompt_tokens,32,inline_prompt,flow::Wrap::dialogue_prose,2)==flow::Error::none);
    assert(inline_prompt.advances.size()==7 && inline_prompt.lines==2);
    auto preserved_prompt=inline_prompt.bytes;
    const auto cut=std::find(preserved_prompt.begin(),preserved_prompt.end(),'C');
    assert(cut!=preserved_prompt.end() && cut[1]=='R');
    preserved_prompt.erase(cut,cut+2);
    assert(preserved_prompt==prompt);
    assert(std::search(inline_prompt.bytes.begin(),inline_prompt.bytes.end(),prompt.begin()+3,prompt.begin()+8)!=inline_prompt.bytes.end());
    // Alternate-font runs on static cards occupy columns without a glyph
    // operation. Preserve the bytes and keep the following quote on the row.
    const Bytes card{'A','B',' ','#','1','E','x','t','r','a','.', ' ','D','E',0};
    auto card_tokens=prompt_tokens;
    card_tokens[3].size=7;
    card_tokens[3].columns=3;
    for(unsigned i=4;i<card_tokens.size();++i)card_tokens[i].offset+=3;
    flow::Layout card_layout;
    assert(flow::plan(card,card_tokens,32,card_layout,flow::Wrap::readable,2)==flow::Error::none);
    assert(card_layout.lines==2 && card_layout.offsets.size()==7);
    assert(std::search(card_layout.bytes.begin(),card_layout.bytes.end(),card.begin()+3,card.begin()+11)!=card_layout.bytes.end());
    card_tokens[3].operations=1;
    assert(flow::plan(card,card_tokens,32,card_layout,flow::Wrap::readable,2)==flow::Error::input);
    prompt_tokens[3].operations=1;
    assert(flow::plan(prompt,prompt_tokens,32,inline_prompt,flow::Wrap::dialogue_prose,2)==flow::Error::input);

    const auto saved=out;
    auto refuse=[&](const Bytes &bytes,const std::vector<flow::Token> &runs,unsigned width,flow::Error wanted){
        assert(flow::plan(bytes,runs,width,out)==wanted);
        assert(out.bytes==saved.bytes && out.offsets==saved.offsets && out.advances==saved.advances && out.lines==saved.lines);
    };
    auto bad=tokens;bad[1].offset=0;refuse(source,bad,22,flow::Error::input);
    bad=tokens;bad[0].size=UINT32_MAX;refuse(source,bad,22,flow::Error::input);
    bad=tokens;bad.back().size=2;refuse(source,bad,22,flow::Error::input);
    bad=tokens;bad[6].advance=1;refuse(source,bad,22,flow::Error::input);
    refuse(source,tokens,0,flow::Error::input);
    refuse(source,tokens,65536,flow::Error::input);
    refuse(source,tokens,7,flow::Error::width);
    bad=tokens;bad.back().operations=256;refuse(source,bad,22,flow::Error::glyphs);
    // Native column capacity is independent of physical width and byte count.
    bad=tokens;bad[0].columns=255;refuse(source,bad,65535,flow::Error::width);
    Bytes breaks;std::vector<flow::Token> rows;
    for(unsigned i=0;i<20;++i){rows.push_back({i*2,2,0,0,0,0,false,false,true});breaks.insert(breaks.end(),{'C','R'});}
    breaks.push_back(0);refuse(breaks,rows,22,flow::Error::lines);
    Bytes capacity(4095,'x');capacity.push_back(0);
    std::vector<flow::Token> one{{0,4095}};
    assert(flow::plan(capacity,one,1,out)==flow::Error::none && out.bytes==capacity);
    capacity.insert(capacity.end()-1,'x');one[0].size=4096;
    assert(flow::plan(capacity,one,1,out)==flow::Error::input);
    // An unspaced run breaks at whole glyphs, keeping its closing punctuation.
    const Bytes long_word{'A','B','C','!',0};
    std::vector<flow::Token> word{{0,1,10,10,1,1,true},{1,1,10,10,1,1,true},
        {2,1,10,10,1,1,true},{3,1,10,10,1,1,true,false,false,false,true}};
    assert(flow::plan(long_word,word,30,out)==flow::Error::none);
    assert((out.bytes==Bytes{'A','B','C','R','C','!',0}));
    assert((out.offsets==std::vector<std::uint32_t>{0,1,4,5}));
    // Glue crosses multiple blanks, but an authored newline still wins.
    const Bytes spaced{'A','B',' ',' ','!',0};
    word={{0,1,10,10,1,1,true},{1,1,10,10,1,1,true},
          {2,1,2,0,1,1,true,true,false,true},{3,1,2,0,1,1,true,true,false,true},
          {4,1,10,10,1,1,true,false,false,false,true}};
    assert(flow::plan(spaced,word,24,out)==flow::Error::none);
    assert((out.bytes==Bytes{'A','C','R','B',' ',' ','!',0}));
    const auto glued=out;
    assert(flow::plan(spaced,word,23,out)==flow::Error::width);
    assert(out.bytes==glued.bytes && out.offsets==glued.offsets && out.advances==glued.advances && out.lines==glued.lines);
    const Bytes authored{'(',' ','C','R','A',0};
    word={{0,1,10,10,1,1,true,false,false,false,false,true},{1,1,4,0,1,1,true,true,false,true},
          {2,2,0,0,0,0,false,false,true},{4,1,10,10,1,1,true}};
    assert(flow::plan(authored,word,24,out)==flow::Error::none && out.bytes==authored && out.lines==2);
    // No source bytes or typewriter operations disappear when a blank's advance
    // alone would push a fitting word past the right edge.
    const Bytes trailing{'A','B',' ',0};
    word={{0,1,10,10,1,1,true},{1,1,10,10,1,1,true},
          {2,1,8,0,1,1,true,true,false,true}};
    assert(flow::plan(trailing,word,24,out)==flow::Error::none);
    assert(out.bytes==trailing && out.lines==1 && out.advances.back()==0);
    // Ink-bearing spaces cannot be hidden by trimming their advance.
    word.back().ink=8;
    assert(flow::plan(trailing,word,24,out)==flow::Error::none && out.lines==2 && out.advances.back()==8);
    // Stock envelope: exact final-cell fit, closing punctuation overhang,
    // explicit CR, refusal of a compound control and invalid half-pair.
    const Bytes jp{0x82,0xa0,0x82,0xa2,0x81,0x42,0x82,0xa4,0};
    assert(flow::stock_plain_rows(jp,2)==2);
    assert(flow::stock_plain_rows(Bytes{0x82,0xa0,0x82,0xa2,0},2)==1);
    assert(flow::stock_plain_rows(Bytes{0x82,0xa0,'C','R',0x82,0xa2,0},2)==2);
    assert(!flow::stock_plain_rows(Bytes{0x82,0xa0,'I','M','0','1',0},2));
    assert(!flow::stock_plain_rows(Bytes{0x82,0},2));
    const Bytes mixed_font{0x82,0xa0,'C','R','#','1','E','x','t','r','a',0x82,0xa2,0};
    assert(!flow::stock_plain_rows(mixed_font,3));
    const auto measure_font=[](std::size_t at){assert(at==4);return std::pair{7u,3u};};
    assert(flow::stock_rows(mixed_font,3,measure_font)==3);
    assert(flow::stock_rows(mixed_font,4,measure_font)==2);
    assert(flow::glyph(0,0x8142,0,16,16).glue_left);
    assert(flow::glyph(0,0xf040,U'«',16,16).glue_right);
    assert(flow::glyph(0,0xf041,U'»',16,16).glue_left);
    // A proportional description must use its measured pixel width rather
    // than the old 8-character grid. Four words fit on two authored rows,
    // without changing the line pitch or cutting a word.
    Bytes desc;std::vector<flow::Token> desc_tokens;
    for(char c:std::string("ABCD EFGH IJKL MNOP")) {
        const bool blank=c==' ';auto at=unsigned(desc.size());desc.push_back(c);
        desc_tokens.push_back({at,1,blank?32u:64u,blank?0u:64u,1,1,true,blank,false,blank});
    }
    desc.push_back(0);
    flow::Fit fitted;
    auto measure=[&](unsigned cell,flow::Layout &layout){
        auto scaled=desc_tokens;
        for(auto &token:scaled){token.advance=token.advance*cell/128;token.ink=token.ink*cell/128;}
        return flow::plan(desc,scaled,576,layout);
    };
    assert(flow::fit_box({576,320,128,128,32},measure,fitted));
    assert(fitted.cell_x==128 && fitted.cell_y==128 && fitted.gap==32 && fitted.layout.lines==2);
    // Two strings in the same style must not cause an independent font
    // resize: a longer run wraps at the authored size or is refused.
    auto short_measure=[&](unsigned cell,flow::Layout &layout){
        const Bytes b{'A','B','C','D',0};std::vector<flow::Token> ts;
        for(unsigned i=0;i<4;++i)ts.push_back({i,1,cell,cell,1,1,true});
        return flow::plan(b,ts,400,layout);
    };
    const auto accepted=fitted;
    assert(!flow::fit_box({400,160,128,128,32},short_measure,fitted));
    assert(fitted.layout.bytes==accepted.layout.bytes && fitted.cell_x==accepted.cell_x);
    assert(flow::fit_box({400,320,128,128,32},short_measure,fitted));
    assert(fitted.cell_x==128 && fitted.cell_y==128 && fitted.gap==32 && fitted.layout.lines==2);
    assert(!flow::fit_box({400,159,128,128,32},short_measure,fitted));
    // 18px square glyphs at 24px pitch: a 75% fit stays square,
    // and does not change either the available width or the next rule.
    const auto normal=flow::Box{9*288,4*384,288,288,96};
    const auto compact=flow::scale_role_cell(normal,216);
    assert(compact.width==normal.width && compact.height==normal.height &&
           compact.cell_x==216 && compact.cell_y==216 && compact.gap==168);
    const auto nonsquare=flow::scale_role_cell({640,512,320,288,32},256);
    assert(nonsquare.cell_x==256 && nonsquare.cell_y==230 &&
           nonsquare.cell_y+nonsquare.gap==320);
    assert(!flow::scale_role_cell(normal,289).cell_x);
    assert(!flow::scale_role_cell(normal,0).cell_x);
    // An authored static body otherwise fell back to its Japanese source
    // despite having a complete compact Russian fit in the same aperture.
    assert(flow::fit_static_panel({400,160,128,128,32},short_measure,96,fitted));
    assert(fitted.cell_x==96 && fitted.cell_y==96 && fitted.gap==64 && fitted.layout.lines==1);
    assert(!flow::fit_static_panel({400,160,128,128,32},short_measure,110,fitted));
    assert(fitted.cell_x==96 && fitted.cell_y==96 && fitted.gap==64 && fitted.layout.lines==1);

    assert(flow::choose_common_role_width(320,[](unsigned){return 4;})==320);
    // One exceptional long description previously reduced every selection
    // to the 75% font. Prefer the largest shared style that covers at least
    // 95% of feasible rows; only a genuinely overflowing row compacts.
    const auto coverage=[](unsigned d) {return d<=240?35u:d<=272?34u:d<=288?28u:d<=304?25u:18u;};
    const auto common=flow::choose_common_role_width(320,coverage);
    assert(common==272);
    std::vector<unsigned> attempted;
    assert(flow::try_role_cells(320,common,[&](unsigned cell){attempted.push_back(cell);return cell<=common;}));
    assert((attempted==std::vector<unsigned>{272}));
    attempted.clear();
    assert(flow::try_role_cells(320,common,[&](unsigned cell){attempted.push_back(cell);return cell<=240;}));
    assert((attempted==std::vector<unsigned>{272,256,240}));
    assert(flow::choose_common_role_width(320,[](unsigned d){return d==320?4u:5u;})==304);
    assert(!flow::try_role_cells(320,common,[](unsigned){return false;}));
    const Bytes body{'A','a','B','b',' ',' ', 'C','c','D','d',' ',' ', 'E','e','F','f',0};
    std::vector<flow::Token> body_tokens;
    for(unsigned i=0;i+1<body.size();i+=2) {
        const bool blank=body[i]==' ';
        body_tokens.push_back({i,2,blank?4u:10u,blank?0u:10u,1,1,true,blank,false,blank});
    }
    const std::array<std::uint8_t,2> ellipsis{0x81,0x63};
    const flow::Token mark{0,2,8,8,1,1,true,false,false,false,true};
    flow::Layout excerpt;
    assert(flow::description_excerpt(body,body_tokens,30,2,ellipsis,mark,excerpt));
    assert((excerpt.bytes==Bytes{'A','a','B','b',' ',' ','C','R','C','c','D','d',0x81,0x63,0}));
    assert(excerpt.lines==2 && body.back()==0 && body.size()==17);
    const auto prior=excerpt;
    assert(!flow::description_excerpt(body,body_tokens,7,1,ellipsis,mark,excerpt));
    assert(excerpt.bytes==prior.bytes);
    auto invalid=body_tokens;invalid[1].metric=false;
    assert(!flow::description_excerpt(body,invalid,30,2,ellipsis,mark,excerpt));
    assert(flow::description_excerpt(body,body_tokens,30,3,ellipsis,mark,excerpt) && excerpt.lines==3);
    const Bytes amount{0x84,0x40,0x81,0x40,0x82,0x51,0x82,0x54,0x82,0x4f,
                       0x81,0x40,0x82,0x4f,0x82,0x4f,0x82,0x4f,0x81,0x40,0x84,0x40,0};
    std::vector<flow::Token> amount_tokens;
    for(unsigned i=0;i+1<amount.size();i+=2) {
        const auto pair=std::uint16_t(amount[i]*256u+amount[i+1]);
        amount_tokens.push_back(flow::glyph(i,pair,0,pair==0x8140?4u:10u,pair==0x8140?0u:10u));
    }
    assert(flow::description_excerpt(amount,amount_tokens,52,1,ellipsis,mark,excerpt));
    assert((excerpt.bytes==Bytes{0x84,0x40,0x81,0x63,0})); // never present 250 of 250 000
    assert(flow::description_excerpt(amount,amount_tokens,88,1,ellipsis,mark,excerpt));
    assert((excerpt.bytes==Bytes{0x84,0x40,0x81,0x40,0x82,0x51,0x82,0x54,0x82,0x4f,
                                0x81,0x40,0x82,0x4f,0x82,0x4f,0x82,0x4f,0x81,0x63,0}));
    // Static descriptions are balanced over all occupied rows rather than
    // greedily filled, including the exact reported Impulse translation.
    // These are controlled 10-unit glyphs, not Windows font measurements.
    const auto readable=[&](std::u32string_view value,unsigned width,flow::Layout &result,
                            flow::Wrap wrap=flow::Wrap::readable, unsigned limit=20) {
        Bytes bytes;std::vector<flow::Token> measured;
        for(unsigned i=0;i<value.size();++i) {
            const auto offset=unsigned(bytes.size());
            if(value[i]==U'\n') {
                bytes.insert(bytes.end(),{'C','R'});
                measured.push_back({offset,2,0,0,0,0,false,false,true});continue;
            }
            const auto ch=value[i];
            const bool blank=ch==U' ';
            bytes.insert(bytes.end(),{0x84,std::uint8_t(0x40+i)});
            auto token=flow::glyph(offset,0x8440,ch,blank?5u:10u,blank?0u:10u);
            if(ch==U'и' && i && i+1<value.size() && value[i-1]==U' ' && value[i+1]==U' ')
                token.glue_right=true;
            measured.push_back(token);
        }
        bytes.push_back(0);
        return flow::plan(bytes,measured,width,result,wrap,limit);
    };
    const auto decode=[](std::u32string_view value,const flow::Layout &layout) {
        std::vector<std::u32string> lines(1);
        for(std::size_t at=0;at+1<layout.bytes.size();at+=2) {
            if(layout.bytes[at]=='C' && layout.bytes[at+1]=='R') {
                while(!lines.back().empty() && lines.back().back()==U' ')lines.back().pop_back();
                lines.emplace_back();
            } else lines.back().push_back(value[layout.bytes[at+1]-0x40]);
        }
        while(!lines.back().empty() && lines.back().back()==U' ')lines.back().pop_back();
        return lines;
    };
    constexpr std::u32string_view impulse=U"Резко опускает меч. Ударная волна наносит цели средний физический урон и урон ветром.";
    flow::Layout balanced;
    assert(readable(impulse,260,balanced)==flow::Error::none && balanced.lines==4);
    assert((decode(impulse,balanced)==std::vector<std::u32string>{U"Резко опускает меч.",
        U"Ударная волна наносит",U"цели средний физический",U"урон и урон ветром."}));
    assert(balanced.offsets.size()==impulse.size());
    for(std::size_t i=0;i<balanced.offsets.size();++i) {
        const auto offset=balanced.offsets[i];
        assert(balanced.bytes[offset]==0x84 && balanced.bytes[offset+1]==0x40+i);
        if(impulse[i]==U' ' && offset+3<balanced.bytes.size() &&
           balanced.bytes[offset+2]=='C' && balanced.bytes[offset+3]=='R')
            assert(balanced.advances[i]==0);
    }
    // A card can spend its fourth row on stronger sentence boundaries.
    // The ordinary layout keeps its three-row minimum at the same width.
    constexpr auto sentences=U"AA. BB. CCC DDDD. E FFF GGG. HHHHH";
    assert(readable(sentences,100,balanced)==flow::Error::none);
    assert((decode(sentences,balanced)==std::vector<std::u32string>{
        U"AA. BB. CCC",U"DDDD. E FFF",U"GGG. HHHHH"}));
    assert(readable(sentences,100,balanced,flow::Wrap::readable,4)==flow::Error::none);
    assert((decode(sentences,balanced)==std::vector<std::u32string>{
        U"AA. BB.",U"CCC DDDD.",U"E FFF GGG.",U"HHHHH"}));

    // Mix automatic breaks with consecutive and terminal authored CRs.
    // Keep trailing blanks in the stream but suppress their advance.
    constexpr auto mixed=U"AA  BB\n\nCC DD\n";
    assert(readable(mixed,20,balanced,flow::Wrap::readable,6)==flow::Error::none);
    assert((decode(mixed,balanced)==std::vector<std::u32string>{U"AA",U"BB",U"",U"CC",U"DD",U""}));
    assert((balanced.offsets==std::vector<std::uint32_t>{0,2,4,6,10,12,18,20,22,26,28}));
    assert((balanced.advances==std::vector<std::uint32_t>{10,10,0,0,10,10,10,10,0,10,10}));
    const auto full_card=balanced;
    assert(readable(mixed,20,balanced,flow::Wrap::readable,5)==flow::Error::lines);
    assert(readable(mixed,19,balanced,flow::Wrap::readable,5)==flow::Error::width);
    Bytes packed(4095,'A');
    packed[4093]=' ';
    packed.push_back(0);
    const std::vector<flow::Token> packed_tokens{
        {0,4093,10,10,1,1,true},{4093,1,5,0,1,1,true,true,false,true},{4094,1,10,10,1,1,true}};
    assert(flow::plan(packed,packed_tokens,10,balanced,flow::Wrap::readable)==flow::Error::bytes);
    assert(balanced.bytes==full_card.bytes && balanced.offsets==full_card.offsets &&
           balanced.advances==full_card.advances && balanced.lines==full_card.lines);
    constexpr std::u32string_view quantity=U"А 250 000 Б";
    assert(readable(quantity,65,balanced)==flow::Error::none);
    const auto numeric=decode(quantity,balanced);
    assert(numeric.size()==3 && numeric[1]==U"250 000");
    const auto preserved=balanced;
    assert(readable(quantity,60,balanced)==flow::Error::width && balanced.bytes==preserved.bytes);
    assert(readable(U"альфа-бета",60,balanced)==flow::Error::none);
    assert((decode(U"альфа-бета",balanced)==std::vector<std::u32string>{U"альфа-",U"бета"}));
    assert(readable(U"альфабета",60,balanced)==flow::Error::width);
    assert(readable(U"тест\n\nстрока",120,balanced)==flow::Error::none && balanced.lines==3);
    assert((decode(U"тест\n\nстрока",balanced)==std::vector<std::u32string>{U"тест",U"",U"строка"}));
    constexpr auto linked=U"слово и удар";
    assert(readable(linked,65,balanced)==flow::Error::none);
    assert((decode(linked,balanced)==std::vector<std::u32string>{U"слово",U"и удар"}));
    // Author-supplied semantic grouping is stronger than visual balance.
    const Bytes phrase{'A','a',' ',' ','B','b',' ',' ','C','c',0};
    std::vector<flow::Token> grouped;
    for(unsigned i=0;i+1<phrase.size();i+=2) {
        const bool blank=phrase[i]==' ';
        auto token=flow::glyph(i,0x8440,blank?U' ':U'А',blank?5u:20u,blank?0u:20u);
        token.join_space=i==2;
        grouped.push_back(token);
    }
    assert(flow::plan(phrase,grouped,45,balanced,flow::Wrap::readable)==flow::Error::none);
    assert((balanced.bytes==Bytes{'A','a',' ',' ','B','b',' ',' ','C','R','C','c',0}));
    const auto full_group=balanced;
    assert(flow::plan(phrase,grouped,40,balanced,flow::Wrap::readable)==flow::Error::width);
    assert(balanced.bytes==full_group.bytes);
    // A narrow static card may prefer to break one optional phrase group
    // rather than lose the full description. Numeric/link glue remains hard.
    assert(flow::plan(phrase,grouped,40,balanced,flow::Wrap::readable_flexible,3)==flow::Error::none);
    assert(balanced.semantic_breaks==1 && balanced.lines==3);
    assert(flow::plan(phrase,grouped,40,balanced,flow::Wrap::readable_flexible,2)==flow::Error::lines);
    assert(flow::plan(phrase,grouped,45,balanced,flow::Wrap::readable_flexible,3)==flow::Error::none);
    assert(balanced.semantic_breaks==0 && balanced.lines==2);
    const Bytes authored_tail{'A','a','C','R','C','R',0};
    const std::vector<flow::Token> authored_tokens{{0,2,10,10,1,1,true},{2,2,0,0,0,0,false,false,true},{4,2,0,0,0,0,false,false,true}};
    assert(flow::plan(authored_tail,authored_tokens,100,balanced,flow::Wrap::readable,3)==flow::Error::none);
    assert(balanced.lines==3 && balanced.bytes==authored_tail);
    assert(flow::plan(authored_tail,authored_tokens,100,balanced,flow::Wrap::readable,2)==flow::Error::lines);
    assert(!flow::description_excerpt(phrase,grouped,40,1,ellipsis,mark,balanced,flow::Wrap::readable));
    assert(flow::description_excerpt(phrase,grouped,53,1,ellipsis,mark,balanced,flow::Wrap::readable));
    assert((balanced.bytes==Bytes{'A','a',' ',' ','B','b',0x81,0x63,0}));
    std::cout<<"PASS native text flow: exact words/controls, indexed metrics, atomic bounds, shared role, readable paragraphs and marked excerpt\n";
}
