#include "../../native/at1_text_flow.hpp"
#include <iostream>
#include <string>

namespace flow=at1::text_flow;
struct Glyph {unsigned pair,scalar,advance,ink;};
struct Row {unsigned id;std::vector<Glyph> glyphs;};
bool fit(const Row &row,unsigned cell,flow::Layout &result) {
    std::vector<std::uint8_t> bytes;
    std::vector<flow::Token> tokens;
    for(const auto &g:row.glyphs) {
        const unsigned at=unsigned(bytes.size());
        if(g.pair==0x4352) {
            bytes.insert(bytes.end(),{'C','R'});
            tokens.push_back({at,2,0,0,0,0,false,false,true});
            continue;
        }
        const bool join=g.pair==flow::ui_join_space;
        const auto pair=std::uint16_t(join?flow::ui_plain_space:g.pair);
        bytes.insert(bytes.end(),{std::uint8_t(pair>>8),std::uint8_t(pair)});
        auto t=flow::glyph(at,pair,char32_t(g.scalar),g.advance*cell/24,(g.ink*cell+23)/24);
        t.join_space=join;
        tokens.push_back(t);
    }
    bytes.push_back(0);
    flow::mark_russian_links(tokens,[&](unsigned at){return char32_t(row.glyphs[at/2].scalar);});
    constexpr unsigned width=9*18*16,rows=4;
    const auto try_wrap=[&](flow::Wrap wrap){return flow::plan(bytes,tokens,width,result,wrap,rows)==flow::Error::none;};
    if(!try_wrap(flow::Wrap::readable) && !try_wrap(flow::Wrap::readable_flexible))return false;
    return result.lines<=rows;
}
int main() {
    unsigned n;
    if(!(std::cin>>n) || n!=35)return 2;
    std::vector<Row> rows(n);
    for(auto &row:rows) {
        unsigned count;
        if(!(std::cin>>row.id>>count) || !count || count>255)return 2;
        row.glyphs.resize(count);
        for(auto &g:row.glyphs)if(!(std::cin>>g.pair>>g.scalar>>g.advance>>g.ink))return 2;
    }
    const auto score=[&](unsigned cell) {
        unsigned complete=0,strict=0;
        for(const auto &row:rows) {
            flow::Layout layout;
            if(fit(row,cell,layout)){++complete;strict+=layout.semantic_breaks==0;}
        }
        return std::pair{complete,strict};
    };
    const auto chosen=flow::choose_common_role_width(18*16,[&](unsigned cell){return score(cell).first;});
    const auto coverage=score(chosen);
    unsigned complete=0,unbroken=0;
    std::cout<<"common cell16="<<chosen<<" complete="<<coverage.first<<" unbroken="<<coverage.second<<'\n';
    for(const auto &row:rows) {
        flow::Layout layout;unsigned used=0;
        if(!flow::try_role_cells(18*16,chosen,[&](unsigned cell) {
            const bool accepted=fit(row,cell,layout);if(accepted)used=cell;return accepted;
        })) {
            std::cerr<<"description needs overflow: "<<std::hex<<row.id<<std::dec<<'\n';
            continue;
        }
        ++complete;unbroken+=layout.semantic_breaks==0;
        std::cout<<std::hex<<row.id<<std::dec<<" cell16="<<used<<" rows="<<layout.lines<<" relaxed="<<layout.semantic_breaks<<'\n';
    }
    std::cout<<"complete="<<complete<<" unbroken="<<unbroken<<'\n';
    // Preserve full content for all 35 source-bound rows; almost all use
    // the larger common font. Exceptional compact fits never truncate.
    return complete==rows.size() && coverage.first>=rows.size()-rows.size()/20?0:1;
}
