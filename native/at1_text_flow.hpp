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
enum class ProseBreak : std::uint8_t { none, clause, sentence, discouraged };
struct Token {
    std::uint32_t offset{}, size{}, advance{}, ink{}, columns{}, operations{};
    bool metric{}, break_after{}, newline{};
    // Blank ink may lose its advance only at an automatic right-edge wrap;
    // its bytes, glyph operation and metric slot are still retained.
    bool space{}, glue_left{}, glue_right{}, decimal{};
    bool sentence_end{}, hyphen{}, join_space{}, link{};
    ProseBreak prose_break{};
    // Measured authored sprite: it has width/columns, but no ordinary glyph.
    bool inline_object{};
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
// Conservative occupied row envelope of a stock full-cell run. An inline
// font adds columns without forcing a wrap until the next ordinary pair.
template<class MeasureRun>
inline unsigned stock_rows(std::span<const std::uint8_t> bytes,unsigned columns,MeasureRun measure) {
    if(!columns || columns>=255 || bytes.empty() || bytes.size()>4096 ||
       bytes.back()) return 0;
    unsigned rows=1,col=0,glyphs=0;
    for(std::size_t at=0;at+1<bytes.size();) {
        const auto lead=bytes[at],trail=bytes[at+1];
        if(lead=='#') {
            const auto [size,advance]=measure(at);
            if(!size || size>=bytes.size()-at || col>254 || advance>254-col)return 0;
            at+=size;col+=advance;continue;
        }
        at+=2;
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
inline unsigned stock_plain_rows(std::span<const std::uint8_t> bytes,unsigned columns) {
    return stock_rows(bytes,columns,[](std::size_t){return std::pair{0u,0u};});
}
struct Layout {
    std::vector<std::uint8_t> bytes;
    std::vector<std::uint32_t> offsets, advances;
    unsigned lines = 1, semantic_breaks = 0;
    bool split_word{}; // emergency cut inside an otherwise indivisible run
    unsigned prose_weak_breaks{}, prose_short_fragments{};
    std::uint32_t prose_authored_rows{};
};
// All dimensions are in the caller's common fixed-point units. Fitting
// cannot change the aperture, row pitch, source bytes or reveal operation
// count. Font size and line pitch belong to the widget's typography role,
// not the contents of an individual string.
struct Box { std::uint32_t width{},height{},cell_x{},cell_y{},gap{}; };
struct Fit { Layout layout; std::uint32_t cell_x{},cell_y{},gap{}; bool excerpt{}; };
enum class Error { none, input, width, lines, glyphs, bytes };
enum class Wrap { greedy, dialogue, readable, readable_flexible, dialogue_prose };
inline bool readable_wrap(Wrap wrap) noexcept {return wrap==Wrap::readable || wrap==Wrap::readable_flexible;}
inline bool visible(const Token &t) noexcept {return t.metric || t.advance || t.ink || t.columns;}

// Keep common short constructions together when the balloon allows it.
// A closing comma or question mark belongs to the particle; punctuation
// after the first word, by contrast, may itself mark a clause boundary.
inline bool weak_phrase_boundary(std::u32string_view left,std::u32string_view right) {
    constexpr std::u32string_view separators=U",.!?:;…»";
    while(!right.empty() && separators.find(right.back())!=std::u32string_view::npos)
        right.remove_suffix(1);
    constexpr std::u32string_view prepositions[]={U"со",U"во",U"ко",U"обо",U"ото",
        U"изо",U"подо",U"из-за",U"из-под"};
    return right==U"бы" || right==U"же" || right==U"ли" || right==U"б" || right==U"ж" ||
        std::find(std::begin(prepositions),std::end(prepositions),left)!=std::end(prepositions) ||
        (right==U"что" && (left==U"так" || left==U"потому" || left==U"только")) ||
        (left==U"как" || left==U"что" || left==U"чтобы" || left==U"если" || left==U"когда") ||
        (left==U"так" && right==U"как") ||
        (left==U"то" && right==U"есть") || (left==U"всё" && right==U"равно");
}

// A short Russian linking word belongs to the next word. The decoder
// maps an already validated visible token's byte offset to its scalar.
template<class Decode>
void mark_russian_links(std::span<Token> tokens,Decode decode, bool dialogue_prose=false) {
    constexpr std::u32string_view links[]={U"а",U"и",U"в",U"к",U"с",U"у",U"о",
        U"на",U"за",U"по",U"до",U"от",U"из",U"об",U"не",U"ни",U"но",
        U"без",U"для",U"при",U"над",U"под",U"или"};
    // A phrase hint belongs to the separating blank, never to the glyph.
    // The row solver can still break it rather than lose a word or add a row.
    std::array<char32_t,6> previous{};
    unsigned previous_size=0;
    std::size_t tak_start{},tak_end{};
    for(std::size_t first=0;first<tokens.size();) {
        std::array<char32_t,6> word{};
        unsigned count=0;
        auto last=first, start=first;
        while(first<tokens.size() && !tokens[first].space && !tokens[first].newline) {
            const auto &t=tokens[first++];
            // Zero-width colour, wait and scale commands are not letters.
            if(!(t.metric || t.advance || t.ink || t.columns))continue;
            if(++count>(dialogue_prose ? word.size() : 3u))continue;
            auto ch=t.metric ? decode(t.offset) : char32_t{};
            if(ch>=U'А' && ch<=U'Я')ch+=U'а'-U'А';
            if(dialogue_prose && ch==U'Ё')ch=U'ё';
            word[count-1]=ch;
            last=first-1;
        }
        const std::u32string_view value(word.data(),count<=word.size()?count:0);
        if(first<tokens.size() && tokens[first].space && count && count<=3 &&
           std::find(std::begin(links),std::end(links),value)!=std::end(links))
            tokens[last].link=true;
        if(dialogue_prose) {
            if(count) {
                const std::u32string_view left(previous.data(),previous_size);
                if(start && tokens[start-1].space && weak_phrase_boundary(left,value))
                    tokens[start-1].prose_break=ProseBreak::discouraged;
                if(left==U"так" && value==U"и") {
                    tokens[tak_end].link=true; // keep the phrase "так и <verb>" together
                    if(tak_start && tokens[tak_start-1].space) {
                        auto prior=tak_start;
                        while(prior && !tokens[prior-1].newline &&
                              (tokens[prior-1].space || !visible(tokens[prior-1])))--prior;
                        if(prior && tokens[prior-1].metric && decode(tokens[prior-1].offset)==U',')
                            tokens[tak_start-1].prose_break=ProseBreak::clause;
                    }
                }
                previous=word;
                previous_size=unsigned(value.size());
                tak_start=start;tak_end=last;
            }
            if(first<tokens.size() && tokens[first].newline)previous_size=0;
        }
        ++first;
    }
}

// Mark a *preference*, not a forced sentence break. A lowercase continuation,
// abbreviated initials and decimals should not gain a preferred break.
template<class Decode>
void mark_dialogue_prose(std::span<Token> tokens,Decode decode) {
    mark_russian_links(tokens,decode,true);
    unsigned quotes=0;
    bool word_start=true;
    for(std::size_t i=0;i<tokens.size();++i) {
        auto &t=tokens[i];
        if(t.metric) {
            const auto ch=decode(t.offset);
            if(ch==U'«')++quotes;
            if(ch==U'»' && quotes)--quotes;
            if(ch==U'…') {
                // In "Что?! …Мне?!" the pause introduces the next word.
                // Skip neutral controls, but never a blank or authored CR.
                auto next=i+1;
                while(next<tokens.size() && !tokens[next].newline && !visible(tokens[next]))++next;
                const auto letter=next<tokens.size() && tokens[next].metric ? decode(tokens[next].offset) : char32_t{};
                if(word_start && ((letter>=U'А' && letter<=U'я') || letter==U'Ё' || letter==U'ё'))
                    t.glue_right=true;
                else t.glue_left=t.sentence_end=true;
            }
        }
        if(t.newline || visible(t))word_start=t.newline || t.space;
        // A short quoted term is usually one semantic unit. Long quotations
        // may still wrap, and authored CRs remain authoritative.
        if(t.newline)quotes=0;
        if(quotes && t.space)t.prose_break=ProseBreak::discouraged;
    }
    for(std::size_t i=0;i<tokens.size();++i) {
        if(!tokens[i].space || tokens[i].prose_break==ProseBreak::discouraged)continue;
        auto next=i+1;
        while(next<tokens.size() && !tokens[next].newline &&
              (!visible(tokens[next]) || tokens[next].glue_right))++next;
        if(next==tokens.size() || !tokens[next].metric || tokens[next].space)continue;
        const auto first=decode(tokens[next].offset);
        if(first!=U'Ё' && (first<U'А' || first>U'Я'))continue;
        auto end=i;
        while(end && !tokens[end-1].newline) {
            const auto &last=tokens[end-1];
            if(!visible(last) || last.space ||
               (last.metric && std::u32string_view(U"’”»\"')]}").find(decode(last.offset))!=std::u32string_view::npos))--end;
            else break;
        }
        if(!end || !tokens[end-1].metric)continue;
        const auto mark=decode(tokens[end-1].offset);
        if(mark!=U'.' && mark!=U'!' && mark!=U'?' && mark!=U'…')continue;
        if(mark==U'.' && end>=2 && tokens[end-2].decimal)continue;
        if(mark==U'.' && end>=2 && tokens[end-2].metric) {
            const auto preceding=decode(tokens[end-2].offset);
            const bool initial=preceding==U'Ё' || (preceding>=U'А' && preceding<=U'Я');
            if(initial && (end==2 || tokens[end-3].space || tokens[end-3].newline))continue;
        }
        tokens[i].prose_break=ProseBreak::sentence;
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

namespace detail {
// A readable line can end only at a word break, compound split, CR or EOF.
// Inline objects contribute their native column count, not a glyph slot.
inline bool word_break(std::span<const Token> tokens, std::size_t i, bool dialogue) {
    const auto &left=tokens[i-1];
    if(dialogue)while(i<tokens.size() && !tokens[i].newline && !visible(tokens[i]))++i;
    if(i==tokens.size())return false;
    const auto &right=tokens[i];
    if (right.newline || right.space) return false;
    if (left.space && left.break_after) return true;
    if(dialogue)return false; // do not invent prose compound-word breaks
    return left.hyphen && i>=2 && !tokens[i-2].space && !tokens[i-2].newline &&
           !tokens[i-2].decimal && !right.decimal;
}

struct ReadableLine {
    std::uint64_t pen{}, used{}, columns{};
    unsigned words{};
    bool blank=true, sentence=false;

    void extend(std::span<const Token> run) {
        for (const auto &t : run) {
            // Trailing blanks keep their bytes but do not widen the line.
            if (!visible(t))continue;
            columns+=t.columns;
            if (!t.space || t.ink) {
                if (blank) ++words;
                used=std::max(used,pen+std::max(t.ink,t.advance));
                if (t.sentence_end) sentence=true;
                else if (!t.glue_left) sentence=false;
            }
            pen+=t.advance;
            blank=t.space;
        }
    }
};

inline bool short_fragment(const ReadableLine &line,unsigned width,bool inner) {
    return line.words==1 && 2*line.used<width && inner;
}

// A tiny two-word continuation (for example a preposition and pronoun)
// is an orphan too. It must not be used to "fix" a one-word widow merely
// by moving it to a different row. This is only a bounded prose preference.
inline bool dialogue_short_fragment(const ReadableLine &line,unsigned width,bool inner) {
    return short_fragment(line,width,inner) ||
        (inner && line.words>0 && line.words<=2 && 3*line.used<width);
}

inline bool complete_dialogue_line(const ReadableLine &line,unsigned width,bool automatic,
                                   const Token *preceding) {
    return !automatic && preceding && line.sentence &&
           preceding->prose_break==ProseBreak::sentence && 5*line.used>=width;
}

struct ReadableBreaks {
    std::array<unsigned,20> after{};
    unsigned count{}, groups{};
};

// Only legal line starts need a row table. Each entry describes one suffix
// using exactly the requested number of rows. A terminal CR owns an empty row.
inline Error choose_breaks(std::span<const Token> tokens, const std::vector<bool> &breakable,
                           unsigned width, unsigned limit, ReadableBreaks &out,bool dialogue) {
    struct Boundary {
        unsigned token;
        unsigned min_rows=~0u;
    };
    std::vector<Boundary> cuts;
    cuts.reserve(tokens.size()+1);
    cuts.push_back({0});
    unsigned glyphs=0;
    for (unsigned i=0;i<tokens.size();++i) {
        const auto &t=tokens[i];
        if (!t.newline) {
            // The dialogue adapter admits only known neutral controls here.
            // They occupy bytes, but not a glyph, column or reveal operation.
            if(t.inline_object) {
                // A source-authenticated image or font run owns its native width,
                // not an ordinary text operation. Its bytes and extent remain
                // indivisible when selecting a word boundary near the image.
                if(t.metric || t.operations || !t.advance || !t.ink || t.ink!=t.advance || t.space)
                    return Error::input;
            } else if(!(dialogue && !visible(t) && !t.operations)) {
                if (!t.metric || t.operations!=1 || t.columns!=1) return Error::input;
                if (++glyphs>255) return Error::glyphs;
            }
        }
        if (t.newline || i+1==tokens.size() || (breakable[i+1] && word_break(tokens,i+1,dialogue)))
            cuts.push_back({i+1});
    }

    // Breaking a group is always worse than an uneven margin. On a tie
    // prefer the longer first line, including when comparing row counts.
    struct Choice {
        std::uint64_t cost=UINT64_MAX;
        unsigned groups=~0u, next{};
        bool better(const Choice &other) const {
            if (groups!=other.groups) return groups<other.groups;
            if (cost!=other.cost) return cost<other.cost;
            return next>other.next;
        }
    };
    const auto last=unsigned(cuts.size()-1);
    const bool bounded=!dialogue && limit<20;
    const auto unit=std::uint64_t(width)*width;
    std::vector<Choice> best(cuts.size()*(limit+1));
    auto choice=[&](unsigned i, unsigned rows) -> Choice & {
        return best[i*(limit+1)+rows];
    };
    cuts[last].min_rows=tokens.empty() || tokens.back().newline ? 1u : 0u;
    choice(last,cuts[last].min_rows)={0,0,last};

    for (unsigned i=last;i-->0;) {
        ReadableLine line;
        for (unsigned j=i+1;j<=last;++j) {
            const auto after=cuts[j].token;
            const auto &edge=tokens[after-1];
            const auto end=after-unsigned(edge.newline);
            const auto begin=cuts[j-1].token;
            line.extend(tokens.subspan(begin,end-begin));
            if (line.used>width || line.columns>254) break;
            const bool final=!edge.newline && j==last;
            const bool automatic=!edge.newline && !final;
            // Do not change the width of authored trailing spaces to make a
            // different break fit. The normal dialogue plan remains valid.
            if(dialogue && !automatic && line.pen>width)break;
            if (automatic && !line.words) continue;
            const auto tail=cuts[j].min_rows;
            if (tail!=~0u) {
                // Keep reachability past the card limit to distinguish
                // excess lines from a word that never fits at any height.
                cuts[i].min_rows=std::min(cuts[i].min_rows,tail+1);
                const auto slack=width-line.used;
                auto cost=slack*slack;
                // A short final reply can be a whole sentence, not the
                // orphan tail of the preceding one. Keep tiny fragments costly.
                const bool complete=dialogue &&
                    complete_dialogue_line(line,width,automatic,i ? &tokens[cuts[i].token-1] : nullptr);
                if(complete)cost=cost*3/4;
                if (automatic && !dialogue && !line.sentence) cost+=unit/4;
                if (automatic && dialogue) {
                    if(edge.prose_break==ProseBreak::discouraged)cost+=unit/2;
                    // A sentence boundary is useful where it fits, but not
                    // enough to pay for leaving a tiny island of text above it.
                    const bool substance=3*line.used>=width;
                    if(!substance || edge.prose_break!=ProseBreak::sentence)
                        cost+=substance && edge.prose_break==ProseBreak::clause ? unit/16 : unit/3;
                }
                if (automatic && edge.hyphen) cost+=unit/4;
                if (!complete && (dialogue?dialogue_short_fragment(line,width,i || !final):
                                            short_fragment(line,width,i || !final)))
                    cost+=unit/2;
                if (bounded) cost+=unit/16;
                const unsigned broken=automatic && edge.join_space;

                // Ordinary prose minimizes rows first. A bounded card may
                // prefer an extra row for a more coherent phrase layout.
                const auto stop=bounded || dialogue ? limit : std::min(limit,tail+1);
                for (auto k=tail;k<stop;++k) {
                    const auto &rest=choice(j,k);
                    if (rest.groups==~0u) continue;
                    const Choice candidate{cost+rest.cost,broken+rest.groups,j};
                    auto &current=choice(i,k+1);
                    if (candidate.better(current)) current=candidate;
                }
            }
            if (edge.newline) break;
        }
    }

    auto rows=cuts[0].min_rows;
    if (rows==~0u) return Error::width;
    if (rows>limit) return Error::lines;
    if(dialogue) {
        if(choice(0,limit).groups==~0u)return Error::lines;
        rows=limit; // the existing balloon owns its row count
    }
    if (bounded) {
        for (auto k=rows+1;k<=limit;++k)
            if (choice(0,k).better(choice(0,rows))) rows=k;
    }

    out.groups=choice(0,rows).groups;
    for (unsigned i=0;i<last;--rows) {
        i=choice(i,rows).next;
        out.after[out.count++]=cuts[i].token;
    }
    return Error::none;
}
} // namespace detail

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
            (wrap!=Wrap::greedy && (tokens[previous].link || (tokens[previous].decimal && t.decimal)))))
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
    auto append = [&](std::size_t first, std::size_t last, bool trim, bool trim_tail=false) {
        if (first==last) return Error::none;
        auto trim_at=last;
        if (trim_tail) {
            while (trim_at>first && tokens[trim_at-1].space && !tokens[trim_at-1].ink) --trim_at;
        }
        const auto begin=tokens[first].offset;
        const auto inserted=std::uint32_t(next.bytes.size())-begin;
        for (std::size_t i=first;i<last;++i) {
            const auto &t=tokens[i];
            if (total+t.operations>255) return Error::glyphs;
            if (inserted+t.offset+t.size>4095) return Error::bytes;
            const auto advance=i>=trim_at || (trim && i+1==last) ? 0u : t.advance;
            if (t.metric) {
                next.offsets.push_back(t.offset+inserted);
                next.advances.push_back(advance);
            }
            total+=t.operations;
            columns+=t.columns;
            x+=advance;
        }
        // The validated tokens cover a contiguous source range. Copy it once.
        const auto end=tokens[last-1].offset+tokens[last-1].size;
        next.bytes.insert(next.bytes.end(),source.begin()+begin,source.begin()+end);
        return Error::none;
    };
    const bool dialogue=wrap==Wrap::dialogue_prose;
    if (readable_wrap(wrap) || dialogue) {
        detail::ReadableBreaks breaks;
        const auto result=detail::choose_breaks(tokens,breakable,width,line_limit,breaks,dialogue);
        if (result!=Error::none) return result;
        next.semantic_breaks=breaks.groups;
        next.offsets.reserve(tokens.size());
        next.advances.reserve(tokens.size());
        next.bytes.reserve(source.size()+2*breaks.count);
        std::size_t first=0;
        for (unsigned row=0;row<breaks.count;++row) {
            const auto after=breaks.after[row];
            const bool authored=tokens[after-1].newline;
            const bool automatic=!authored && after<tokens.size();
            const auto end=after-unsigned(authored);
            if(dialogue) {
                if(authored)next.prose_authored_rows|=1u<<row;
                detail::ReadableLine line;
                line.extend(tokens.subspan(first,end-first));
                next.prose_weak_breaks+=automatic && tokens[end-1].prose_break==ProseBreak::discouraged;
                next.prose_short_fragments+=detail::dialogue_short_fragment(line,width,first || authored || automatic) &&
                    !detail::complete_dialogue_line(line,width,automatic,first ? &tokens[first-1] : nullptr);
            }
            const auto extent=dialogue && automatic ? measure(first,end,0) : Extent{};
            // The solver measures visible automatic rows without trailing
            // word separators. Publish that same extent to the native body
            // and ink renderer; a fitting but invisible separator cannot
            // widen the centered balloon. Authored CR and final rows keep
            // their explicitly authored spaces and every reveal operation.
            const bool trim_tail=!dialogue || automatic;
            const auto error=append(first,end,extent.trim,trim_tail);
            if (error!=Error::none) return error;
            if (authored || after<tokens.size()) {
                const auto e=newline();
                if (e!=Error::none) return e;
            }
            first=after;
        }
        next.bytes.push_back(0);
        out=std::move(next);
        return Error::none;
    }
    auto flush = [&](std::size_t first, std::size_t last) {
        auto extent=measure(first,last,x);
        if (fits(extent,x,columns)) return append(first,last,extent.trim);
        if (x || columns) { const auto error=newline();if(error!=Error::none)return error; }
        extent=measure(first,last,0);
        if (fits(extent,0,0)) return append(first,last,extent.trim);
        // Retry dialogue without optional word links before splitting a
        // word. Punctuation and command boundaries stay hard on both passes.
        if (wrap==Wrap::dialogue) return Error::width;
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
                    next.split_word=true;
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
        if(!cut || tokens[cut-1].glue_right || tokens[cut-1].link)continue;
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
