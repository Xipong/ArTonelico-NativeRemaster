#pragma once

#include "at1_effect_math.hpp"
#include "at1_field_camera.hpp"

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
} // namespace ps2::effect_camera
