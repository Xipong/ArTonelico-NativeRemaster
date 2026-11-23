#pragma once

#include "at1/native_model_tex2d.hpp"
#include "ps2/generated.hpp"

namespace ps2::at1_native_model_author {
namespace model = at1::native_model;
namespace author = at1::effect_author;

// Private, thread-local qualification. The loading/render owner must attest
// the decoded authored resource and bind it to the relocated Shape state and
// the camera matrix used by this same dispatch. Do not arm from addresses
// learned later via DMA; do not install this for shared/retired guest objects.
// Output is an isolated native preview; never suppress an original call.
struct Preview {
    const model::TexturedShape &resource;
    std::uint32_t shape_state{}, camera_columns{};
    std::uint64_t image_generation{};
    author::Material material;
    bool linear{};
    std::optional<model::TexturedShapeDraw> draw;
};
inline thread_local Preview *active{};
inline thread_local bool occupied{};
class Observe {
public:
    explicit Observe(Preview &preview) : previous_(active), outer_(occupied) {
        if (!outer_) preview.draw.reset();
        active=outer_?nullptr:&preview;
        occupied=true;
    }
    ~Observe() { active=previous_; occupied=outer_; }
    Observe(const Observe &)=delete;
    Observe &operator=(const Observe &)=delete;
private:
    Preview *previous_;
    bool outer_;
};

// Native clip-space rows from the standard HiP camera: author XY are centered
// at 2048 with the 640x448 design aperture, and depth decreases 65000 -> 1
// from near to far. Compose the real column-major camera and Hrchy matrices
// before normalizing the viewport, retaining W (no per-vertex divide).
inline std::optional<model::LocalToClip> camera_shape(
    std::span<const std::uint8_t,64> camera,std::span<const std::uint8_t,64> world) {
    const auto get=[](auto in,unsigned row,unsigned col) { return model::detail::read_f32(in,(4*col+row)*4); };
    model::LocalToClip clip{};
    for (unsigned col=0;col<4;++col) {
        std::array<double,4> xyzw{};
        for (unsigned row=0;row<4;++row)
            for (unsigned j=0;j<4;++j) xyzw[row]+=double(get(camera,row,j))*get(world,j,col);
        const std::array<double,4> normalized{
            (xyzw[0]-2048*xyzw[3])/320,(2048*xyzw[3]-xyzw[1])/224,
            (65000*xyzw[3]-xyzw[2])/64999,xyzw[3]};
        for (unsigned row=0;row<4;++row) {
            constexpr double limit=std::numeric_limits<float>::max();
            if (!(normalized[row]>=-limit && normalized[row]<=limit)) return {};
            clip[row][col]=static_cast<float>(normalized[row]);
        }
    }
    return clip;
}

// 0x337E84 continuation, after the per-record Clip decision and the index
// guard, at the call with return PC 0x337E98. a1 is already the unrepacked
// Hrchy matrix address. r17/r16/r18 are live Shape state/record/bone index.
inline void pre_vif(const Cpu &cpu) noexcept {
    auto *preview=active;
    if (!preview || preview->draw || !preview->image_generation) return;
    const auto in=std::span<const std::uint8_t>(g_ram,kRamSize);
    const auto fits=[&](std::uint32_t address,std::size_t size) {
        return address>=16 && address%16==0 && model::detail::has(in,address,size);
    };
    const auto state=cpu.r[17].w[0], record=cpu.r[16].w[0], matrix=cpu.r[5].w[0];
    if (state!=preview->shape_state || cpu.r[18].w[0] || cpu.r[2].w[0] ||
        !fits(state,64) || !fits(record,144) || matrix!=record+16 || cpu.r[19].w[0]!=0xffffffffu ||
        !fits(preview->camera_columns,64)) return;
    const auto chunk=model::detail::read_u32(in,state+12);
    if (!fits(chunk,160) || record!=chunk+16 || model::detail::read_u32(in,chunk+12)!=1 ||
        model::detail::read_u32(in,record+8) || model::detail::read_u32(in,record+12)) return;
    const auto clip=camera_shape(std::span<const std::uint8_t,64>(in.data()+preview->camera_columns,64),
                                 std::span<const std::uint8_t,64>(in.data()+matrix,64));
    if (!clip) return;
    // Allocation failure or admission failure must never influence the author.
    try {
        preview->draw=model::build_textured_shape_draw(preview->resource,*clip,0,1,preview->image_generation,
                                                      preview->material,preview->linear);
    } catch (...) {}
}
} // namespace ps2::at1_native_model_author
