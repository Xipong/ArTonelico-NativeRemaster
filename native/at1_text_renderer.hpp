#pragma once
// Native glyph ownership and rasterization. Callers supply decoded characters
// or placed glyphs; neither guest memory nor source continuation lives here.
#include "at1_native_ui.hpp"
#include <functional>
#include <map>
#include <new>

namespace at1::text_renderer {
using OutlineRaster=bool (*)(char32_t,native_ui::HighGlyph &,int &advance);

class GlyphCache {
    static constexpr std::size_t capacity=2440;
    std::map<char32_t,native_ui::LabelGlyph> glyphs_;
    // Positive and negative lookups share a bounded insertion-order ring.
    // A retained draw owns its tile independently of this optional cache.
    std::array<char32_t,capacity> order_{};
    std::size_t next_{};
    std::uint64_t generation_{};
    OutlineRaster raster_{};
    int baseline_=-1;
public:
    // One pinned face per owner. Rebinding, including failure, retires both
    // positive and negative entries before another character is requested.
    void reset() noexcept {glyphs_.clear();next_=0;raster_=nullptr;baseline_=-1;if(!++generation_)++generation_;}
    bool bind(OutlineRaster raster,int baseline) noexcept {
        reset();
        if(!raster || baseline<0 || baseline>native_ui::label_font_units)return false;
        raster_=raster;baseline_=baseline;return true;
    }
    bool ready() const noexcept {return raster_!=nullptr;}
    std::uint64_t generation() const noexcept {return generation_;}
    bool glyph(char32_t scalar,native_ui::LabelGlyph &out) {
        if(!ready())return false;
        auto it=glyphs_.find(scalar);
        if(it==glyphs_.end()) {
            auto tile=std::make_shared<native_ui::HighGlyph>();
            int advance{};
            native_ui::LabelGlyph prepared;
            if(raster_(scalar,*tile,advance))
                prepared={tile,native_ui::high_ink_bounds(*tile),advance,baseline_};
            // Missing outlines are cached too. Publish the new result before
            // retiring an optional entry: allocation failure cannot install a
            // false negative or invalidate any earlier retained tile.
            it=glyphs_.emplace(scalar,std::move(prepared)).first;
            if(glyphs_.size()>capacity)glyphs_.erase(order_[next_]);
            order_[next_]=scalar;
            next_=(next_+1)%capacity;
        }
        out=it->second;return bool(out.tile);
    }
};

// A two-line column retains one label and one set of measured outlines.
// The caller owns the word boundaries; the renderer owns the shared pen.
struct LabelColumn {
    int cell, line_cell;
    std::function<std::size_t(std::span<const native_ui::LabelLayout::Placed>,int,int)> second_line;
};

// The caller owns the slot and style; planning computes visible ink before
// allocating a pixel buffer. The painter below has no role/anchor decisions.
inline bool layout_label(std::u32string_view text, native_ui::LabelRole role, int x16, int y16,
                         ui_coordinates::source::Rect clip, native_ui::LabelRaster raster,
                         native_ui::LabelLayout &out, int fixed_cell16=0,
                         bool *speaker_width_exceeded=nullptr, bool fit_speaker=false,
                         const LabelColumn *column=nullptr) {
    namespace source=ui_coordinates::source;
    using Role=native_ui::LabelRole;
    constexpr int unit=native_ui::label_font_units;
    const auto style=label_style(role);
    if(!raster || !style.cell || text.empty() || text.size()>label_glyph_limit(role) ||
       fixed_cell16<0 || fixed_cell16>unit*16 || fixed_cell16%16 ||
       clip.left<0 || clip.top<0 || clip.right>source::width || clip.bottom>source::height ||
       clip.left>=clip.right || clip.top>=clip.bottom || x16<0 || x16>=source::width*16 ||
       y16<0 || y16>=source::height*16)return false;

    // Acquire each outline once, even when a short header or a three-digit
    // quantity requires a smaller square cell. Blanks still advance the pen.
    native_ui::LabelLayout next;
    for(std::size_t i=0;i<text.size();++i) {
        auto &g=next.glyphs[i].glyph;
        const auto scalar=column && text[i]==U'\u00a0'?U' ':text[i];
        if(!raster(scalar,g) || !g.tile || g.advance<1 || g.advance>unit ||
           g.baseline<0 || g.baseline>unit)return false;
        const auto &b=g.ink;
        if(b.x0<b.x1 && b.y0<b.y1 && (b.x0<0 || b.x1>unit || b.y0<0 || b.y1>unit))return false;
    }
    const bool speaker=role==Role::speaker_name && !fixed_cell16;
    const bool inventory=role==Role::inventory_translation && !fixed_cell16;
    const bool choice=role==Role::centered_choice && !fixed_cell16;
    const int margin=speaker ? 1 : 0;
    const int requested=x16*(unit/16);
    if(column && (!inventory || !column->second_line || column->cell>unit ||
                  column->line_cell<1 || column->line_cell>=column->cell))return false;
    const int cell=column ? column->cell : fixed_cell16 ? fixed_cell16/16 : style.cell;
    const int minimum=inventory || choice || (speaker && fit_speaker) ? 1 : cell;
    for(int em=cell;em>=minimum;--em) {
        if(column && em<cell && em>column->line_cell)continue;
        const auto split=column && em<=column->line_cell ?
            column->second_line(std::span(next.glyphs).first(text.size()),em,clip.right*unit-requested) : text.size();
        if(split<text.size() && em*2>clip.bottom-clip.top)continue;
        int pen=0,left=unit*source::width,top=unit*source::height,right=0,bottom=0;
        for(std::size_t i=0;i<text.size();++i) {
            auto &p=next.glyphs[i];
            if(i==split)pen=0;
            p.x=pen;
            pen+=fixed_cell16 ? em*unit : std::max(unit,p.glyph.advance*em);
            const auto &b=p.glyph.ink;
            if(b.x0>=b.x1 || b.y0>=b.y1)continue;
            p.y=y16*(unit/16)+(role==Role::speaker_name ? (cell-em)*unit/2
                : style.baseline*unit-p.glyph.baseline*em);
            if(split<text.size())p.y=(clip.top+(i<split?0:em))*unit;
            left=std::min(left,p.x+b.x0*em);
            right=std::max(right,p.x+b.x1*em);
            top=std::min(top,p.y+b.y0*em);
            bottom=std::max(bottom,p.y+b.y1*em);
        }
        if(!right){out={};return true;}
        // Centre each pass on its own retail text anchor by visible ink.
        // Apply this before canvas rounding, even when a long title shrinks.
        int dx=style.centered ? (2*requested-left-right)/2 : requested;
        int dy=choice ? (y16*(unit/8)-top-bottom)/2 : 0;
        const int x0=(clip.left+margin)*unit-left,x1=(clip.right-margin)*unit-right;
        const int y0=(clip.top+margin)*unit-top,y1=(clip.bottom-margin)*unit-bottom;
        if(x0>x1 || y0>y1) {
            if(speaker && !fit_speaker && x0>x1 && speaker_width_exceeded)*speaker_width_exceeded=true;
            continue;
        }
        if(speaker)dx=std::clamp(dx,x0,x1);
        if(speaker || inventory)dy=std::clamp(0,y0,y1);
        if(dx<x0 || dx>x1 || dy<y0 || dy>y1)continue;

        next.bounds={(left+dx)/unit,(top+dy)/unit,int(source::ceil_div(right+dx,unit)),
                     int(source::ceil_div(bottom+dy,unit))};
        next.cell=em;
        for(std::size_t i=0;i<text.size();++i) {
            auto &p=next.glyphs[i];
            const auto &b=p.glyph.ink;
            if(b.x0>=b.x1 || b.y0>=b.y1)continue;
            p.x+=dx-next.bounds.left*unit;
            p.y+=dy-next.bounds.top*unit;
            if(i!=next.count)next.glyphs[next.count]=std::move(p);
            ++next.count;
        }
        out=std::move(next);
        return true;
    }
    return false;
}

// Freeze any external outline provider at publication. The internal GlyphCache
// already publishes an immutable allocation with a stable resource identity.
inline std::shared_ptr<const native_ui::HighGlyph> owned_outline(const native_ui::LabelGlyph &g,bool immutable) {
    return immutable?g.tile:std::make_shared<const native_ui::HighGlyph>(*g.tile);
}
inline bool make_label_ink(std::u32string_view text,native_ui::LabelRole role,int x16,int y16,
    ui_coordinates::source::Rect clip,std::uint32_t rgb,native_ui::LabelRaster raster,
    native_ui::Canvas &out,int fixed_cell16,bool immutable,bool *speaker_width_exceeded=nullptr,bool fit_speaker=false,
    const LabelColumn *column=nullptr) {
    namespace ui=native_ui;
    namespace source=ui_coordinates::source;
    ui::LabelLayout layout;
    if(rgb>0xffffff || !layout_label(text,role,x16,y16,clip,raster,layout,fixed_cell16,speaker_width_exceeded,fit_speaker,column))return false;
    if(!layout.count){out={};return true;}
    auto b=layout.bounds;
    const bool speaker=role==ui::LabelRole::speaker_name;
    if(speaker) {
        if(b.left-1<clip.left || b.top-1<clip.top || b.right+1>clip.right || b.bottom+1>clip.bottom)return false;
        --b.left;--b.top;++b.right;++b.bottom;
    }
    auto geometry=std::make_shared<ui::InkGeometry>();
    geometry->mode=speaker?ui::OutlineMode::speaker:ui::OutlineMode::label;
    geometry->glyphs.reserve(layout.count);
    for(unsigned i=0;i<layout.count;++i) {
        const auto &p=layout.glyphs[i];const auto &ink=p.glyph.ink;
        const int x=(p.x+(layout.bounds.left-b.left)*96)*16;
        const int y=(p.y+(layout.bounds.top-b.top)*96)*16;
        const int cell=layout.cell*16;
        geometry->glyphs.push_back({owned_outline(p.glyph,immutable),x,y,cell,cell,
            unsigned(ink.x0),unsigned(ink.y0),unsigned(ink.x1),unsigned(ink.y1),0x80000000u});
        // Only admission needs the highest visible sample (e.g. a one-texel
        // mark can miss every sample center). This is performed once per
        // immutable label, stops at full coverage, and never paints a canvas.
        if(geometry->max_label_alpha4==15)continue;
        const auto first=[&](int origin,int edge){return int(source::ceil_div(origin+edge*cell-192,384));};
        for(int row=first(y,ink.y0);row<first(y,ink.y1) && geometry->max_label_alpha4<15;++row) {
            const int sy=(row*384+192-y)/cell;
            for(int col=first(x,ink.x0);col<first(x,ink.x1) && geometry->max_label_alpha4<15;++col) {
                const int sx=(col*384+192-x)/cell;
                const unsigned alpha=((*p.glyph.tile)[sy*48+sx/2]>>(4*(sx&1)))&15u;
                geometry->max_label_alpha4=std::max(geometry->max_label_alpha4,alpha);
            }
        }
    }
    ui::Canvas next{b.left,b.top,unsigned(b.right-b.left),unsigned(b.bottom-b.top),{},4};
    next.ink=std::move(geometry);next.ink_rgb=rgb;
    if(!ui::valid(next))return false;
    out=std::move(next);return true;
}

// All glyphs/metrics and bounds are checked before publication. Never silently
// clip a missing glyph or overflowing label into a successful native page.
inline bool line(std::u32string_view text, int x, int y, native_ui::Raster raster, std::vector<native_ui::Quad> &out) {
    constexpr int width=native_ui::max_canvas_width, height=native_ui::max_canvas_height;
    if (!raster || text.size()>60 || x<0 || x>width || y<0 || y>height-14) return false;

    // Keep the pen in 1/24 logical pixels. Rounding every 24px-font advance
    // separately at 14px accumulates a half-pixel error per glyph and makes
    // otherwise fitting PC labels drift into adjacent controls or refuse.
    // Keep each absolute origin exact through alignment and atlas transport;
    // only the renderer quantizes to its sample lattice. Retain the existing
    // minimum one-pixel advance contract.
    const auto start=out.size();
    if(text.size()>out.max_size()-start)return false;
    out.resize(start+text.size());
    try {
        int pen = 0;
        for(std::size_t i=0;i<text.size();++i) {
            auto &quad=out[start+i];
            const int origin=x*24+pen;
            if(!raster(text[i],quad.glyph) || quad.glyph.advance<=0 || quad.glyph.advance>24 ||
               origin>(width-14)*24) {
                out.resize(start);
                return false;
            }
            quad.y=y;
            position24(quad,origin);
            pen+=std::max(24,quad.glyph.advance*14);
        }
    } catch(...) {
        out.resize(start);
        throw;
    }
    return true;
}
struct PlacedGlyph {
    native_ui::LabelGlyph glyph;
    int x16{},y16{}; // Logical coordinates in 1/16 pixel, relative to the UI.
    std::uint32_t rgba{}; // Straight RGB, source UI opacity in [0,128].
    unsigned scale{100}; // Local SC percentage, before fixed16 truncation.
};

// Keep fixed16 rounding, scaled glyph dimensions and clipping identical
// for scene ink and the CPU title painter. Only scene ink needs instances.
inline bool layout_placed(std::span<const PlacedGlyph> glyphs,int base_x,int base_y,
    ui_coordinates::source::Rect clip,native_ui::Canvas &next,
    native_ui::InkGeometry *geometry=nullptr,bool immutable=false) {
    namespace coordinates=ui_coordinates::source;
    constexpr int unit=native_ui::label_font_units;
    if(base_x<=0 || base_x>512 || base_y<=0 || base_y>512 || glyphs.size()>540 ||
       clip.left<0 || clip.top<0 || clip.left>=clip.right || clip.top>=clip.bottom ||
       clip.right>coordinates::width || clip.bottom>coordinates::height)return false;
    int left=clip.right*unit,top=clip.bottom*unit,right=clip.left*unit,bottom=clip.top*unit;
    if(geometry)geometry->glyphs.reserve(glyphs.size());
    for(const auto &placed:glyphs) {
        if(!(placed.rgba>>24))continue;
        if((placed.rgba>>24)>128 || !placed.glyph.tile ||
           placed.x16 < -65535 || placed.x16 > 65535 || placed.y16 < -65535 || placed.y16 > 65535)return false;
        if(!placed.scale || placed.scale>250)return false;
        const int cell_x=base_x*int(placed.scale)/100,cell_y=base_y*int(placed.scale)/100;
        if(!cell_x || !cell_y)return false;
        const auto &b=placed.glyph.ink;
        if(b.x0>=b.x1 || b.y0>=b.y1)continue;
        if(b.x0<0 || b.x1>unit || b.y0<0 || b.y1>unit)return false;
        const int x=placed.x16*6,y=placed.y16*6;
        left=std::max(clip.left*unit,std::min(left,x+b.x0*cell_x/16));
        top=std::max(clip.top*unit,std::min(top,y+b.y0*cell_y/16));
        right=std::min(clip.right*unit,std::max(right,x+int(coordinates::ceil_div(b.x1*cell_x,16))));
        bottom=std::min(clip.bottom*unit,std::max(bottom,y+int(coordinates::ceil_div(b.y1*cell_y,16))));
        if(geometry)geometry->glyphs.push_back({owned_outline(placed.glyph,immutable),x*16,y*16,cell_x,cell_y,
            unsigned(b.x0),unsigned(b.y0),unsigned(b.x1),unsigned(b.y1),placed.rgba});
    }
    if(left<right && top<bottom) {
        next={left/unit,top/unit,unsigned(coordinates::ceil_div(right,unit)-left/unit),
            unsigned(coordinates::ceil_div(bottom,unit)-top/unit),{},native_ui::label_raster_density};
    } else next={};
    return true;
}

inline bool make_dialogue_ink(std::span<const PlacedGlyph> glyphs,int base_x,int base_y,
    ui_coordinates::source::Rect clip,native_ui::Canvas &out,bool immutable) {
    namespace ui=native_ui;
    auto geometry=std::make_shared<ui::InkGeometry>();
    geometry->mode=ui::OutlineMode::area;
    ui::Canvas next;
    if(!layout_placed(glyphs,base_x,base_y,clip,next,geometry.get(),immutable))return false;
    if(!next.width){out={};return true;}
    for(auto &g:geometry->glyphs){g.x-=next.x*1536;g.y-=next.y*1536;}
    next.ink=std::move(geometry);
    if(!ui::valid(next))return false;
    out=std::move(next);return true;
}

// Integrate outline texels in the authored fixed16 cell. At a 22px cell,
// 96 outline texels become 88 samples; centre sampling would lose thin
// strokes when the pen phase changes. Clip geometry before allocating.
// Success with an empty canvas means intentional transparent/offscreen ink.
// Failure leaves out untouched, so the caller can retain its original draw.
inline bool paint_placed(std::span<const PlacedGlyph> glyphs,int base_x,int base_y,
                         ui_coordinates::source::Rect clip,native_ui::Canvas &out) try {
    namespace coordinates=ui_coordinates::source;
    constexpr int density=native_ui::label_raster_density,unit=native_ui::label_font_units;
    constexpr int sample=unit/density,step=sample*16,area=step*step;
    native_ui::Canvas next;
    if(!layout_placed(glyphs,base_x,base_y,clip,next))return false;
    if(!next.width){out={};return true;}
    const int stride=int(next.width)*density,rows=int(next.height)*density;
    next.rgba.resize(std::size_t(stride)*rows);
    if(!native_ui::valid(next))return false;
    struct TexelSpan {int lo,hi,begin,end;};
    const auto footprint=[](int origin,int index,int cell,int limit) {
        const auto lo=origin+index*cell,hi=lo+cell;
        return TexelSpan{lo,hi,std::clamp(int(coordinates::floor_div(lo,step)),0,limit),
                                 std::clamp(int(coordinates::ceil_div(hi,step)),0,limit)};
    };
    const auto weight=[](const TexelSpan &texel,int sample_index) {
        return std::min(texel.hi,(sample_index+1)*step)-std::max(texel.lo,sample_index*step);
    };
    std::vector<unsigned> coverage;
    for(const auto &placed:glyphs) {
        if(!(placed.rgba>>24))continue;
        const int cell_x=base_x*int(placed.scale)/100,cell_y=base_y*int(placed.scale)/100;
        const auto &b=placed.glyph.ink;
        if(b.x0>=b.x1 || b.y0>=b.y1)continue;
        const int x=(placed.x16*6-next.x*unit)*16,y=(placed.y16*6-next.y*unit)*16;
        std::array<TexelSpan,unit> xs{};
        for(int i=b.x0;i<b.x1;++i)xs[i]=footprint(x,i,cell_x,stride);
        const auto first_x=xs[b.x0].begin,last_x=xs[b.x1-1].end;
        const auto first_y=footprint(y,b.y0,cell_y,rows).begin,last_y=footprint(y,b.y1-1,cell_y,rows).end;
        const auto sw=last_x-first_x,sh=last_y-first_y;
        if(!sw || !sh)continue;
        coverage.assign(std::size_t(sw)*sh,0);
        for(int sy=b.y0;sy<b.y1;++sy) {
            const auto ys=footprint(y,sy,cell_y,rows);
            for(int sx=b.x0;sx<b.x1;++sx) {
                const auto a=((*placed.glyph.tile)[sy*48+sx/2]>>(4*(sx&1)))&15u;
                if(!a)continue;
                for(int r=ys.begin;r<ys.end;++r) {
                    const auto ay=a*weight(ys,r);
                    for(int c=xs[sx].begin;c<xs[sx].end;++c)
                        coverage[(r-first_y)*sw+c-first_x]+=ay*weight(xs[sx],c);
                }
            }
        }
        for(int r=first_y;r<last_y;++r)for(int c=first_x;c<last_x;++c) {
            const auto value=coverage[(r-first_y)*sw+c-first_x];
            auto &pixel=next.rgba[r*stride+c];
            const auto opacity=(value*(placed.rgba>>24)+15*area/2)/(15*area);
            if(opacity && opacity>=pixel>>24)pixel=(placed.rgba&0xffffffu)|(opacity<<24);
        }
    }
    out=std::move(next);return true;
} catch(const std::bad_alloc &) {return false;}

} // namespace at1::text_renderer
