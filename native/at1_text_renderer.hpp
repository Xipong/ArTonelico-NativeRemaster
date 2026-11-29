#pragma once
#include <unordered_map>
// Native glyph ownership and rasterization. Callers supply decoded characters
// or placed glyphs; neither guest memory nor source continuation lives here.
#include "at1_native_ui.hpp"
#include <map>
#include <new>

namespace at1::text_renderer {
using OutlineRaster=bool (*)(char32_t,native_ui::HighGlyph &,int &advance);

class GlyphCache {
    std::map<char32_t,native_ui::LabelGlyph> glyphs_;
    OutlineRaster raster_{};
    int baseline_=-1;
public:
    // One pinned face per owner. Rebinding, including failure, retires both
    // positive and negative entries before another character is requested.
    void reset() noexcept {glyphs_.clear();raster_=nullptr;baseline_=-1;}
    bool bind(OutlineRaster raster,int baseline) noexcept {
        reset();
        if(!raster || baseline<0 || baseline>native_ui::label_font_units)return false;
        raster_=raster;baseline_=baseline;return true;
    }
    bool ready() const noexcept {return raster_!=nullptr;}
    bool glyph(char32_t scalar,native_ui::LabelGlyph &out) {
        if(!ready())return false;
        auto it=glyphs_.find(scalar);
        if(it==glyphs_.end()) {
            // Complete retail FontList plus owned ASCII/Russian domain.
            if(glyphs_.size()>=2440)return false;
            auto tile=std::make_shared<native_ui::HighGlyph>();
            int advance{};
            native_ui::LabelGlyph prepared;
            if(raster_(scalar,*tile,advance))
                prepared={tile,native_ui::high_ink_bounds(*tile),advance,baseline_};
            // Missing outlines are cached too. Allocation failure cannot
            // leave a false negative entry or invalidate earlier tiles.
            it=glyphs_.emplace(scalar,std::move(prepared)).first;
        }
        out=it->second;return bool(out.tile);
    }
};

// The caller owns the slot and style; planning computes visible ink before
// allocating a pixel buffer. The painter below has no role/anchor decisions.
inline bool layout_label(std::u32string_view text, native_ui::LabelRole role, int x16, int y16,
                         ui_coordinates::source::Rect clip, native_ui::LabelRaster raster,
                         native_ui::LabelLayout &out, int fixed_cell16=0, bool transparent=false) {
    namespace source = ui_coordinates::source;
    constexpr int unit=native_ui::label_font_units;
    auto style=label_style(role);
    // A fixed source cell sets both the em and pen step; outline metrics still
    // position/shape the ink within it. Other roles remain proportional.
    if (fixed_cell16<0 || fixed_cell16>unit*16 || fixed_cell16%16) return false;
    if (fixed_cell16) style.cell=fixed_cell16/16;
    if (!raster || !style.cell || text.empty() || text.size()>label_glyph_limit(role) ||
        clip.left<0 || clip.top<0 || clip.right>source::width || clip.bottom>source::height ||
        clip.left>=clip.right || clip.top>=clip.bottom || x16<0 || x16>=source::width*16 ||
        y16<0 || y16>=source::height*16) return false;
    if (transparent) { out={};return true; }
    native_ui::LabelLayout next;
    unsigned count=0;
    int pen=0,min_x=unit*source::width,min_y=unit*source::height,max_x=0,max_y=0;
    for (const auto ch : text) {
        native_ui::LabelGlyph glyph;
        if (!raster(ch,glyph) || !glyph.tile || glyph.advance<1 || glyph.advance>unit ||
            glyph.baseline<0 || glyph.baseline>unit) return false;
        const auto &b=glyph.ink;
        if (b.x0<b.x1 && b.y0<b.y1) {
            if (b.x0<0 || b.x1>unit || b.y0<0 || b.y1>unit) return false;
            const int y=y16*(unit/16)+(role==native_ui::LabelRole::speaker_name ? 0 : style.baseline*unit-glyph.baseline*style.cell);
            min_x=std::min(min_x,pen+b.x0*style.cell); max_x=std::max(max_x,pen+b.x1*style.cell);
            min_y=std::min(min_y,y+b.y0*style.cell); max_y=std::max(max_y,y+b.y1*style.cell);
            next.glyphs[count++]={glyph,pen,y};
        }
        pen+=fixed_cell16 ? style.cell*unit : std::max(unit,glyph.advance*style.cell);
    }
    if (!count) { out={};return true; }
    const int requested=x16*(unit/16);
    const int anchor=style.centered
        ? int(ui_coordinates::dock_offset(min_x,max_x,requested,requested,ui_coordinates::Edge::center))
        : requested;
    min_x+=anchor;max_x+=anchor;
    if (min_x<clip.left*unit || max_x>clip.right*unit || min_y<clip.top*unit || max_y>clip.bottom*unit)
        return false; // No per-label scaling or partially drawn text.
    const int x=min_x/unit,y=min_y/unit;
    const auto width=unsigned(source::ceil_div(max_x,unit)-x), height=unsigned(source::ceil_div(max_y,unit)-y);
    if (!width || !height || width>native_ui::max_canvas_width || height>native_ui::max_canvas_height) return false;
    for (unsigned i=0;i<count;++i) {
        next.glyphs[i].x+=anchor-x*unit;
        next.glyphs[i].y-=y*unit;
    }
    next.bounds={x,y,x+int(width),y+int(height)};
    next.count=count; next.cell=style.cell;
    out=std::move(next);
    return true;
}

// Freeze any external outline provider at publication. The internal GlyphCache
// already publishes an immutable allocation with a stable resource identity.
inline std::shared_ptr<const native_ui::HighGlyph> owned_outline(const native_ui::LabelGlyph &g,bool immutable) {
    return immutable?g.tile:std::make_shared<const native_ui::HighGlyph>(*g.tile);
}
inline bool make_label_ink(std::u32string_view text,native_ui::LabelRole role,int x16,int y16,
    ui_coordinates::source::Rect clip,std::uint32_t rgb,native_ui::LabelRaster raster,
    native_ui::Canvas &out,int fixed_cell16,bool immutable) {
    namespace ui=native_ui;
    namespace source=ui_coordinates::source;
    ui::LabelLayout layout;
    if(rgb>0xffffff || !layout_label(text,role,x16,y16,clip,raster,layout,fixed_cell16))return false;
    if(!layout.count){out={};return true;}
    auto b=layout.bounds;
    const bool speaker=role==ui::LabelRole::speaker_name;
    if(speaker) {
        if(b.left-1<clip.left || b.top-1<clip.top || b.right+1>clip.right || b.bottom+1>clip.bottom)return false;
        --b.left;--b.top;++b.right;++b.bottom;
    }
    auto geometry=std::make_shared<ui::InkGeometry>();
    geometry->mode=speaker?ui::InkMode::speaker:ui::InkMode::label;
    geometry->glyphs.reserve(layout.count);
    for(unsigned i=0;i<layout.count;++i) {
        const auto &p=layout.glyphs[i];const auto &ink=p.glyph.ink;
        const int x=(p.x+(layout.bounds.left-b.left)*96)*16;
        const int y=(p.y+(layout.bounds.top-b.top)*96)*16;
        const int cell=layout.cell*16;
        geometry->glyphs.push_back({owned_outline(p.glyph,immutable),x,y,cell,cell,
            unsigned(ink.x0),unsigned(ink.y0),unsigned(ink.x1),unsigned(ink.y1),rgb|0x80000000u});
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
    next.ink=std::move(geometry);
    if(!ui::valid(next))return false;
    out=std::move(next);return true;
}

inline bool paint_label(std::u32string_view text, native_ui::LabelRole role, int x16, int y16, ui_coordinates::source::Rect clip,
                        std::uint32_t rgb, unsigned opacity, native_ui::LabelRaster raster, native_ui::Canvas &out, int fixed_cell16=0) {
    namespace source=ui_coordinates::source;
    constexpr int scale=native_ui::label_raster_density, sample=native_ui::label_font_units/scale;
    native_ui::LabelLayout layout;
    if (rgb>0xffffff || opacity>128 ||
        !layout_label(text,role,x16,y16,clip,raster,layout,fixed_cell16,!opacity)) return false;
    if (!layout.count) { out={};return true; }
    const auto b=layout.bounds;
    native_ui::Canvas next{b.left,b.top,unsigned(b.right-b.left),unsigned(b.bottom-b.top),{},scale};
    const auto stride=next.width*scale;
    next.rgba.resize(std::size_t(stride)*next.height*scale);
    for (unsigned i=0;i<layout.count;++i) {
        const auto &p=layout.glyphs[i];
        const auto &b=p.glyph.ink;
        const int gx=p.x,gy=p.y;
        const auto first=[&](int start,int edge) {return int(source::ceil_div(start+edge*layout.cell-sample/2,sample));};
        for (int row=first(gy,b.y0);row<first(gy,b.y1);++row) {
            const int sy=(row*sample+sample/2-gy)/layout.cell;
            for (int col=first(gx,b.x0);col<first(gx,b.x1);++col) {
                const int sx=(col*sample+sample/2-gx)/layout.cell;
                const auto a=((*p.glyph.tile)[sy*48+sx/2]>>(4*(sx&1)))&15u;
                auto &pixel=next.rgba[row*stride+col];
                pixel=std::max(pixel,a?rgb|(((a*opacity+7)/15)<<24):0u);
            }
        }
    }
    out=std::move(next);
    return true;
}

// One source-bound name plate: keep the authentic 1px white ring and the
// TIM-derived fill, then fade the complete ink once. The undilated fill is
// the ordinary high-outline label canvas. Do not grow the authored header.
inline bool outline_name(native_ui::Canvas &out, ui_coordinates::source::Rect clip, unsigned opacity) {
    constexpr int radius=1, scale=4;
    if(!valid(out) || out.raster_scale!=scale || out.glyph_mode || opacity>128 ||
       out.x-radius<clip.left || out.y-radius<clip.top ||
       out.x+int(out.width)+radius>clip.right || out.y+int(out.height)+radius>clip.bottom) return false;
    native_ui::Canvas next{out.x-radius,out.y-radius,out.width+2*radius,out.height+2*radius,{},scale};
    const int stride=int(next.width)*scale, old_stride=int(out.width)*scale;
    const int old_rows=int(out.height)*scale;
    next.rgba.resize(std::size_t(stride)*next.height*scale);
    if(!valid(next)) return false;
    for(int y=0;y<old_rows;++y) for(int x=0;x<old_stride;++x) {
        const auto fill=out.rgba[y*old_stride+x];
        if(!(fill>>24)) continue;
        for(int dy=0;dy<=2;++dy) for(int dx=0;dx<=2;++dx) {
            auto &sample=next.rgba[(y+dy*scale)*stride+x+dx*scale];
            sample=std::max(sample,(fill&0xff000000u)|0x00ffffffu);
        }
    }
    for(int y=0;y<int(next.height)*scale;++y) for(int x=0;x<stride;++x) {
        auto &sample=next.rgba[y*stride+x];
        const unsigned bound=sample>>24;
        if(!bound) continue;
        const int sx=x-scale,sy=y-scale;
        const auto fill=sx>=0 && sx<old_stride && sy>=0 && sy<old_rows ? out.rgba[sy*old_stride+sx] : 0;
        const unsigned a=fill>>24;
        // The outline owns the outer coverage; colour occupies the fraction
        // of that coverage measured by the undilated glyph stencil.
        unsigned rgb=0;
        for(unsigned shift=0;shift<24;shift+=8)
            rgb|=(((fill>>shift&255)*a+255*(bound-a)+bound/2)/bound)<<shift;
        const auto alpha=(bound*opacity+64)/128;
        sample=alpha ? rgb|(alpha<<24) : 0;
    }
    out=std::move(next);
    return true;
}

// All glyphs/metrics and bounds are checked before publication. Never silently
// clip a missing glyph or overflowing label into a successful native page.
inline bool line(std::u32string_view text, int x, int y, native_ui::Raster raster, std::vector<native_ui::Quad> &out) {
    if (!raster || text.size() > 60 || x < 0 || x > 432 || y < 0 || y > 268 - 14) return false;
    std::vector<native_ui::Quad> next;
    // Keep the pen in 1/24 logical pixels. Rounding every 24px-font advance
    // separately at 14px accumulates a half-pixel error per glyph and makes
    // otherwise fitting PC labels drift into adjacent controls or refuse.
    // Keep each absolute origin exact through alignment and atlas transport;
    // only the renderer quantizes to its sample lattice. Retain the existing
    // minimum one-pixel advance contract.
    int pen = 0;
    for (auto scalar : text) {
        native_ui::Glyph glyph;
        const int origin = x*24 + pen;
        if (!raster(scalar, glyph) || glyph.advance <= 0 || glyph.advance > 24 || origin > (432 - 14)*24) return false;
        native_ui::Quad quad{0,y,14,glyph};position24(quad,origin);
        next.push_back(std::move(quad));
        pen += std::max(24, glyph.advance * 14);
    }
    out.insert(out.end(), next.begin(), next.end());
    return true;
}
inline bool paint(std::span<const native_ui::Quad> quads, unsigned opacity, native_ui::Canvas &out) {
    if (!valid(out) || out.glyph_mode || opacity > 128 || quads.size() > 540) return false;
    for (const auto &q : quads)
        if (!valid_quad(q,out.width,out.height)) return false;
    std::fill(out.rgba.begin(), out.rgba.end(), 0);
    // CPU oracle samples the selected immutable 24px or 96px source.
    // Source metrics remain logical; raster density never changes anchors.
    const int scale = int(out.raster_scale);
    for (const auto &q : quads) {
        const int side = q.glyph.high ? 96 : 24;
        const auto *tile = q.glyph.high ? q.glyph.high->data() : q.glyph.alpha4.data();
        const auto first=ui_coordinates::source::ceil_div(origin24(q)*scale,24);
        const auto last=ui_coordinates::source::ceil_div(right24(q)*scale,24);
        for (int y=0;y<q.size*scale;++y) for (auto x=first;x<last;++x) {
            const auto sx=(x*24-origin24(q)*scale)*side/(q.size*24*scale);
            const auto sy=y*side/(q.size*scale);
            const auto a=((tile[sy*(side/2)+sx/2]>>((sx&1)*4))&15)*opacity/15;
            auto &pixel=out.rgba[(q.y*scale+y)*(out.width*scale)+x];
            // Match the atlas renderer's max-coverage rule for overlapping ink.
            if (a>(pixel>>24)) pixel=0x00ffffffu|(a<<24);
        }
    }
    return true;
}
struct PlacedGlyph {
    native_ui::LabelGlyph glyph;
    int x16{},y16{}; // Logical coordinates in 1/16 pixel, relative to the UI.
    std::uint32_t rgba{}; // Straight RGB, source UI opacity in [0,128].
};

// Generate instance geometry with the same authored clip and ink bounds as
// the independent CPU oracle. The GPU integrates each source texel against
// the 4x sample cell and resolves author-order max coverage.
inline bool make_dialogue_ink(std::span<const PlacedGlyph> glyphs,int cell_x,int cell_y,
    ui_coordinates::source::Rect clip,native_ui::Canvas &out,bool immutable) {
    namespace ui=native_ui;
    namespace coordinates=ui_coordinates::source;
    constexpr int unit=96;
    if(cell_x<=0 || cell_x>512 || cell_y<=0 || cell_y>512 || glyphs.size()>540 ||
       clip.left<0 || clip.top<0 || clip.left>=clip.right || clip.top>=clip.bottom ||
       clip.right>coordinates::width || clip.bottom>coordinates::height)return false;
    int left=clip.right*unit,top=clip.bottom*unit,right=clip.left*unit,bottom=clip.top*unit;
    auto geometry=std::make_shared<ui::InkGeometry>();
    geometry->mode=ui::InkMode::area;geometry->glyphs.reserve(glyphs.size());
    for(const auto &placed:glyphs) {
        if(!(placed.rgba>>24))continue;
        if((placed.rgba>>24)>128 || !placed.glyph.tile ||
           placed.x16 < -65535 || placed.x16 > 65535 || placed.y16 < -65535 || placed.y16 > 65535)return false;
        const auto &b=placed.glyph.ink;
        if(b.x0>=b.x1 || b.y0>=b.y1)continue;
        if(b.x0<0 || b.x1>unit || b.y0<0 || b.y1>unit)return false;
        const int x=placed.x16*6,y=placed.y16*6;
        left=std::max(clip.left*unit,std::min(left,x+b.x0*cell_x/16));
        top=std::max(clip.top*unit,std::min(top,y+b.y0*cell_y/16));
        right=std::min(clip.right*unit,std::max(right,x+int(coordinates::ceil_div(b.x1*cell_x,16))));
        bottom=std::min(clip.bottom*unit,std::max(bottom,y+int(coordinates::ceil_div(b.y1*cell_y,16))));
        geometry->glyphs.push_back({owned_outline(placed.glyph,immutable),x*16,y*16,cell_x,cell_y,
            unsigned(b.x0),unsigned(b.y0),unsigned(b.x1),unsigned(b.y1),placed.rgba});
    }
    if(geometry->glyphs.empty() || left>=right || top>=bottom){out={};return true;}
    ui::Canvas next{left/unit,top/unit,unsigned(coordinates::ceil_div(right,unit)-left/unit),
        unsigned(coordinates::ceil_div(bottom,unit)-top/unit),{},4};
    for(auto &g:geometry->glyphs){g.x-=next.x*1536;g.y-=next.y*1536;}
    next.ink=std::move(geometry);
    if(!ui::valid(next))return false;
    out=std::move(next);return true;
}

// A coverage tile is independent of the current typewriter prefix, color,
// opacity and canvas crop. Keep the exact integer area integral per font tile,
// authored cell size and quarter-pixel phase. Only immutable faces share this
// store across calls; all providers use the same coverage/composition code.
class PlacedCoverage {
    struct Key {
        const native_ui::HighGlyph *tile{};
        int cx{},cy{},px{},py{},x0{},y0{},x1{},y1{};
        bool operator==(const Key &) const=default;
    };
    struct Hash {
        std::size_t operator()(const Key &k) const noexcept {
            auto h=std::hash<const void *>{}(k.tile);
            for(int v:{k.cx,k.cy,k.px,k.py,k.x0,k.y0,k.x1,k.y1})
                h^=std::size_t(v)+0x9e3779b9u+(h<<6)+(h>>2);
            return h;
        }
    };
public:
    struct Tile {
        std::shared_ptr<const native_ui::HighGlyph> source;
        int left{},top{},width{},height{};
        std::vector<unsigned> coverage;
    };
private:
    std::unordered_map<Key,Tile,Hash> tiles_;
    std::size_t bytes_{};
public:
    static constexpr int unit=native_ui::label_font_units;
    static constexpr int density=native_ui::label_raster_density;
    static constexpr int step=unit/density*16,area=step*step;
    void clear() {tiles_.clear();bytes_=0;}
    const Tile &get(const native_ui::LabelGlyph &glyph,int cx,int cy,int px,int py) {
        namespace coordinates=ui_coordinates::source;
        const auto &b=glyph.ink;
        const Key key{glyph.tile.get(),cx,cy,px,py,b.x0,b.y0,b.x1,b.y1};
        if(auto it=tiles_.find(key);it!=tiles_.end())return it->second;
        struct TexelSpan {int lo,hi,begin,end;};
        const auto footprint=[](int origin,int index,int cell) {
            const auto lo=origin+index*cell,hi=lo+cell;
            return TexelSpan{lo,hi,int(coordinates::floor_div(lo,step)),
                int(coordinates::ceil_div(hi,step))};
        };
        const auto weight=[](const TexelSpan &texel,int index) {
            return std::min(texel.hi,(index+1)*step)-std::max(texel.lo,index*step);
        };
        std::array<TexelSpan,unit> xs{};
        for(int i=b.x0;i<b.x1;++i)xs[i]=footprint(px,i,cx);
        Tile next;next.source=glyph.tile;
        next.left=xs[b.x0].begin;
        next.top=footprint(py,b.y0,cy).begin;
        next.width=xs[b.x1-1].end-next.left;
        next.height=footprint(py,b.y1-1,cy).end-next.top;
        next.coverage.resize(std::size_t(next.width)*next.height);
        for(int sy=b.y0;sy<b.y1;++sy) {
            const auto ys=footprint(py,sy,cy);
            for(int sx=b.x0;sx<b.x1;++sx) {
                const auto a=((*glyph.tile)[sy*48+sx/2]>>(4*(sx&1)))&15u;
                if(!a)continue;
                for(int r=ys.begin;r<ys.end;++r) {
                    const auto ay=a*weight(ys,r);
                    for(int c=xs[sx].begin;c<xs[sx].end;++c)
                        next.coverage[(r-next.top)*next.width+c-next.left]+=ay*weight(xs[sx],c);
                }
            }
        }
        constexpr std::size_t budget=32u*1024u*1024u;
        const auto bytes=next.coverage.size()*sizeof(unsigned);
        if(bytes_+bytes>budget)clear();
        bytes_+=bytes;
        return tiles_.emplace(key,std::move(next)).first->second;
    }
};

// Integrate outline texels in the authored fixed16 cell. At a 22px cell,
// 96 outline texels become 88 samples; centre sampling would lose thin
// strokes when the pen phase changes. Clip geometry before allocating.
// Success with an empty canvas means intentional transparent/offscreen ink.
// Failure leaves out untouched, so the caller can retain its original draw.
inline bool paint_placed(std::span<const PlacedGlyph> glyphs,int cell_x,int cell_y,
                         ui_coordinates::source::Rect clip,native_ui::Canvas &out,PlacedCoverage *retained=nullptr) try {
    namespace coordinates=ui_coordinates::source;
    constexpr int density=native_ui::label_raster_density,unit=native_ui::label_font_units;
    constexpr int sample=unit/density,step=sample*16,area=step*step;
    if(cell_x<=0 || cell_x>512 || cell_y<=0 || cell_y>512 || glyphs.size()>540 ||
       clip.left<0 || clip.top<0 || clip.left>=clip.right || clip.top>=clip.bottom ||
       clip.right>coordinates::width || clip.bottom>coordinates::height)return false;
    const int w=cell_x*6,h=cell_y*6;
    int left=clip.right*unit,top=clip.bottom*unit,right=clip.left*unit,bottom=clip.top*unit;
    bool visible=false;
    for(const auto &placed:glyphs) {
        if(!(placed.rgba>>24))continue;
        if((placed.rgba>>24)>128 || !placed.glyph.tile ||
           placed.x16 < -65535 || placed.x16 > 65535 || placed.y16 < -65535 || placed.y16 > 65535)return false;
        const auto &b=placed.glyph.ink;
        if(b.x0>=b.x1 || b.y0>=b.y1)continue;
        if(b.x0<0 || b.x1>unit || b.y0<0 || b.y1>unit)return false;
        const int x=placed.x16*6,y=placed.y16*6;
        left=std::max(clip.left*unit,std::min(left,x+b.x0*w/unit));
        top=std::max(clip.top*unit,std::min(top,y+b.y0*h/unit));
        right=std::min(clip.right*unit,std::max(right,x+int(coordinates::ceil_div(b.x1*w,unit))));
        bottom=std::min(clip.bottom*unit,std::max(bottom,y+int(coordinates::ceil_div(b.y1*h,unit))));
        visible=true;
    }
    if(!visible || left>=right || top>=bottom){out={};return true;}
    native_ui::Canvas next{left/unit,top/unit,unsigned(coordinates::ceil_div(right,unit)-left/unit),
        unsigned(coordinates::ceil_div(bottom,unit)-top/unit),{},density};
    const int stride=int(next.width)*density,rows=int(next.height)*density;
    next.rgba.resize(std::size_t(stride)*rows);
    if(!native_ui::valid(next))return false;
    PlacedCoverage local;
    auto &cache=retained?*retained:local;
    for(const auto &placed:glyphs) {
        if(!(placed.rgba>>24))continue;
        const auto &b=placed.glyph.ink;
        if(b.x0>=b.x1 || b.y0>=b.y1)continue;
        const int x=(placed.x16*6-next.x*unit)*16,y=(placed.y16*6-next.y*unit)*16;
        const int bx=int(coordinates::floor_div(x,step)),by=int(coordinates::floor_div(y,step));
        const auto &tile=cache.get(placed.glyph,cell_x,cell_y,x-bx*step,y-by*step);
        const int left=bx+tile.left,top=by+tile.top;
        for(int r=std::max(0,top);r<std::min(rows,top+tile.height);++r)
            for(int c=std::max(0,left);c<std::min(stride,left+tile.width);++c) {
                const auto opacity=(tile.coverage[(r-top)*tile.width+c-left]*(placed.rgba>>24)+15*area/2)/(15*area);
                auto &pixel=next.rgba[r*stride+c];
                if(opacity && opacity>=pixel>>24)pixel=(placed.rgba&0xffffffu)|(opacity<<24);
            }
    }
    out=std::move(next);return true;
} catch(const std::bad_alloc &) {return false;}
} // namespace at1::text_renderer
