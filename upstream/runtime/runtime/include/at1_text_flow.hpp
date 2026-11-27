#pragma once
// Measured native text flow. No CPU, guest addresses, font service or renderer.
// The source adapter owns decoding and supplies exact, contiguous token spans;
// this planner owns CR insertion and the bounded native line/glyph arrays.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace at1::text_flow {
struct Token {
    std::uint32_t offset{}, size{}, advance{}, ink{}, columns{}, operations{};
    bool metric{}, break_after{}, newline{};
    // Blank ink may lose its advance only at an automatic right-edge wrap;
    // its bytes, glyph operation and metric slot are still retained.
    bool space{}, glue_left{}, glue_right{}, decimal{};
    bool sentence_end{}, hyphen{}, join_space{};
};
// Authored U+00A0 in AT1UI01. The static UI loader strips the private wire
// hint into an ordinary blank plus a token boundary constraint. It never
// enters a font atlas, guest memory, story package or retail command stream.
inline constexpr std::uint16_t ui_join_space=0xf0a2;
inline constexpr std::uint16_t ui_plain_space=0xf040;
// The stock column counter admits closing punctuation at the edge. Keep its
// exact table shared with the source-bound story adapter, and extend only
// the measured policy to the owned proportional alphabet.
inline constexpr std::uint16_t stock_closing_pairs[] = {
    0x8141,0x8142,0x8166,0x8168,0x816a,0x816c,0x816e,0x8170,0x8172,
    0x8174,0x8176,0x8178,0x817a,0x8148,0x8149
};
inline bool stock_closing(std::uint16_t pair) {
    return std::find(std::begin(stock_closing_pairs),std::end(stock_closing_pairs),pair)!=std::end(stock_closing_pairs);
}
inline Token glyph(std::uint32_t offset,std::uint16_t pair,char32_t scalar,
                   std::uint32_t advance,std::uint32_t ink) {
    constexpr std::uint16_t openings[]={0x8165,0x8167,0x8169,0x816b,0x816d,0x816f,0x8171,0x8173,0x8175,0x8177,0x8179};
    const bool space=scalar==U' ' || pair==0x8140;
    const bool close=stock_closing(pair) ||
        (scalar && std::u32string_view(U",.!?:;%)]}>»").find(scalar)!=std::u32string_view::npos);
    const bool open=std::find(std::begin(openings),std::end(openings),pair)!=std::end(openings) ||
        (scalar && std::u32string_view(U"([{<«").find(scalar)!=std::u32string_view::npos);
    const bool decimal=(scalar>=U'0' && scalar<=U'9') || (pair>=0x824f && pair<=0x8258);
    const bool sentence=scalar==U'.' || scalar==U'!' || scalar==U'?' ||
        pair==0x8142 || pair==0x8148 || pair==0x8149;
    const bool hyphen=scalar==U'-' || scalar==U'‐';
    return {offset,2,advance,ink,1,1,true,space,false,space,close,open,decimal,sentence,hyphen};
}
// Conservative occupied row envelope of a plain, stock full-cell run.
// Only ordinary CP932 pairs and authored CR are accepted. The final
// automatic advance past the last occupied row is not a visible row.
inline unsigned stock_plain_rows(std::span<const std::uint8_t> bytes,unsigned columns) {
    if(!columns || columns>=255 || bytes.empty() || bytes.size()>4096 ||
       bytes.back() || (bytes.size()-1)%2) return 0;
    unsigned rows=1,col=0,glyphs=0;
    for(std::size_t at=0;at+1<bytes.size();at+=2) {
        const auto lead=bytes[at],trail=bytes[at+1];
        if(lead=='C' && trail=='R'){++rows;col=0;}
        else {
            if(!((lead>=0x81 && lead<=0x9f)||(lead>=0xe0 && lead<=0xfc)) ||
               trail<0x40 || trail>0xfc || trail==0x7f || ++glyphs>255)return 0;
            if(col>=columns && !stock_closing(std::uint16_t(lead*256u+trail))){++rows;col=0;}
            ++col;
        }
        if(rows>20)return 0;
    }
    return glyphs?rows:0;
}
struct Layout {
    std::vector<std::uint8_t> bytes;
    std::vector<std::uint32_t> offsets, advances;
    unsigned lines = 1, semantic_breaks = 0;
};
// All dimensions are in the caller's common fixed-point units. Fitting
// cannot change the aperture, row pitch, source bytes or reveal operation
// count. Font size and line pitch belong to the widget's typography role,
// not the contents of an individual string.
struct Box { std::uint32_t width{},height{},cell_x{},cell_y{},gap{}; };
struct Fit { Layout layout; std::uint32_t cell_x{},cell_y{},gap{}; bool excerpt{}; };
enum class Error { none, input, width, lines, glyphs, bytes };
enum class Wrap { greedy, readable, readable_flexible };
inline bool readable_wrap(Wrap wrap) noexcept {return wrap!=Wrap::greedy;}

