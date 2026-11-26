#pragma once

namespace at1::qmap_material {

struct Texture {
    unsigned width{},height{},bits_per_texel{},palette_blocks{};
    bool shares_color_high_lane{};
    explicit constexpr operator bool() const noexcept { return width!=0; }
    constexpr bool disjoint_vram(unsigned texture,unsigned palette) const noexcept {
        constexpr unsigned vram_blocks=0x4000;
        if (!width || texture>=vram_blocks || palette>=vram_blocks) return false;
        const unsigned blocks=width*height*bits_per_texel/(8*256);
        return blocks<=vram_blocks-texture && palette_blocks<=vram_blocks-palette &&
            (texture+blocks<=palette || palette+palette_blocks<=texture);
    }
};

// All admitted extents contain whole GS pages. Width is also the required
// row pitch; it doesn't constrain the number of page rows. PSMT8 and PSMT4
// are packed, while the high-lane formats consume full CT32 storage.
constexpr Texture texture_view(unsigned psm,unsigned tbw,unsigned tw,unsigned th) noexcept {
    if ((tw!=7 && tw!=8) || (th!=7 && th!=8)) return {};
    const unsigned w=1u<<tw,h=1u<<th;
    if (tbw!=w/64) return {};
    if (psm==0x1bu) return {w,h,32,4,true}; // T8H, 256 CT32 palette entries
    if (psm==0x13u) return {w,h,8,4,false}; // packed T8
    if (psm==0x14u) return {w,h,4,1,false}; // packed T4
    if (psm==0x24u || psm==0x2cu) return {w,h,32,1,true}; // T4HL/HH
    return {};
}

} // namespace at1::qmap_material
