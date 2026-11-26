#pragma once

namespace at1::qmap_material {

struct Texture {
    unsigned width{},height{},bytes_per_texel{},palette_blocks{};
    explicit constexpr operator bool() const noexcept { return width!=0; }
    constexpr bool disjoint_vram(unsigned texture,unsigned palette) const noexcept {
        constexpr unsigned vram_blocks=0x4000;
        if (!width || texture>=vram_blocks || palette>=vram_blocks) return false;
        const unsigned blocks=width*height*bytes_per_texel/256;
        return blocks<=vram_blocks-texture && palette_blocks<=vram_blocks-palette &&
            (texture+blocks<=palette || palette+palette_blocks<=texture);
    }
};

// The verified high-byte swizzle has 64x32 pages. Width is also the
// required row pitch; it doesn't constrain the number of page rows.
constexpr Texture texture_view(unsigned psm,unsigned tbw,unsigned tw,unsigned th) noexcept {
    if ((tw!=7 && tw!=8) || (th!=7 && th!=8)) return {};
    const unsigned w=1u<<tw,h=1u<<th;
    if (tbw!=w/64) return {};
    if (psm==0x1bu) return {w,h,4,4}; // T8H, 256 CT32 palette entries
    if (psm==0x13u && w==128 && h==128) return {w,h,1,4}; // T8 (packed)
    if ((psm==0x24u || psm==0x2cu) && w==256 && h==256) return {w,h,4,1}; // T4HL/HH
    return {};
}

} // namespace at1::qmap_material