// A short Russian linking word belongs to the next word. The decoder
// maps an already validated visible token's byte offset to its scalar.
template<class Decode>
void mark_russian_links(std::span<Token> tokens,Decode decode) {
    constexpr std::u32string_view links[]={U"а",U"и",U"в",U"к",U"с",U"у",U"о",
        U"на",U"за",U"по",U"до",U"от",U"из",U"об",U"не",U"ни",U"но",
        U"без",U"для",U"при",U"над",U"под",U"или"};
    for(std::size_t first=0;first<tokens.size();) {
        if(tokens[first].space || tokens[first].newline){++first;continue;}
        auto end=first+1;
        while(end<tokens.size() && !tokens[end].space && !tokens[end].newline)++end;
        if(end<tokens.size() && tokens[end].space && end-first<=3) {
            char32_t word[3]{};
            for(auto i=first;i<end;++i) {
                auto ch=decode(tokens[i].offset);
                if(ch>=U'А' && ch<=U'Я')ch+=U'а'-U'А';
                word[i-first]=ch;
            }
            if(std::find(std::begin(links),std::end(links),std::u32string_view(word,end-first))!=std::end(links))
                tokens[end-1].glue_right=true;
        }
        first=end;
    }
}
inline const char *message(Error error) noexcept {
    switch (error) {
    case Error::none: return "";
    case Error::input: return "invalid measured text/token span";
    case Error::width: return "unbreakable token group exceeds native pixel width/254-pair line";
    case Error::lines: return "proportional native 20-line capacity";
    case Error::glyphs: return "proportional native 255-glyph capacity";
    case Error::bytes: return "derived layout exceeds 4096 bytes including inserted CR";
    }
    return "invalid measured text error";
}
// A failed plan leaves out unchanged. Every source byte (including controls and
// the final NUL) is retained, with only whole CR tokens inserted at legal token boundaries.
// Metrics index the resulting immutable byte stream, not the input token list.
inline Error plan(std::span<const std::uint8_t> source, std::span<const Token> tokens,
                  std::uint32_t width, Layout &out, Wrap wrap=Wrap::greedy,unsigned line_limit=20) {
    if (!line_limit || line_limit>20 || !width || width > 65535 || source.empty() || source.size() > 4096 ||
        source.back() || std::find(source.begin(), source.end()-1, 0) != source.end()-1)
        return Error::input;
    std::size_t consumed = 0;
    for (const auto &t : tokens) {
        if (!t.size || t.offset != consumed || t.size > source.size()-1-consumed)
            return Error::input;
        if(t.join_space && (!t.space || t.ink || t.newline || !t.metric))return Error::input;
        if (t.newline && (t.size != 2 || source[t.offset] != 'C' || source[t.offset+1] != 'R' ||
                         t.advance || t.ink || t.columns || t.operations || t.metric || t.break_after ||
                         t.space || t.glue_left || t.glue_right))
            return Error::input;
        consumed += t.size;
    }
    if (consumed != source.size()-1) return Error::input;
    // Word separators and emergency splits must share the same glue rules.
    // Ordinary blanks and zero-width controls do not become punctuation's
    // owner: protect every boundary up to the next nonblank visible token.
    // Authored CR remains an explicit break, even beside glued punctuation.
    std::vector<bool> breakable(tokens.size()+1,true);
    std::size_t previous=tokens.size();
    bool joined=false;
    for(std::size_t i=0;i<tokens.size();++i) {
        const auto &t=tokens[i];
        if(t.newline){previous=tokens.size();joined=false;continue;}
        if(t.space){joined|=t.join_space;continue;}
        if(!(t.metric || t.advance || t.ink || t.columns))continue;
        if(previous!=tokens.size() && ((joined && wrap!=Wrap::readable_flexible) ||
            tokens[previous].glue_right || t.glue_left ||
            (readable_wrap(wrap) && tokens[previous].decimal && t.decimal)))
            std::fill(breakable.begin()+previous+1,breakable.begin()+i+1,false);
        previous=i;joined=false;
    }
    Layout next;
    std::uint64_t x = 0, columns = 0, total = 0;
    auto newline = [&]() {
        if (next.lines >= line_limit) return Error::lines;
        if (next.bytes.size() > 4093) return Error::bytes;
        next.bytes.insert(next.bytes.end(), {'C', 'R'});
        ++next.lines; x = 0; columns = 0;
        return Error::none;
    };
    struct Extent { std::uint64_t pen{}, right{}, columns{}; bool trim{}; };
    auto fits = [&](const Extent &e, std::uint64_t origin, std::uint64_t count) {
        return origin+std::max(e.pen,e.right) <= width && count+e.columns <= 254;
    };
    auto measure = [&](std::size_t first, std::size_t last, std::uint64_t origin) {
        Extent e;
        for (std::size_t i=first;i<last;++i) {
            const auto &t=tokens[i];
            e.right=std::max(e.right,e.pen+t.ink);
            // A blank at the right edge must not force an otherwise fitting
            // word onto another row or become a row of its own. Never drop ink.
            e.trim=i+1==last && t.space && !t.ink && origin+e.pen<=width && origin+e.pen+t.advance>width;
            e.pen+=e.trim?0:t.advance;e.columns+=t.columns;
        }
        return e;
    };
    auto append = [&](std::size_t first, std::size_t last, bool trim,bool trim_tail=false) {
        auto trim_at=last;
        if(trim_tail)while(trim_at>first && tokens[trim_at-1].space && !tokens[trim_at-1].ink)--trim_at;
        for (std::size_t i = first; i < last; ++i) {
            const auto &t = tokens[i];
            if (total+t.operations > 255) return Error::glyphs;
            if (t.size > 4095-next.bytes.size()) return Error::bytes;
            const auto advance=i>=trim_at || (trim && i+1==last) ? 0u : t.advance;
            if (t.metric) {
                next.offsets.push_back(std::uint32_t(next.bytes.size()));
                next.advances.push_back(advance);
            }
            total += t.operations; columns += t.columns; x += advance;
            next.bytes.insert(next.bytes.end(), source.begin()+t.offset, source.begin()+t.offset+t.size);
        }
        return Error::none;
    };
    if(readable_wrap(wrap)) {
        // Static full-reveal prose only. Keep every glyph operation,
        // including inkless spaces and authored CR, in the emitted stream.
        unsigned operations=0;
        for(const auto &t:tokens)if(!t.newline) {
            if(!t.metric || t.operations!=1 || t.columns!=1)return Error::input;
            if(++operations>255)return Error::glyphs;
        }
        const auto n=tokens.size();
        std::vector<bool> allowed(n+1,false);
        allowed[0]=allowed[n]=true;
        for(std::size_t i=1;i<n;++i) {
            const auto &a=tokens[i-1],&b=tokens[i];
            if(a.newline){allowed[i]=true;continue;}
            if(!breakable[i] || b.newline)continue;
            const bool compound=a.hyphen && i>=2 && !tokens[i-2].space &&
                !tokens[i-2].newline && !tokens[i-2].decimal && !b.decimal && !b.space;
            allowed[i]=(a.space && a.break_after && !b.space) || compound;
        }
        // All paragraphs share the real row budget. A boundary can be an
        // authored CR or a measured line break; an authored CR is never
        // silently removed. For a bounded card, choose the best complete
        // phrase layout among ALL feasible row counts (not minimum rows).
        // In flexible mode breaking an author's group is a separate
        // lexicographic cost, never a cheap way to balance the margins.
        struct Node {
            std::uint64_t cost=UINT64_MAX;
            unsigned groups=~0u;
            std::size_t end{},next{};
            bool authored{};
        };
        const auto stride=std::size_t(line_limit)+1;
        std::vector<Node> best((n+1)*stride);
        std::vector<unsigned> min_rows(n+1,~0u);
        const auto node=[&](std::size_t i,unsigned rows)->Node&{return best[i*stride+rows];};
        node(n,1)={0,0,n,n,false}; // empty paragraph after a terminal CR
        min_rows[n]=1;
        const auto unit=std::uint64_t(width)*width;
        const auto improve=[](const Node &a,const Node &b) {
            return a.groups<b.groups || (a.groups==b.groups &&
                (a.cost<b.cost || (a.cost==b.cost && a.end>b.end)));
        };
        for(auto i=n;i-->0;) {
            if(!allowed[i])continue;
            std::uint64_t pen=0,right=0,used=0,columns=0;
            unsigned words=0;
            bool previous_blank=true,sentence=false;
            const auto edge=[&](std::size_t end,std::size_t following,bool authored) {
                const bool final=!authored && following==n;
                if(!words && !authored && !final)return;
                const unsigned broken=(!authored && !final && end>i && tokens[end-1].join_space)?1u:0u;
                const auto slack=std::uint64_t(width)-used;
                auto cost=slack*slack;
                if(!authored && !final && !sentence)cost+=unit/4;
                if(!authored && !final && end>i && tokens[end-1].hyphen)cost+=unit/4;
                if(words==1 && used*2<width && (i || !final))cost+=unit/2;
                // Prefer natural short paragraphs over extra empty-looking
                // rows, without giving row count priority over coherence.
                if(line_limit<20)cost+=unit/16;
                if(final) {
                    min_rows[i]=std::min(min_rows[i],1u);
                    const Node candidate{cost,broken,end,following,false};
                    if(improve(candidate,node(i,1)))node(i,1)=candidate;
                    return;
                }
                if(min_rows[following]!=~0u)min_rows[i]=std::min(min_rows[i],min_rows[following]+1);
                for(unsigned rows=2;rows<=line_limit;++rows) {
                    const auto &tail=node(following,rows-1);
                    if(tail.groups==~0u)continue;
                    const Node candidate{cost+tail.cost,broken+tail.groups,end,following,authored};
                    if(improve(candidate,node(i,rows)))node(i,rows)=candidate;
                }
            };
            for(auto j=i;j<n;++j) {
                const auto &t=tokens[j];
                if(t.newline){edge(j,j+1,true);break;}
                columns+=t.columns;
                if(!t.space || t.ink) {
                    if(previous_blank)++words;
                    right=std::max(right,pen+t.ink);
                    used=std::max(right,pen+t.advance);
                    if(t.sentence_end)sentence=true;
                    else if(!t.glue_left)sentence=false;
                }
                pen+=t.advance;previous_blank=t.space;
                if(used>width || columns>254)break;
                const auto end=j+1;
                if(allowed[end] && (end==n || !tokens[end].newline))edge(end,end,false);
            }
        }
        unsigned rows=0;
        for(unsigned k=1;k<=line_limit;++k) {
            const auto &candidate=node(0,k);
            if(candidate.groups==~0u)continue;
            if(!rows || (line_limit<20 && improve(candidate,node(0,rows))))rows=k;
            if(line_limit==20 && rows)break; // ordinary unbounded callers keep minimum-row contract
        }
        if(!rows)return min_rows[0]==~0u?Error::width:Error::lines;
        next.semantic_breaks=node(0,rows).groups;
        for(std::size_t i=0;i<n;) {
            const auto &step=node(i,rows);
            const auto error=append(i,step.end,false,true);
            if(error!=Error::none)return error;
            i=step.next;
            if(i<n || step.authored) {
                const auto e=newline();
                if(e!=Error::none)return e;
            }
            --rows;
        }
        next.bytes.push_back(0);out=std::move(next);
        return Error::none;
    }
    auto flush = [&](std::size_t first, std::size_t last) {
        auto extent=measure(first,last,x);
        if (fits(extent,x,columns)) return append(first,last,extent.trim);
        if (x || columns) { const auto error=newline();if(error!=Error::none)return error; }
        extent=measure(first,last,0);
        if (fits(extent,0,0)) return append(first,last,extent.trim);
        // A long translated word or unspaced Japanese run can use several
        // lines. Split only between complete visible tokens, keeping opening
        // and closing punctuation and compound controls on their owning side.
        while (first<last) {
            Extent part;std::size_t cut=first;const Token *previous=nullptr;
            bool split=false;
            for (std::size_t i=first;i<last;++i) {
                const auto &t=tokens[i];
                const bool visible=t.metric || t.advance || t.ink || t.columns;
                if (visible && previous && breakable[i] && !previous->glue_right && !t.glue_left) cut=i;
                part.right=std::max(part.right,part.pen+t.ink);
                part.trim=i+1==last && t.space && !t.ink && part.pen<=width && part.pen+t.advance>width;
                part.pen+=part.trim?0:t.advance;part.columns+=t.columns;
                if (!fits(part,0,0)) {
                    if (cut==first) return Error::width;
                    auto error=append(first,cut,false);if(error!=Error::none)return error;
                    error=newline();if(error!=Error::none)return error;
                    first=cut;split=true;break;
                }
                if (visible) previous=&t;
            }
            if (!split) return append(first,last,part.trim);
        }
        return Error::none;
    };
    std::size_t first = 0;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i].newline) {
            auto error = flush(first, i); if (error != Error::none) return error;
            error = newline(); if (error != Error::none) return error;
            first = i+1;
        } else if (tokens[i].break_after && breakable[i+1]) {
            const auto error = flush(first, i+1); if (error != Error::none) return error;
            first = i+1;
        }
    }
    const auto error = flush(first, tokens.size()); if (error != Error::none) return error;
    next.bytes.push_back(0);
    out = std::move(next);
    return Error::none;
}
// Scale the original glyph cell as a whole, retaining its aspect ratio
// and the authored row pitch. The surrounding card owns its width/height;
// a shorter glyph never makes the next row move toward it.
inline Box scale_role_cell(Box box,std::uint32_t cell_x) noexcept {
    if(!box.cell_x || !box.cell_y || !cell_x || cell_x>box.cell_x ||
       box.cell_x>65535 || box.cell_y>65535 ||
       std::uint64_t(box.cell_y)+box.gap>65535)return {};
    const auto cell_y=std::uint32_t((std::uint64_t(box.cell_y)*cell_x+box.cell_x/2)/box.cell_x);
    if(!cell_y)return {};
    box.gap+=box.cell_y-cell_y;
    box.cell_x=cell_x;box.cell_y=cell_y;
    return box;
}

