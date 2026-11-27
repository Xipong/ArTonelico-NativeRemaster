#include "at1_native_model_ingress.hpp"
#include "at1_native_model_author.hpp"

#include <atomic>
#include <cstring>

namespace ps2::at1_native_model_ingress {
namespace model=at1::native_model;
namespace author=at1::effect_author;
// Linked to the canonical private Shadow queue in PLAYER; the source replay
// can substitute only its terminal delivery and still execute this same owner.
void publish(const PoseWitness &,author::Group &&) noexcept;
std::uint64_t lifetime() noexcept;
namespace {
constexpr std::uint32_t camera=0xc26930, shape_callback=0x338378;
struct Binding {
    std::uint32_t object{}, base{}, extent{}, shape{}, directory_word{}, state{}, common{};
    std::uint64_t generation{}, epoch{}, timeline{};
    bool relocated{};
    std::optional<model::TexturedShape> source;
};
thread_local std::array<Binding,32> owners;
std::atomic<std::uint64_t> generation{}, timeline{1};
thread_local Binding *drawing;
thread_local bool emitted;

std::uint32_t physical(std::uint32_t value) noexcept {
    switch (value & 0xfe000000u) {
    case 0: case 0x20000000u: case 0x30000000u: case 0x80000000u: case 0xa0000000u:
        return value&0x01ffffffu;
    default: return 0;
    }
}
bool fits(std::uint32_t p,std::size_t n,std::uint32_t align=16) noexcept {
    return p>=16 && p%align==0 && p<=kRamSize && n<=kRamSize-p;
}
std::uint32_t word(std::uint32_t p) noexcept {
    return model::detail::read_u32(std::span<const std::uint8_t>(g_ram,kRamSize),p);
}
std::uint32_t ptr(std::uint32_t p) noexcept { return physical(word(p)); }
Binding *lookup(std::uint32_t object) noexcept {
    for (auto &b:owners) if (object && b.object==object) return &b;
    return nullptr;
}
void clear(Binding &b) noexcept { if (drawing==&b) drawing=nullptr; b={}; }
void drop(std::uint32_t object) noexcept { if (auto *b=lookup(object)) clear(*b); }
bool live(const Binding &b) noexcept {
    return b.source && b.relocated && b.epoch==lifetime() && b.timeline==timeline.load(std::memory_order_acquire) &&
           ptr(b.object+76)==b.base &&
           ptr(b.directory_word)==b.shape && word(b.base)==0x02000001 &&
           word(b.shape+8)==shape_callback && ptr(b.shape+24)==b.state;
}
} // namespace

void loaded(const Cpu &c) noexcept {
    // 14F0D4 immediately after installed 102298 returned the decoded extent;
    // original 32BC80 has not yet rewritten file offsets into RAM pointers.
    const auto object=physical(c.r[17].w[0]), base=physical(c.r[2].w[0]), sp=physical(c.r[29].w[0]);
    drop(object);
    if (c.r[31].w[0]!=0x14f0d4 || !fits(object,608) || !fits(sp,16) || !fits(base,16)) return;
    const auto extent=word(sp);
    if (extent>2u*1024*1024 || extent<16 || !fits(base,extent) || word(base)!=1 || generation==UINT64_MAX ||
        (object<base+extent && base<object+608)) return;
    const auto current=timeline.load(std::memory_order_acquire);
    for (auto &b:owners) if (b.object && (b.epoch!=lifetime() || b.timeline!=current ||
        (base<b.base+b.extent && b.base<base+extent))) clear(b);
    const auto slot=std::ranges::find(owners,0u,&Binding::object);
    if (slot==owners.end()) return;
    const auto bytes=std::span<const std::uint8_t>(g_ram+base,extent);
    try {
        auto source=model::decode_textured_shape(bytes);
        if (!source) return;
        const auto shape=model::detail::hip_plugin(bytes,"Shape");
        if (!shape) return;
        std::uint32_t edge=0;
        for (std::size_t i=16;i<16u*model::detail::read_u32(bytes,12);i+=16)
            if (std::memcmp(bytes.data()+i,"Shape\0",6)==0) edge=base+static_cast<std::uint32_t>(i+12);
        if (!edge) return;
        *slot={object,base,extent,base+static_cast<std::uint32_t>(*shape),edge,0,0,
               ++generation,lifetime(),current,false,std::move(source)};
    } catch (...) {}
}
void relocated(const Cpu &c) noexcept {
    auto *b=lookup(physical(c.r[17].w[0]));
    if (!b) return;
    if (c.r[31].w[0]!=0x14f0e0 || c.r[2].w[0] || b->epoch!=lifetime() || ptr(b->object+76)!=b->base ||
        word(b->base)!=0x02000001 || ptr(b->directory_word)!=b->shape || word(b->shape+8)!=shape_callback)
        return clear(*b);
    b->relocated=true;
}
void ready(const Cpu &c) noexcept {
    auto *b=lookup(physical(c.r[19].w[0]));
    if (!b) return;
    const auto root=ptr(b->object), end=b->base+b->extent;
    b->state=ptr(b->shape+24); b->common=ptr(b->object+20);
    if (c.r[31].w[0]!=0x14f4a0 || !fits(root,32) || root<b->base || root+32>end ||
        !fits(b->state,64) || !fits(b->common,256) || !live(*b)) clear(*b);
}
void retire(const Cpu &c) noexcept { drop(physical(c.r[4].w[0])); }
void freed(const Cpu &c) noexcept {
    const auto address=physical(c.r[4].w[0]);
    if (!address) return;
    for (auto &b:owners) if (b.object && ((address>=b.base && address-b.base<b.extent) ||
        address==b.object || address==b.state || address==b.common || (b.state && address==ptr(b.state+12)))) clear(b);
}
void reset() noexcept {
    timeline.fetch_add(1,std::memory_order_release);
    drawing=nullptr;
    for (auto &b:owners) clear(b);
}
void begin(const Cpu &c) noexcept {
    drawing=nullptr; emitted=false;
    auto *b=lookup(physical(c.r[17].w[0]));
    if (!b || !b->state || !live(*b) || word(b->object+568) || ptr(b->object+20)!=b->common ||
        std::memcmp(g_ram+b->common,g_ram+camera,64)!=0) return;
    drawing=b;
}
void end(const Cpu &) noexcept { drawing=nullptr; }
// Cut seam (native_model_cut.hpp): do NOT skip 0x32EDB8 here. It sets up the
// old producer. At 0x337EBC the later mesh CALL already owns legacy execution,
// and the cached Shape path at 0x338510 has a different owner. To remove an
// exact mesh raster, prove its enclosing CALL's selector/VIF/SDK side effects
// remain; prepare and commit at the source-order position before that CALL.
// A private shadow owns neither main color nor main depth. The live ordered
// route draw_authored_scene -> append_authored_scene loads both attachments;
// scene_picture later seals their color. Queued legacy tests/readback, texture
// feedback and VRAM aliases must be closed by that render owner before a cut.
// This preview's clip matrix has small-near Z; live Painter is large-near.
// A successful preview cannot prove either depth ties or destination alpha.
void pre_vif(const Cpu &c) noexcept {
    const auto *b=drawing;
    if (!b || emitted || !live(*b) || physical(c.r[17].w[0])!=b->state || c.r[18].w[0] || c.r[2].w[0]) return;
    const auto record=physical(c.r[16].w[0]), matrix=physical(c.r[5].w[0]), chunk=ptr(b->state+12);
    if (!fits(chunk,160) || record!=chunk+16 || matrix!=record+16 || word(chunk+12)!=1 ||
        word(record+8) || word(record+12) || std::memcmp(g_ram+b->common,g_ram+camera,64)!=0) return;
    PoseWitness pose{b->generation,b->timeline,b->epoch,{}};
    std::memcpy(pose.camera.data(),g_ram+camera,pose.camera.size());
    const auto clip=at1_native_model_author::camera_shape(pose.camera,std::span<const std::uint8_t,64>(g_ram+matrix,64));
    if (!clip) return;
    try {
        author::Material policy; policy.depth_write=true; // private native comparison, not source blend equivalence
        auto draw=model::build_textured_shape_draw(*b->source,*clip,0,1,b->generation,policy,false);
        if (!draw) return;
        draw->draw.motion_part=(std::uint64_t{0x484950}<<32)|b->source->part_id;
        draw->draw.motion_lifetime=b->generation;
        author::Group group{{{{1728*16,1824*16,640,448}}},{std::move(draw->image)},{std::move(draw->draw)}};
        emitted=true;
        publish(pose,std::move(group));
    } catch (...) {}
}
} // namespace ps2::at1_native_model_ingress
