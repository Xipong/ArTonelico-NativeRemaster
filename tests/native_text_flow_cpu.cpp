#include "../native/at1_text_flow.hpp"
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
    std::cout<<"PASS native text flow: exact words/controls, indexed metrics, atomic bounds\n";
}
