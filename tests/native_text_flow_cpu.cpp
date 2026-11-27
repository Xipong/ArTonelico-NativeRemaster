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
    // An authored static body otherwise fell back to its Japanese source
    // despite having a complete compact Russian fit in the same aperture.
    assert(flow::fit_static_panel({400,160,128,128,32},short_measure,96,fitted));
    assert(fitted.cell_x==96 && fitted.cell_y==96 && fitted.gap==64 && fitted.layout.lines==1);
    assert(!flow::fit_static_panel({400,160,128,128,32},short_measure,110,fitted));
    assert(fitted.cell_x==96 && fitted.cell_y==96 && fitted.gap==64 && fitted.layout.lines==1);

    assert(flow::choose_role_width(320,[](unsigned){return 4;})==320);
    assert(flow::choose_role_width(320,[](unsigned d){return d<=272?3u:d<=304?2u:1u;})==272);
    assert(flow::choose_role_width(320,[](unsigned d){return d<=240?4u:3u;})==240);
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
    // The Skill card had three packed lines followed by a lone short word.
    // Full-reveal panels balance word boundaries without increasing row
    // count, dropping bytes or modifying authored CR.
    Bytes paragraph;std::vector<flow::Token> words;
    auto add=[&](std::string_view phrase) {
        for(const auto ch:phrase) {
            const auto at=unsigned(paragraph.size());
            if(ch=='\n') {
                paragraph.insert(paragraph.end(),{'C','R'});
                words.push_back({at,2,0,0,0,0,false,false,true});
            } else {
                paragraph.push_back(ch);paragraph.push_back(ch);
                const auto blank=ch==' ';
                words.push_back({at,2,blank?3u:10u,blank?0u:10u,1,1,true,blank,false,blank});
            }
        }
    };
    add("aa bb cc dd ee\nff gg");paragraph.push_back(0);
    auto balanced=flow::Wrap::balanced_words;
    flow::Layout greedy,organically;
    assert(flow::plan(paragraph,words,70,greedy)==flow::Error::none);
    assert(flow::plan(paragraph,words,70,organically,balanced)==flow::Error::none);
    assert(organically.lines==greedy.lines && organically.lines==3);
    const Bytes balanced_bytes{'a','a','a','a',' ',' ','b','b','b','b',' ',' ','C','R',
        'c','c','c','c',' ',' ','d','d','d','d',' ',' ','e','e','e','e','C','R','f','f','f','f',' ',' ','g','g','g','g',0};
    assert(organically.bytes==balanced_bytes);
    const auto old=organically;
    assert(flow::plan(paragraph,words,19,organically,balanced)==flow::Error::width);
    assert(organically.bytes==old.bytes);
    // Quantities remain atomic at both automatic wrapping and excerpts.
    assert(flow::plan(amount,amount_tokens,66,organically,balanced)==flow::Error::none);
    const Bytes quantity{0x82,0x51,0x82,0x54,0x82,0x4f,0x81,0x40,0x82,0x4f,0x82,0x4f,0x82,0x4f};
    assert(std::search(organically.bytes.begin(),organically.bytes.end(),quantity.begin(),quantity.end())!=organically.bytes.end());
    assert(flow::plan(amount,amount_tokens,63,organically,balanced)==flow::Error::width);
    std::cout<<"PASS native text flow: exact words/controls, indexed metrics, atomic bounds, shared role, balanced words and marked excerpt\n";
}