// Choose one scale for the entire static description family.
// Equal coverage keeps the largest profile. An impossible outlier must
// not shrink other entries without improving complete-run coverage.
template<class Score>
std::uint32_t choose_role_width(std::uint32_t authored,Score score) {
    if(!authored || authored>65535)return 0;
    auto best=authored;auto coverage=score(best);
    for(unsigned percent:{95u,90u,85u,80u,75u}) {
        const auto candidate=std::max(1u,(authored*percent+99u)/100u);
        const auto count=score(candidate);
        if(count>coverage){best=candidate;coverage=count;}
    }
    return best;
}

// Common profile should be good typography for almost the whole family,
// not the worst outlier's cell on every selection. Keep at least 95% of
// all feasible complete runs at the largest shared style; only individually
// overflowing runs may try the remaining compact styles before an excerpt.
template<class Score>
std::uint32_t choose_common_role_width(std::uint32_t authored,Score score) {
    if(!authored || authored>65535)return 0;
    const std::array<unsigned,6> percentages{100,95,90,85,80,75};
    std::array<unsigned,6> cells{},coverage{};
    unsigned feasible=0;
    for(std::size_t i=0;i<cells.size();++i) {
        cells[i]=(authored*percentages[i]+99u)/100u;
        coverage[i]=score(cells[i]);feasible=std::max(feasible,coverage[i]);
    }
    const auto common=feasible-feasible/20; // never lose any rows for a small family
    for(std::size_t i=0;i<cells.size();++i)if(coverage[i]>=common)return cells[i];
    return authored;
}

