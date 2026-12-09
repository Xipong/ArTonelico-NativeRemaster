#pragma once
#include "at1_input_prompts.hpp"
#include "at1_caption_image.hpp"
#include "at1_text_renderer.hpp"
#include <bit>
#include <cstdlib>
#include <stdexcept>

namespace ps2::at1_title_captions {
namespace ui=::at1::native_ui;
using ::at1::text_renderer::PlacedGlyph;

inline bool enabled() noexcept {
    const auto *selected=std::getenv("PS2_AT1_NATIVE_LABELS");
    return selected && *selected;
}

// 415cb0 and the eight consecutive 20-byte sprite records at 415cc4.
// In each menu pair MOJI2 is subdued and MOJI1 is highlighted. Press Start
// also uses the luminous MOJI1 lettering.
inline constexpr unsigned first_sprite=0x415cb0, sprite_stride=20;
struct Caption {
    std::u32string_view text;
    unsigned width,height;
    bool luminous;
};
inline constexpr std::array captions{
    Caption{U"Нажмите «Старт»",256,25,true},
    Caption{U"Новая игра",114,26,false}, Caption{U"Новая игра",114,26,true},
    Caption{U"Загрузить",114,26,false}, Caption{U"Загрузить",114,26,true},
    Caption{U"Бонусы",114,26,false}, Caption{U"Бонусы",114,26,true},
    Caption{U"Настройки",114,31,false}, Caption{U"Настройки",114,31,true},
};
inline thread_local ui::LabelRaster raster{};

inline at1_caption_image::Image make_image(const Caption &caption,ui::LabelRaster face) {
    constexpr int unit=ui::label_font_units;
    std::array<PlacedGlyph,21> glyphs;
    int pen=0,left=4096,top=unit,right=0,bottom=0;
    if(!face || caption.text.size()>glyphs.size())
        throw std::runtime_error("Native title outline unavailable");
    for(size_t n=0;n<caption.text.size();++n) {
        auto &placed=glyphs[n];
        auto &glyph=placed.glyph;
        if(!face(caption.text[n],glyph) || !glyph.tile || glyph.advance<=0 || glyph.advance>unit)
            throw std::runtime_error("Native title glyph unavailable");
        placed.x16=pen;
        placed.rgba=0x80ffffffu;
        const auto &ink=glyph.ink;
        if(ink.x0<ink.x1 && ink.y0<ink.y1) {
            left=std::min(left,pen+ink.x0);right=std::max(right,pen+ink.x1);
            top=std::min(top,ink.y0);bottom=std::max(bottom,ink.y1);
        }
        pen+=glyph.advance;
    }
    if(left>=right || top>=bottom)
        throw std::runtime_error("Native title glyphs have no ink");
    const int cell_y=std::min(22*16,18*16*unit/(bottom-top));
    const int cell_x=std::min(cell_y,int(caption.width-8)*16*unit/(right-left));
    const int x=(int(caption.width)*16-(left+right)*cell_x/unit)/2;
    const int y=(int(caption.height)*16-(top+bottom)*cell_y/unit)/2;
    for(auto &placed:std::span{glyphs}.first(caption.text.size())) {
        placed.x16=x+placed.x16*cell_x/unit;
        placed.y16=y;
    }
    ui::Canvas ink;
    if(!::at1::text_renderer::paint_placed(std::span{glyphs}.first(caption.text.size()),cell_x,cell_y,
            {0,0,int(caption.width),int(caption.height)},ink) || ink.rgba.empty())
        throw std::runtime_error("Native title outline refused its source box");

    // The title sprites retain their GS paint state. Generate straight CT32
    // ink at 4x (2x for the 256px Press Start to stay within GS UV range).
    constexpr int density=ui::label_raster_density;
    const unsigned scale=caption.width==256 ? 2 : density;
    const unsigned width=caption.width*scale,height=caption.height*scale;
    at1_caption_image::Image out{std::bit_ceil(width+1),std::bit_ceil(height+1),scale,{}};
    out.pixels.resize(std::size_t(out.width)*out.height*4);
    // The effect's radius plus the half sample step fit inside this zero border.
    constexpr int radius=6, border=radius+1;
    const int stride=int(caption.width)*density+2*border;
    std::vector<std::uint8_t> coverage(std::size_t(stride)*(caption.height*density+2*border));
    auto *origin=coverage.data()+border*stride+border;
    const auto ink_stride=ink.width*density;
    for (unsigned row=0; row<ink.height*density; ++row) {
        const auto first=ink.rgba.begin()+std::size_t(row)*ink_stride;
        std::transform(first,first+ink_stride,origin+(ink.y*density+row)*stride+ink.x*density,
            [](std::uint32_t color) { return std::uint8_t(color>>24); });
    }
    const unsigned x0=unsigned(std::max(0,ink.x-2))*scale,y0=unsigned(std::max(0,ink.y-2))*scale;
    const unsigned x1=std::min(width,(unsigned(ink.x)+ink.width+2)*scale);
    const unsigned y1=std::min(height,(unsigned(ink.y)+ink.height+2)*scale);
    for(unsigned row=y0;row<y1;++row)for(unsigned col=x0;col<x1;++col) {
        const int px=int(col)*density/int(scale),py=int(row)*density/int(scale);
        unsigned fill=0,rim=0,glow=0;
        const int step=density/int(scale);
        const auto *sample=origin+py*stride+px;
        for(int dy=0;dy<step;++dy)for(int dx=0;dx<step;++dx)fill+=sample[dy*stride+dx];
        fill=(fill+unsigned(step*step/2))/unsigned(step*step);
        const auto *center=sample+(step/2)*(stride+1);
        for(int dy=-radius;dy<=radius;++dy)for(int dx=-radius;dx<=radius;++dx) {
            const int d=dx*dx+dy*dy;
            if(d>radius*radius)continue;
            const unsigned value=center[dy*stride+dx];
            glow=std::max(glow,value*unsigned(48-d)/48);
            if(d<=6)rim=std::max(rim,value);
        }
        const unsigned halo=glow*(caption.luminous?48u:29u)/128;
        const unsigned edge=rim*(caption.luminous?112u:84u)/128;
        const unsigned under=std::max(edge,halo);
        const unsigned back=(128-fill)*under/128, alpha=fill+back;
        if(!alpha)continue;
        const auto shift=std::clamp(py/density-int(caption.height)/2+7,0,14);
        const std::array<unsigned,3> fore=caption.luminous
            ? std::array<unsigned,3>{255u-unsigned(shift),255u-unsigned(shift),255u}
            : std::array<unsigned,3>{120u-unsigned(shift),117u-unsigned(shift),171u};
        const std::array<unsigned,3> shade=edge>=halo
            ? std::array<unsigned,3>{43,39,68} : std::array<unsigned,3>{125,112,182};
        const auto offset=(std::size_t(row)*out.width+col)*4;
        for(unsigned c=0;c<3;++c)out.pixels[offset+c]=std::uint8_t((fore[c]*fill+shade[c]*back+alpha/2)/alpha);
        out.pixels[offset+3]=std::uint8_t(alpha);
    }
    return out;
}

inline std::u32string keyboard_hint(std::uint64_t packed) {
    namespace input=at1_input_prompts;
    if (!packed) return std::u32string(captions.front().text);
    std::u32string text=U"Нажмите ";
    switch (packed) {
    case input::title_key("ENTER"): text+=U"Enter"; break;
    case input::title_key("SPACE"): text+=U"Пробел"; break;
    case input::title_key("M1"): text+=U"ЛКМ"; break;
    case input::title_key("M2"): text+=U"ПКМ"; break;
    case input::title_key("M3"): text+=U"СКМ"; break;
    default:
        for (int shift=56;shift>=0;shift-=8) {
            const auto ch=char32_t((packed>>shift)&255);
            if (ch) text+=ch;
        }
    }
    return text;
}

inline void paint(Cpu &cpu,unsigned index,screen_source::Draw &draw) {
    constexpr std::uint64_t object=0xca00000000000000ull;
    const at1_tim2_transfer::SourceIdentity source{object+index+1,0,0};
    const auto &caption=captions.at(index);
    const unsigned scale=caption.width==256 ? 2 : ui::label_raster_density;
    const unsigned width=std::bit_ceil(caption.width*scale+1),height=std::bit_ceil(caption.height*scale+1);
    static thread_local std::uint64_t previous_title_key=0;
    namespace input=at1_input_prompts;
    const auto title_key=index==0 && input::title_device.load(std::memory_order_relaxed)==input::Device::keyboard_mouse
        ? input::title_keyboard.load(std::memory_order_relaxed) : 0;
    if(!at1_tim2_transfer::published(source) || (index==0 && title_key!=previous_title_key)) {
        const auto hint=index==0 ? keyboard_hint(title_key) : std::u32string{};
        auto current=caption;
        if (index==0) current.text=hint;
        const auto image=make_image(current,raster);
        if(!at1_tim2_transfer::publish(cpu,draw.context,{source,image.width,image.height,0,image.pixels}))
            throw std::runtime_error("Native title caption publication failed");
        if (index==0) previous_title_key=title_key;
    }
    draw.paint=screen_source::ImagePaint{at1_caption_image::texture_source(width,height,source,draw),
        {8,8,caption.width*scale*16+8,caption.height*scale*16+8}};
}
} // namespace ps2::at1_title_captions
