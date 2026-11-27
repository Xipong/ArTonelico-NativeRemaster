#pragma once

#include "native_model_shape.hpp"
#include <string_view>

namespace at1::native_model {
namespace detail {
inline bool has(std::span<const std::uint8_t> in, std::size_t offset, std::size_t size) {
    return offset<=in.size() && size<=in.size()-offset;
}
inline std::uint64_t read_u64(std::span<const std::uint8_t> in, std::size_t offset) {
    return read_u32(in,offset) | (std::uint64_t(read_u32(in,offset+4))<<32);
}
inline std::optional<std::span<const std::uint8_t>> hip_chunk(
    std::span<const std::uint8_t> resource, std::size_t offset, std::uint32_t kind) {
    if (offset%16 || !has(resource,offset,16) || read_u32(resource,offset)!=kind || read_u32(resource,offset+8))
        return {};
    const std::size_t count = read_u32(resource,offset+12);
    if (!count || count>(resource.size()-offset)/16) return {};
    return resource.subspan(offset,16*count);
}
inline std::optional<std::size_t> hip_plugin(std::span<const std::uint8_t> in, std::string_view name) {
    if (in.size()<16) return {};
    const std::size_t extent = read_u32(in,12);
    if (extent<2 || extent>in.size()/16) return {};
    std::optional<std::size_t> result;
    for (std::size_t i=16; i<16*extent; i+=16) {
        const auto *chars = reinterpret_cast<const char *>(in.data()+i);
        if (std::string_view(chars,name.size())!=name || chars[name.size()]!='\0') continue;
        if (result) return {};
        const std::size_t offset = read_u32(in,i+12);
        if (offset<16*extent) return {};
        result = offset;
    }
    return result;
}
}

// Before Tex2d 0x3364D0 builds uploads, 0x33BA20 yields a source record;
// 0x336614..0x336628 read the index word count, 0x33668C reads palette word
// count, and 0x337018..0x337060 read bitmap and CLUT dimensions. This subset
// has one linear row-major 4-bit index image (low nibble first), 16 RGBA32
// palette entries and no mipmaps. The packed authored image descriptor supplies
// format/extent identity only; no commands, addresses or framebuffer are read.
inline std::optional<effect_author::RgbaImage> decode_hip_tex2d4(std::span<const std::uint8_t> chunk) {
    using detail::read_u32;
    if (chunk.size()<64 || read_u32(chunk,0)!=0x20101 || read_u32(chunk,8) ||
        chunk.size()%16 || read_u32(chunk,12)!=chunk.size()/16 || read_u32(chunk,16) ||
        read_u32(chunk,20) || read_u32(chunk,24) || read_u32(chunk,28)!=1 ||
        read_u32(chunk,40) || read_u32(chunk,44)) return {};
    const auto descriptor=detail::read_u64(chunk,32);
    const auto width=read_u32(chunk,56)&0xffff, height=read_u32(chunk,56)>>16;
    const auto image_bytes=std::uint64_t(read_u32(chunk,48))*4;
    if (((descriptor>>20)&63)!=20 || ((descriptor>>34)&7)!=1 || ((descriptor>>51)&1023)!=0 ||
        width!=(1u<<((descriptor>>26)&15)) || height!=(1u<<((descriptor>>30)&15)) ||
        width<2 || width>1024 || height>1024 || image_bytes!=std::size_t(width)*height/2 ||
        read_u32(chunk,52)!=16 || read_u32(chunk,60)!=0x20008 || chunk.size()-64!=image_bytes+64)
        return {};
    std::array<hse_source::Pixel,16> palette;
    for (std::size_t i=0; i<palette.size(); ++i) {
        const auto off=64+image_bytes+4*i;
        const auto alpha=unsigned(chunk[off+3]);
        if (alpha>128) return {};
        palette[i]={chunk[off],chunk[off+1],chunk[off+2],static_cast<std::uint8_t>((alpha*255+64)/128)};
    }
    effect_author::RgbaImage result{width,height,{}};
    result.pixels.reserve(image_bytes*2);
    for (auto byte : chunk.subspan(64,image_bytes)) {
        result.pixels.push_back(palette[byte&15]);
        result.pixels.push_back(palette[byte>>4]);
    }
    return result;
}

struct TexturedShapeDraw {
    effect_author::Image image;
    effect_author::MeshDraw draw;
};
struct TexturedShape {
    TriangleList triangles;
    effect_author::Image::Rgba pixels;
    std::uint32_t part_id{}; // original Shape child, not its position in a submission
};

// One direct textured TriangleList: resolve original Shape and Tex2d resource
// edges as used at 0x337CB4 -> 0x3379B8 and 0x336E88 -> 0x3364D0, before those
// routines emit their packets. Only one image, one selector, one submesh. The
// selector must name that image, which also disallows substituting a convenient
// colocated texture. No meaning is assigned to the selector's render-state
// words. Decode at resource load; repeat poses borrow the original decoded image.
inline std::optional<TexturedShape> decode_textured_shape(std::span<const std::uint8_t> resource) {
    using detail::read_u32;
    constexpr std::uint32_t shape_kind=0x30101, texture_kind=0x20101;
    const auto sk=detail::hip_plugin(resource,"Shape"), tk=detail::hip_plugin(resource,"Tex2d");
    if (!sk || !tk) return {};
    const auto shape_dir=detail::hip_chunk(resource,*sk,shape_kind), tex_dir=detail::hip_chunk(resource,*tk,texture_kind);
    if (!shape_dir || !tex_dir || shape_dir->size()!=80 || tex_dir->size()!=64 ||
        (*tk<*sk+shape_dir->size() && *sk<*tk+tex_dir->size())) return {};
    const auto edge=[](std::span<const std::uint8_t> dir,std::size_t at,std::uint32_t kind,std::uint32_t id) {
        return read_u32(dir,at)==kind && read_u32(dir,at+4)==id && !read_u32(dir,at+12);
    };
    if (!edge(*shape_dir,32,shape_kind,0x1000001) || !edge(*shape_dir,48,texture_kind,0x1000002) ||
        !edge(*shape_dir,64,shape_kind,0x1000002) || !edge(*tex_dir,32,texture_kind,0x1000001) ||
        !edge(*tex_dir,48,texture_kind,0x1000002)) return {};
    const auto mesh_at=read_u32(*shape_dir,40), selector_at=read_u32(*shape_dir,56), texture_at=read_u32(*tex_dir,40);
    if (selector_at!=read_u32(*tex_dir,56) || texture_at<std::max(*sk+shape_dir->size(),*tk+tex_dir->size())) return {};
    const auto mesh=detail::hip_chunk(resource,mesh_at,shape_kind);
    const auto selector=detail::hip_chunk(resource,selector_at,texture_kind);
    const auto texture=detail::hip_chunk(resource,texture_at,texture_kind);
    if (!mesh || !selector || !texture || mesh->size()<112 || selector->size()!=96 || texture->size()<64 ||
        std::uint64_t(texture_at)+texture->size()>selector_at || std::uint64_t(selector_at)+selector->size()>mesh_at ||
        read_u32(*mesh,4)!=0x1000001 || read_u32(*selector,4)!=0x1000002 || read_u32(*texture,4)!=0x1000001 ||
        detail::read_u64(*selector,64)!=detail::read_u64(*texture,32)) return {};
    const std::array<std::uint32_t,12> direct_words{0,0,0,1, 0,0,0,1, 0,1,0,1};
    for (std::size_t i=0;i<direct_words.size();++i) {
        if (i==5) { if (read_u32(*mesh,16+4*i)!=(mesh->size()-48)/4) return {}; }
        else if (read_u32(*mesh,16+4*i)!=direct_words[i]) return {};
    }
    for (std::size_t at=64; at<96; at+=4) if (read_u32(*mesh,at)) return {};
    const auto descriptor=mesh->subspan(96);
    if (read_u32(descriptor,0) || read_u32(descriptor,4)!=(descriptor.size()-16)/4 ||
        read_u32(descriptor,8)!=0x80001813) return {};
    auto triangles=decode_shape_triangles(descriptor);
    if (!triangles) return {};
    auto pixels=decode_hip_tex2d4(*texture);
    if (!pixels) return {};
    return TexturedShape{std::move(*triangles),std::make_shared<const effect_author::RgbaImage>(std::move(*pixels)),read_u32(*mesh,4)};
}

// Matrix and material policy come from the native scene. This is not a
// substitute for the original hierarchy/animation, lighting or blend code.
inline std::optional<TexturedShapeDraw> build_textured_shape_draw(
    const TexturedShape &source,const LocalToClip &local_to_clip,
    effect_author::SurfaceId target,std::uint16_t image_ordinal,std::uint64_t image_generation,
    const effect_author::Material &material,bool linear) {
    if (!source.pixels || !material.valid() || material.blend==effect_author::Material::Blend::modulated_add_rgb)
        return {};
    auto geometry=project_triangles(source.triangles,local_to_clip);
    if (!geometry) return {};
    const auto count=static_cast<std::uint32_t>(geometry->indices.size());
    return TexturedShapeDraw{
        {image_ordinal,source.pixels,image_generation,linear},
        {target,image_ordinal,std::make_shared<const effect_author::MeshGeometry>(std::move(*geometry)),0,count,material,{}}};
}

} // namespace at1::native_model