template<class Attempt>
bool try_role_cells(std::uint32_t authored,std::uint32_t common,Attempt attempt) {
    if(!authored || !common || common>authored || authored>65535)return false;
    if(attempt(common))return true;
    auto previous=common;
    for(unsigned percent:{95u,90u,85u,80u,75u}) {
        const auto cell=(authored*percent+99u)/100u;
        if(cell>=previous)continue;
        previous=cell;
        if(attempt(cell))return true;
    }
    return false;
}

// Explicitly opt-in for full-reveal static descriptions only. The source
// remains immutable; use the longest fitting complete word prefix and a
// visible ellipsis. Never hide malformed tokens or alter stateful controls.
inline bool description_excerpt(std::span<const std::uint8_t> source,
                                std::span<const Token> tokens,std::uint32_t width,
                                unsigned rows,std::span<const std::uint8_t> mark_bytes,
                                Token mark,Layout &out,Wrap wrap=Wrap::greedy) {
    if(!rows || rows>20 || mark_bytes.size()!=2 || mark.size!=2 ||
       !mark.metric || mark.operations!=1 || mark.columns!=1 || mark.space ||
       mark.newline || !mark.advance || !mark.ink ||
       std::any_of(tokens.begin(),tokens.end(),[](const Token &t) {
           return !t.newline && (!t.metric || t.size!=2 || t.operations!=1 || t.columns!=1);
       }))return false;
    Layout complete;
    const auto error=plan(source,tokens,width,complete,wrap,rows);
    if(error==Error::none && complete.lines<=rows){out=std::move(complete);return true;}
    if(error==Error::input || error==Error::glyphs || error==Error::bytes)return false;
    for(auto end=tokens.size();end>1;) {
        --end;
        if(!tokens[end].space && !tokens[end].newline)continue;
        auto cut=end;
        while(cut && (tokens[cut-1].space || tokens[cut-1].newline))--cut;
        if(!cut || tokens[cut-1].glue_right)continue;
        if(tokens[cut].space) {
            auto next=cut;
            while(next<tokens.size() && tokens[next].space)++next;
            if(std::any_of(tokens.begin()+cut,tokens.begin()+next,[](const auto &t){return t.join_space;}))continue;
            if(next<tokens.size() && ((tokens[cut-1].decimal && tokens[next].decimal) ||
                (readable_wrap(wrap) && tokens[next].glue_left)))continue;
        }
        const auto bytes=tokens[cut-1].offset+tokens[cut-1].size;
        if(bytes>=source.size() || bytes+mark_bytes.size()+1>4096)continue;
        std::vector<std::uint8_t> prefix(source.begin(),source.begin()+bytes);
        prefix.insert(prefix.end(),mark_bytes.begin(),mark_bytes.end());prefix.push_back(0);
        std::vector<Token> measured(tokens.begin(),tokens.begin()+cut);
        mark.offset=bytes;mark.glue_left=true;mark.break_after=false;
        measured.push_back(mark);
        Layout candidate;
        if(plan(prefix,measured,width,candidate,wrap,rows)==Error::none && candidate.lines<=rows) {
            out=std::move(candidate);return true;
        }
    }
    return false;
}

