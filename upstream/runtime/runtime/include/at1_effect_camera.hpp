#pragma once

#include "at1_effect_math.hpp"
#include "at1_field_camera.hpp"

namespace ps2::kernel { int current_thread(); bool in_handler(); }

namespace ps2::effect_camera {
struct Binding {
    scene_source::Camera source{};
    std::shared_ptr<const scene_source::VisualWorldState> visual;
    scene_source::Matrix model{};
};
// The caller supplies an authenticated context operand. Equality here checks
// that known camera's arithmetic; it does not search for or infer a camera.
inline std::optional<Binding> capture(unsigned context,const effect_math::Mat &projector,
                                      const effect_math::Mat &model,bool view_first=false) {
    if((context&15u) || !field_camera::span(context,208))return {};
    const auto *camera=field_camera::resolve(context);
    if(!camera)return {};
    const auto view=std::bit_cast<effect_math::Mat>(camera->view);
    const auto projection=std::bit_cast<effect_math::Mat>(camera->projection);
    const auto expected=view_first ? effect_math::multiply(projection,effect_math::multiply(view,model))
                                  : effect_math::multiply(effect_math::multiply(projection,view),model);
    if(expected!=projector)return {};
    return Binding{*camera,field_camera::visual_snapshot(*camera),std::bit_cast<scene_source::Matrix>(model)};
}

// The decoded source ABI loads a projection from context +208 (P*V*M) or
// +960 (P*V). Record that explicit operand at the load, before another owner
// can reuse these VU lanes. Merely encountering equal matrix bytes later is
// never enough to create this authority.
constexpr unsigned handler_context=256;
struct Provenance {
    unsigned context{};
    effect_math::Mat projector{},model{},view{},projection{};
    std::optional<Binding> binding;
    bool world{},attempted{};
};
inline std::array<Provenance,handler_context+1> provenance;
inline std::uint64_t provenance_epoch{},provenance_world_epoch{};
inline const void *provenance_ram{};
inline void retire(Provenance &value) {value.context=0;value.binding.reset();value.attempted=false;}
inline void reset() {
    for(auto &value:provenance)retire(value);
    provenance_epoch=scene_source::visual_epoch;provenance_ram=ram_identity();
    provenance_world_epoch=scene_source::world_epoch.load(std::memory_order_relaxed);
}
inline unsigned thread() {
    if(kernel::in_handler())return handler_context;
    const auto id=kernel::current_thread();
    if(id<0 || unsigned(id)>=handler_context)throw std::logic_error("Invalid effect camera thread");
    return unsigned(id);
}
inline Provenance &current() {
    if(provenance_epoch!=scene_source::visual_epoch || provenance_ram!=ram_identity() ||
       provenance_world_epoch!=scene_source::world_epoch.load(std::memory_order_relaxed))reset();
    return provenance[thread()];
}
inline void discard_thread(int id) {
    if(id>=0 && unsigned(id)<handler_context)retire(provenance[unsigned(id)]);
}
inline void invalidate(Cpu &) {retire(current());}
inline effect_math::Mat load_matrix(unsigned address) {
    effect_math::Mat value;
    std::memcpy(value.data(),ram_access_range(address,64),64);return value;
}
inline void loaded(Cpu &c,unsigned context,bool world=false) {
    auto &value=current();retire(value);
    if((context&15u) || !field_camera::span(context,world?1024:272))return;
    value.context=context;value.world=world;
    std::memcpy(value.projector.data(),c.vu0.vf+20,64);
    value.model=world?effect_math::Mat{{{0x3f800000u,0,0,0},{0,0x3f800000u,0,0},
                                      {0,0,0x3f800000u,0},{0,0,0,0x3f800000u}}}:load_matrix(context+16);
    value.view=load_matrix(context+80);value.projection=load_matrix(context+144);
}
inline std::optional<Binding> bound(Cpu &,unsigned context,const effect_math::Mat &projector) {
    auto &value=current();
    if(!value.context || value.context!=context || value.projector!=projector)return {};
    // A changed source context retires the captured binding. The native draw
    // still keeps the exact loaded projector; no camera is reconstructed from
    // the new contents of a recycled context.
    if(value.view!=load_matrix(context+80) || value.projection!=load_matrix(context+144) ||
       (!value.world && value.model!=load_matrix(context+16))) {
        retire(value);return {};
    }
    if(!value.attempted){value.binding=capture(context,projector,value.model);value.attempted=true;}
    return value.binding;
}
} // namespace ps2::effect_camera
