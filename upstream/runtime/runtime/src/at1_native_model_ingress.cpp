#include "at1_native_model_ingress.hpp"
#include "at1_native_model_author.hpp"
#ifdef AT1_NATIVE_MODEL_CUTOVER
#include "gs/native_model_ordered.hpp"
#include "ps2/system.hpp"
#endif

#include <atomic>
#include <cstring>

namespace ps2::at1_native_model_ingress {
namespace model=at1::native_model;
namespace author=at1::effect_author;
// Shared lifetime comes from the canonical render layout owner. Private
// qualification additionally links its terminal Shadow delivery.
void publish(const PoseWitness &,author::Group &&) noexcept;
std::uint64_t lifetime() noexcept;
namespace {
constexpr std::uint32_t shape_callback=0x338378;
#ifdef AT1_NATIVE_MODEL_SHADOW
constexpr std::uint32_t camera=0xc26930;
#endif
struct Binding {
    std::uint32_t object{}, base{}, extent{}, shape{}, directory_word{}, state{}, common{};
    std::uint64_t generation{}, epoch{}, timeline{};
    bool relocated{};
    std::optional<model::TexturedShape> source;
#ifdef AT1_NATIVE_MODEL_CUTOVER
    std::optional<at1_native_model_direct::Shape> direct;
    std::optional<at1_native_model_direct::Draw> collecting;
    std::uint32_t micro{},micro_node{};
    bool complete{};
#endif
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
void clear(Binding &b) noexcept {
#ifdef AT1_NATIVE_MODEL_CUTOVER
    gs::native_model_ordered::sender.forget(b.object);
#endif
    if (drawing==&b) drawing=nullptr; b={};
}
void drop(std::uint32_t object) noexcept { if (auto *b=lookup(object)) clear(*b); }
bool live(const Binding &b) noexcept {
    const bool decoded=b.source.has_value()
#ifdef AT1_NATIVE_MODEL_CUTOVER
        || b.direct.has_value()
#endif
        ;
    return decoded && b.relocated && b.epoch==lifetime() && b.timeline==timeline.load(std::memory_order_acquire) &&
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
        std::optional<model::TexturedShape> source;
#ifdef AT1_NATIVE_MODEL_SHADOW
        source=model::decode_textured_shape(bytes);
#endif
#ifdef AT1_NATIVE_MODEL_CUTOVER
        auto direct=at1_native_model_direct::decode_resource(bytes);
        if (!source && !direct) return;
#else
        if (!source) return;
#endif
        const auto shape=model::detail::hip_plugin(bytes,"Shape");
        if (!shape) return;
        std::uint32_t edge=0;
        for (std::size_t i=16;i<16u*model::detail::read_u32(bytes,12);i+=16)
            if (std::memcmp(bytes.data()+i,"Shape\0",6)==0) edge=base+static_cast<std::uint32_t>(i+12);
        if (!edge) return;
        *slot={object,base,extent,base+static_cast<std::uint32_t>(*shape),edge,0,0,
               ++generation,lifetime(),current,false,std::move(source)
#ifdef AT1_NATIVE_MODEL_CUTOVER
               ,std::move(direct),{},0,0,false
#endif
        };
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
        !fits(b->state,64) || !fits(b->common,256) || !live(*b)) return clear(*b);
#ifdef AT1_NATIVE_MODEL_CUTOVER
    if (b->direct) {
        // Relocation leaves the plugin names in the directory and replaces
        // only their edge offsets. Bind the source Micro owner, not a VIF PC.
        for (std::uint32_t at=b->base+16;at<b->base+16*word(b->base+12);at+=16) {
            if (at+16>end) return clear(*b);
            if (std::memcmp(g_ram+at,"Micro\0",6)) continue;
            const auto node=ptr(at+12);
            if (!fits(node,32) || node<b->base || node+32>end || word(node+8)!=0x3360d0 || b->micro)
                return clear(*b);
            b->micro=ptr(node+24); b->micro_node=node;
        }
        if (!fits(b->micro,56)) return clear(*b);
    }
#endif
}
void retire(const Cpu &c) noexcept { drop(physical(c.r[4].w[0])); }
void freed(const Cpu &c) noexcept {
    const auto address=physical(c.r[4].w[0]);
    if (!address) return;
    for (auto &b:owners) if (b.object && ((address>=b.base && address-b.base<b.extent) ||
        address==b.object || address==b.state || address==b.common || (b.state && address==ptr(b.state+12))
#ifdef AT1_NATIVE_MODEL_CUTOVER
        || address==b.micro
#endif
        )) clear(b);
}
void reset() noexcept {
    timeline.fetch_add(1,std::memory_order_release);
    drawing=nullptr;
    for (auto &b:owners) clear(b);
}
void begin(const Cpu &c) noexcept {
    drawing=nullptr; emitted=false;
    auto *b=lookup(physical(c.r[17].w[0]));
    if (!b || !b->state || !live(*b) || word(b->object+568) || ptr(b->object+20)!=b->common) return;
    drawing=b;
}
void end(const Cpu &) noexcept { drawing=nullptr; }
void shape_begin(const Cpu &c) noexcept {
#ifdef AT1_NATIVE_MODEL_CUTOVER
    auto *b=drawing;
    if (!b || !b->direct) return;
    b->collecting.reset(); b->complete=false;
    if (!live(*b) || physical(c.r[4].w[0])!=b->state || word(b->state+48)) return;
    b->collecting.emplace(); b->complete=true;
#else
    (void)c;
#endif
}
void shape_end(const Cpu &c) noexcept {
#ifdef AT1_NATIVE_MODEL_CUTOVER
    auto *b=drawing;
    if (!b || !b->collecting) return;
    auto collected=std::move(b->collecting); b->collecting.reset();
    if (!b->complete || c.r[2].w[0] || !live(*b) || collected->vertices.empty() ||
        physical(c.r[17].w[0])!=b->state || ptr(0xa83710)) return;
    const auto queue=ptr(0xa83740);
    if (!fits(queue,36,4)) return;
    const auto next=ptr(queue+8);
    if (next<32 || !fits(next-16,16)) return;
    try {
        gs::native_model_ordered::Tag outer{next-16,{}};
        std::memcpy(outer.words.data(),g_ram+outer.address,16);
        auto chain=std::make_unique<gs::native_model_ordered::Snapshot>();
        if (!chain->capture({g_ram,kRamSize},outer.words[1])) return;
        (void)gs::native_model_ordered::sender.bind(outer,std::move(chain),std::move(*collected),
            {frame_count(),b->epoch},b->object);
    } catch (...) {}
#else
    (void)c;
#endif
}

#ifdef AT1_NATIVE_MODEL_CUTOVER
static void collect_direct(Binding &b,const Cpu &c) {
    namespace direct=at1_native_model_direct;
    if (!b.collecting || !b.complete) return;
    const auto refuse=[&] { b.complete=false; };
    if (!live(b) || physical(c.r[17].w[0])!=b.state || c.r[2].w[0] || word(b.state+48)) return refuse();
    const auto chunk=ptr(b.state+12), record=physical(c.r[16].w[0]), matrix=physical(c.r[5].w[0]);
    if (!fits(chunk,16) || !word(chunk+12) || word(chunk+12)>512 || c.r[18].w[0]>=word(chunk+12) ||
        !fits(chunk,16+144*word(chunk+12)) || record!=chunk+16+144*c.r[18].w[0] ||
        matrix!=record+16 || (word(record+8)&1) || word(record+12)) return refuse();
    const auto selectors=ptr(b.state+52);
    if (!fits(selectors,4*word(chunk+12),4) || word(selectors+4*c.r[18].w[0])!=UINT32_MAX) return refuse();
    if (!fits(b.micro_node,32) || word(b.micro_node+8)!=0x3360d0 || ptr(b.micro_node+24)!=b.micro)
        return refuse();
    const auto index=word(b.micro+32), banks=word(b.micro+52), table=ptr(b.micro+48);
    if (!banks || banks>32 || index>=banks || !fits(table,banks*8,4) ||
        ptr(table+index*8)!=direct::bank_upload || (word(table+index*8+4)&2) ||
        word(b.micro+20)!=0x30000000 || word(b.micro+24)!=0x412 || word(b.micro+28)) return refuse();
    direct::Matrix camera_words,world;
    direct::Words guard;
    std::memcpy(camera_words.data(),g_ram+b.common,64);
    std::memcpy(world.data(),g_ram+matrix,64);
    std::memcpy(guard.data(),g_ram+b.common+224,16);
    auto next=direct::build(*b.direct,camera_words,world,guard,word(b.common+216),b.generation);
    if (!next || next->vertices.size()>direct::max_vertices-b.collecting->vertices.size()) return refuse();
    if (b.collecting->vertices.empty()) b.collecting=std::move(next);
    else {
        if (b.collecting->mode!=next->mode) return refuse();
        b.collecting->group.passes.push_back(std::move(next->group.passes.front()));
        b.collecting->vertices.insert(b.collecting->vertices.end(),next->vertices.begin(),next->vertices.end());
    }
}
#endif
// Keep the original 32EDB8 matrix REF and 32EF80 mesh CALL. This source hook
// authors immutable geometry; shape_end binds the completed outer CALL, and
// the channel-1/GS owners make the accepted, ordered raster replacement.
// The old small-near preview below remains private qualification only.
void pre_vif(const Cpu &c) noexcept {
#ifdef AT1_NATIVE_MODEL_CUTOVER
    if (drawing && drawing->direct) {
        try { collect_direct(*drawing,c); }
        catch (...) { drawing->complete=false; }
    }
#endif
#ifdef AT1_NATIVE_MODEL_SHADOW
    const auto *b=drawing;
    if (!b || !b->source || emitted || !live(*b) || physical(c.r[17].w[0])!=b->state || c.r[18].w[0] || c.r[2].w[0]) return;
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
        author::Group group{{{{1728*16,1824*16,640,448}}},{std::move(draw->image)},{std::move(draw->draw)}};
        emitted=true;
        publish(pose,std::move(group));
    } catch (...) {}
#else
    (void)c;
#endif
}
} // namespace ps2::at1_native_model_ingress
