#pragma once

#include "ps2/vu_ops.hpp"
#include "../../engine/include/at1/native_model_tex2d.hpp"

namespace ps2::at1_native_model_direct {
namespace author = ::at1::effect_author;
namespace model = ::at1::native_model;
using Words = std::array<std::uint32_t,4>;
using Matrix = std::array<Words,4>;
constexpr std::uint32_t bank_upload = 0x3e4190;
constexpr std::size_t max_vertices = 4095;

// The direct bank-8 path consumes four source streams; normal and ST are
// immaterial when TME/FGE are clear. Retain source color, including its byte
// truncation, instead of borrowing the bank-4 preview's lighting coefficient.
struct Corner {
    Words position{}, color{};
};
struct Shape {
    std::vector<Corner> corners;
};
struct Vertex {
    std::uint32_t x16{}, y16{}, z{};
    std::array<std::uint8_t,4> rgba{};
    bool operator==(const Vertex &) const = default;
};
struct Draw {
    author::Group group;
    std::vector<Vertex> vertices;
    std::uint32_t mode{};
};

inline bool finite_word(std::uint32_t word) noexcept {
    return (word&0x7f800000u)!=0x7f800000u;
}

// The same source descriptor and submesh accessors as 0x33B800/0x33B888.
// No material selector or texture edge, exactly one triangle-list, optional
// four-vector coefficient block (unused by this particular source program).
inline std::optional<Shape> decode(std::span<const std::uint8_t> chunk) {
    const auto u=[&](std::size_t i) { return model::detail::read_u32(chunk,i*4); };
    if (chunk.size()<112 || chunk.size()%16 || u(0)!=0x30101 || u(2) ||
        u(3)!=chunk.size()/16 || u(4) || u(5) || u(6) || u(7)!=1 ||
        u(8) || u(9)!=(chunk.size()-48)/4 || u(10) || u(11)!=1 ||
        u(12) || u(13)!=1 || u(14) || u(15) || u(16) || u(17) || u(18) ||
        (u(19)!=0 && u(19)!=4) || u(20) || u(21) || u(22) || u(23)) return {};
    const std::size_t descriptor=96+16*u(19);
    if (descriptor+16>chunk.size() || u(descriptor/4) ||
        u(descriptor/4+1)!=(chunk.size()-descriptor-16)/4 ||
        u(descriptor/4+2)!=0x8000180b) return {};
    const std::size_t count=u(descriptor/4+3);
    if (!count || count>max_vertices || count%3 || chunk.size()-descriptor-16!=count*64) return {};
    Shape result;
    result.corners.reserve(count);
    for (std::size_t i=0;i<count;++i) {
        Corner v;
        for (unsigned j=0;j<4;++j) {
            v.position[j]=u((descriptor+16+16*i)/4+j);
            v.color[j]=u((descriptor+16+16*(count*3+i))/4+j);
            if (!finite_word(v.position[j]) || !finite_word(v.color[j])) return {};
        }
        // The source ignores position.W. Color lanes are VFT0I0, with the
        // packed writer retaining the low byte. Reject wrapping inputs.
        for (unsigned j=0;j<4;++j) {
            const float f=std::bit_cast<float>(v.color[j]);
            if (!(f>=0.f && f<256.f)) return {};
        }
        result.corners.push_back(v);
    }
    return result;
}

inline std::optional<Shape> decode_resource(std::span<const std::uint8_t> resource) {
    const auto plugin=model::detail::hip_plugin(resource,"Shape");
    if (!plugin) return {};
    const auto directory=model::detail::hip_chunk(resource,*plugin,0x30101);
    if (!directory || directory->size()<48) return {};
    std::optional<std::size_t> mesh;
    for (std::size_t at=32;at<directory->size();at+=16) {
        if (model::detail::read_u32(*directory,at)!=0x30101 ||
            model::detail::read_u32(*directory,at+4)!=0x1000001) continue;
        if (mesh || model::detail::read_u32(*directory,at+12)) return {};
        mesh=model::detail::read_u32(*directory,at+8);
    }
    if (!mesh || *mesh<*plugin+directory->size()) return {};
    const auto chunk=model::detail::hip_chunk(resource,*mesh,0x30101);
    if (!chunk || model::detail::read_u32(*chunk,4)!=0x1000001) return {};
    return decode(*chunk);
}

// Native evaluation of the pinned bank-8 matrix/vertex equations. Use the
// same rounded arithmetic as compiled VU bodies (vuops), not EE macro-mode
// arithmetic (vu), whose product/add truncation is observably different.
// No guest registers, instruction dispatch, VIF/GIF input or VU memory is
// involved. W is divided before XY16/Z24 quantization; XYZF retains Z >> 4.
inline std::optional<std::vector<Vertex>> project(const Shape &shape,const Matrix &camera,
        const Matrix &world,const Words &guard) {
    if (shape.corners.empty() || shape.corners.size()>max_vertices || shape.corners.size()%3) return {};
    for (unsigned col=0;col<4;++col) {
        for (auto w:camera[col]) if (!finite_word(w)) return {};
        for (auto w:world[col]) if (!finite_word(w)) return {};
    }
    for (auto w:guard) if (!finite_word(w)) return {};
    Matrix composed{};
    const auto transform=[](const Matrix &m,const Words &v) {
        Words result;
        for (unsigned lane=0;lane<4;++lane) {
            auto value=vuops::mul(m[0][lane],v[0]);
            value=vuops::madd(value,m[1][lane],v[1]);
            value=vuops::madd(value,m[2][lane],v[2]);
            result[lane]=vuops::madd(value,m[3][lane],v[3]);
        }
        return result;
    };
    for (unsigned col=0;col<4;++col) composed[col]=transform(camera,world[col]);
    const auto half=fp::key(guard[3]&fp::kAbs);
    std::vector<Vertex> out;
    out.reserve(shape.corners.size());
    for (const auto &source:shape.corners) {
        auto local=source.position; local[3]=fp::kOne;
        auto position=transform(composed,local);
        const auto w=position[3];
        const auto quotient=fp::div(fp::kOne,w);
        if (quotient.invalid || (w&fp::kSign) || !(std::bit_cast<float>(w)>0)) return {};
        for (unsigned lane=0;lane<3;++lane) position[lane]=vuops::mul(position[lane],quotient.value);
        // The original program's guardband/ADC policy differs from native
        // clip-volume clipping. Only wholly source-visible triangles enter.
        Words clip{
            vuops::mul(vuops::sub(position[0],std::bit_cast<std::uint32_t>(2048.f)),guard[0]),
            vuops::mul(vuops::sub(position[1],std::bit_cast<std::uint32_t>(2048.f)),guard[1]),
            vuops::sub(guard[2],w),0};
        for (unsigned lane=0;lane<3;++lane) {
            const auto value=fp::key(clip[lane]);
            if (value>half || value< -half) return {};
        }
        Words fixed{};
        for (unsigned lane=0;lane<3;++lane) fixed[lane]=fp::to_fixed(position[lane],4);
        if (fixed[0]>65535 || fixed[1]>65535 || (fixed[2]>>4)>65535) return {};
        Vertex v{fixed[0],fixed[1],fixed[2]>>4,{}};
        for (unsigned lane=0;lane<4;++lane) v.rgba[lane]=std::uint8_t(fp::to_fixed(source.color[lane],0));
        if (v.rgba[3]!=128) return {};
        out.push_back(v);
    }
    // Current native MeshDraw interpolates color perspectively and depth in
    // float. Constant-per-triangle source values are exactly equivalent; a
    // varying source equation must not silently inherit that policy.
    for (std::size_t i=0;i<out.size();i+=3)
        for (unsigned j=1;j<3;++j)
            if (out[i+j].z!=out[i].z || out[i+j].rgba!=out[i].rgba) return {};
    return out;
}

inline std::optional<Draw> build(const Shape &shape,const Matrix &camera,const Matrix &world,
        const Words &guard,std::uint32_t mode,std::uint64_t generation) {
    // PRMODE's flags are authored independently of PRIM. Only IIP/ABE may
    // vary in this opaque, untextured family; CTXT/FGE/AA/FST are excluded.
    if (mode&~0x48u || !generation) return {};
    auto vertices=project(shape,camera,world,guard);
    if (!vertices) return {};
    auto geometry=std::make_shared<author::MeshGeometry>();
    geometry->vertices.reserve(vertices->size()); geometry->indices.reserve(vertices->size());
    for (const auto &v:*vertices) {
        geometry->indices.push_back(std::uint32_t(geometry->vertices.size()));
        geometry->vertices.push_back({{
            float(std::int32_t(v.x16)-1728*16)/5120.f-1.f,
            1.f-float(std::int32_t(v.y16)-1824*16)/3584.f,
            float(v.z)/65536.f,1.f},{0.f,0.f},
            {v.rgba[0]/255.f,v.rgba[1]/255.f,v.rgba[2]/255.f,1.f}});
    }
    static const auto white=std::make_shared<const author::RgbaImage>(author::RgbaImage{1,1,{{255,255,255,255}}});
    author::Material material; material.depth_write=true;
    author::Group group{{{{1728*16,1824*16,640,448}}},{{1,white,generation,false}},
        {author::MeshDraw{0,1,std::move(geometry),0,std::uint32_t(vertices->size()),material,{}}}};
    return Draw{std::move(group),std::move(*vertices),mode};
}
} // namespace ps2::at1_native_model_direct
