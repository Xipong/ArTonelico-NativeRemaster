#include "at1_hip_scene.hpp"
#include <cassert>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
}

namespace {
using namespace ps2;
constexpr unsigned common=0x120000, record=0x130000, alternate=0x140000;
template<class T> bool identical(const T &left,const T &right) {
    static_assert(std::is_trivially_copyable_v<T>);
    return std::memcmp(&left,&right,sizeof(T))==0;
}
void equal_parameters(const scene_source::WorldModelState &left,
                      const scene_source::WorldModelState &right) {
    assert(left.program==right.program && left.uv==right.uv);
    assert(identical(left.camera,right.camera) && identical(left.normal,right.normal));
    assert(identical(left.eye,right.eye) && identical(left.fog,right.fog));
    assert(identical(left.clip,right.clip) && identical(left.color,right.color));
    assert(identical(left.coefficients,right.coefficients));
    assert(identical(left.lights,right.lights) && identical(left.light_color,right.light_color));
    assert(identical(left.blend,right.blend));
}
void put(unsigned at,std::uint32_t value) {std::memcpy(g_ram+at,&value,4);}
}

int main() {
    hip_scene::binding.program=hip_scene::programs[5];
    hip_scene::binding.common=common;
    hip_scene::binding.blend_known=true;
    for(unsigned i=0;i<832/4;++i)put(common+4*i,0x3f800000u+i);
    for(unsigned i=0;i<16;++i)put(record+80+4*i,0x3f000000u+i);
    put(common,0x80000000u); // retain negative zero
    put(common+128,0x7fc12345u); // retain a NaN payload; no float-equality cache
    put(alternate,0x7fc54321u);
    put(alternate+4,0x80000000u);
    const std::array<unsigned,4> coefficients{common+128,common+144,common+160,common+176};
    auto expected=hip_scene::model_state(record,coefficients);
    auto uv=std::make_shared<scene_source::WorldUvValue>();
    expected.uv=uv;
    hip_scene::InstanceParameters instance(record);
    const auto first=instance.get(coefficients,uv);
    equal_parameters(*first,expected);
    for(unsigned mesh=0;mesh<1024;++mesh)assert(instance.get(coefficients,uv)==first);

    auto other_coefficients=coefficients;other_coefficients[2]=alternate;
    auto expected_other=hip_scene::model_state(record,other_coefficients);expected_other.uv=uv;
    const auto other=instance.get(other_coefficients,uv);
    assert(other!=first);
    equal_parameters(*other,expected_other);
    equal_parameters(*first,expected);
    auto next_uv=std::make_shared<scene_source::WorldUvValue>();
    expected_other.uv=next_uv;
    const auto new_uv=instance.get(other_coefficients,next_uv);
    assert(new_uv!=other && new_uv->uv==next_uv && other->uv==uv);
    equal_parameters(*new_uv,expected_other);
    assert(instance.get(other_coefficients,next_uv)==new_uv);

    // The next source instance must read the current bytes even when every
    // source address and UV lease is unchanged. Prior queued snapshots survive.
    put(common+128,0x7fc98765u);put(record+80,0x80000000u);
    hip_scene::binding.blend_values[2][3][1]=17.f;
    hip_scene::InstanceParameters next_instance(record);
    auto expected_next=hip_scene::model_state(record,coefficients);expected_next.uv=uv;
    const auto next=next_instance.get(coefficients,uv);
    assert(next!=first);
    equal_parameters(*next,expected_next);
    equal_parameters(*first,expected);

    // Missing weighted-pose state must still refuse publication at its first
    // consumer. Sharing cannot invent an initialized blend from another model.
    hip_scene::binding.blend_known=false;
    hip_scene::InstanceParameters unknown(record);
    bool refused=false;
    try {(void)unknown.get(coefficients,{});}catch(const std::runtime_error &) {refused=true;}
    assert(refused);
}
