#pragma once
#include "ps2/text_flow.hpp"
#include "ps2/text_flow_ru.hpp"
#include <iterator>

namespace at1::text_flow {
using ps2::text_flow::Box;
using ps2::text_flow::Error;
using ps2::text_flow::Fit;
using ps2::text_flow::Layout;
using ps2::text_flow::ProseBreak;
using ps2::text_flow::Token;
using ps2::text_flow::Wrap;
using ps2::text_flow::fit_box;
using ps2::text_flow::readable_wrap;
using ps2::text_flow::scale_role_cell;
using ps2::text_flow::ru::mark_dialogue_prose;
using ps2::text_flow::ru::mark_russian_links;

// Native command encoding, line/column counters, reveal slots and byte buffer.
inline constexpr std::uint8_t cr[]={'C','R'};
inline constexpr ps2::text_flow::Format format{cr,20,254,255,4096};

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
    auto t=ps2::text_flow::glyph(offset,2,scalar,advance,ink);
    if(pair==0x8140)t.space=t.break_after=true;
    t.glue_left|=stock_closing(pair);
    t.glue_right|=std::find(std::begin(openings),std::end(openings),pair)!=std::end(openings);
    t.decimal|=pair>=0x824f && pair<=0x8258;
    t.sentence_end|=pair==0x8142 || pair==0x8148 || pair==0x8149;
    return t;
}
// Conservative occupied row envelope of a stock full-cell run. An inline
// font adds columns without forcing a wrap until the next ordinary pair.
template<class MeasureRun>
inline unsigned stock_rows(std::span<const std::uint8_t> bytes,unsigned columns,MeasureRun measure) {
    if(!columns || columns>format.max_columns || bytes.empty() || bytes.size()>format.max_bytes ||
       bytes.back()) return 0;
    unsigned rows=1,col=0,glyphs=0;
    for(std::size_t at=0;at+1<bytes.size();) {
        const auto lead=bytes[at],trail=bytes[at+1];
        if(lead=='#') {
            const auto [size,advance]=measure(at);
            if(!size || size>=bytes.size()-at || col>format.max_columns || advance>format.max_columns-col)return 0;
            at+=size;col+=advance;continue;
        }
        at+=2;
        if(lead=='C' && trail=='R'){++rows;col=0;}
        else {
            if(!((lead>=0x81 && lead<=0x9f)||(lead>=0xe0 && lead<=0xfc)) ||
               trail<0x40 || trail>0xfc || trail==0x7f || ++glyphs>format.max_operations)return 0;
            if(col>=columns && !stock_closing(std::uint16_t(lead*256u+trail))){++rows;col=0;}
            ++col;
        }
        if(rows>format.max_lines)return 0;
    }
    return glyphs?rows:0;
}
inline unsigned stock_plain_rows(std::span<const std::uint8_t> bytes,unsigned columns) {
    return stock_rows(bytes,columns,[](std::size_t){return std::pair{0u,0u};});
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

inline Error plan(std::span<const std::uint8_t> source,std::span<const Token> tokens,
                  std::uint32_t width,Layout &out,Wrap wrap=Wrap::greedy,unsigned rows=format.max_lines) {
    return ps2::text_flow::plan(format,source,tokens,width,out,wrap,rows);
}

inline bool description_excerpt(std::span<const std::uint8_t> source,
                                std::span<const Token> tokens,std::uint32_t width,
                                unsigned rows,std::span<const std::uint8_t> mark_bytes,
                                Token mark,Layout &out,Wrap wrap=Wrap::greedy) {
    // Excerpts are restricted to ordinary two-byte glyphs and the native ellipsis.
    if(mark.size!=2 || std::any_of(tokens.begin(),tokens.end(),[](const Token &t){return t.size!=2;}))
        return false;
    return ps2::text_flow::description_excerpt(format,source,tokens,width,rows,mark_bytes,mark,out,wrap);
}

// The static UI shares the largest style covering 95% of feasible labels.
inline constexpr ps2::text_flow::RoleScale<6> styles{{100,95,90,85,80,75},95};

template<class Score>
std::uint32_t choose_common_role_width(std::uint32_t authored,Score score) {
    return styles.common_width(authored,std::move(score));
}

template<class Attempt>
bool try_role_cells(std::uint32_t authored,std::uint32_t common,Attempt attempt) {
    return styles.try_cells(authored,common,std::move(attempt));
}

template<class Measure>
bool fit_static_panel(const Box &box,Measure measure,std::uint32_t min_cell,Fit &out) {
    return styles.fit_static_panel(box,std::move(measure),min_cell,out);
}
} // namespace at1::text_flow
