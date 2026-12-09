#pragma once
// Native PC chrome is an ordered sprite program. The same logical rectangles
// own paint and hit bounds; no guest widget tree or guest strings are authored.
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace at1::pc_settings {
struct Sprite {
    std::int16_t texture{},u0{},v0{},u1{},v1{},width{},height{},flags{},x{},y{};
    bool operator==(const Sprite &) const = default;
};
static_assert(sizeof(Sprite)==20);
struct Rect { int x{},y{},width{},height{}; };
enum class SpriteMode { ordinary, stretched, mirrored, extent, number };
struct ChromeSprite {
    Sprite source;
    Rect fixed16;
    SpriteMode mode{};
    bool additive{};
    std::uint32_t caption_source{}; // immutable authored System caption identity
};
using Skin=std::array<Sprite,31>; // plate[9], selection[9], bezel[3], arrow, help[9]
inline constexpr unsigned plate_art=0,selection_art=9,bezel_art=18,arrow_art=21,help_art=22;

// The original list submits the middle, four edges, then four corners. Caps
// keep their authored size even during opening/closing scale animations.
inline void nine_slice(std::vector<ChromeSprite> &out,const Sprite *s,Rect r,bool additive) {
    const int widths[]{s[0].width,r.width/16-s[0].width-s[2].width,s[2].width};
    const int heights[]{s[0].height,r.height/16-s[0].height-s[6].height,s[6].height};
    const int xs[]{r.x,r.x+widths[0]*16,r.x+r.width-widths[2]*16};
    const int ys[]{r.y,r.y+heights[0]*16,r.y+r.height-heights[2]*16};
    for(const unsigned i:{4u,1u,7u,3u,5u,0u,2u,6u,8u}) {
        const auto col=i%3,row=i/3;
        if(widths[col]<=0 || heights[row]<=0)continue;
        out.push_back({s[i],{xs[col],ys[row],widths[col]*16,heights[row]*16},
                       col==1 || row==1 ? SpriteMode::stretched : SpriteMode::ordinary,additive});
    }
}
inline void horizontal_slice(std::vector<ChromeSprite> &out,const Sprite *s,Rect r) {
    const auto left=s[0].width*16,right=s[2].width*16;
    if(r.width>right)out.push_back({s[0],{r.x,r.y,left,s[0].height*16}});
    if(r.width>left+right)out.push_back({s[1],{r.x+left,r.y,r.width-left-right,s[1].height*16},SpriteMode::stretched});
    out.push_back({s[2],{r.x+r.width-right,r.y,right,s[2].height*16}});
}
}