// The same authored font, baseline and pitch are used for every string in
// the role. Refuse an overflowing run instead of shrinking just that run.
template<class Measure>
bool fit_box(const Box &box,Measure measure,Fit &out) {
    const auto pitch=std::uint64_t(box.cell_y)+box.gap;
    if(!box.width || box.width>65535 || !box.height || box.height>65535 ||
       !box.cell_x || box.cell_x>65535 || !box.cell_y || pitch>65535 || pitch>box.height)
        return false;
    Layout candidate;
    if(measure(box.cell_x,candidate)!=Error::none ||
       std::uint64_t(candidate.lines)*pitch>box.height)return false;
    out={std::move(candidate),box.cell_x,box.cell_y,box.gap};
    return true;
}
// Only full-reveal, bounded static bodies may select the largest compact
// square font after refusing the authored style. The shared scale helper
// preserves both axes and the original row pitch; no truncation or added rows.
template<class Measure>
bool fit_static_panel(const Box &box,Measure measure,std::uint32_t min_cell,Fit &out) {
    if(fit_box(box,measure,out))return true;
    if(!box.cell_x || box.cell_x!=box.cell_y || box.cell_x>65535)return false;
    for(unsigned percent:{95u,90u,85u,80u,75u}) {
        const auto cell=(box.cell_x*percent+99u)/100u;
        if(cell<min_cell)break;
        const auto compact=scale_role_cell(box,cell);
        if(fit_box(compact,measure,out))return true;
    }
    return false;
}
}
