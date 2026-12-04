// Exercise the production material builder and immutable-program selection at
// the HAL boundary. The witness records driver compilation separately from
// material values, including values never present during startup.
#include <at1/hal.h>
#include "native_pc_material.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <memory>
#include <mutex>
#include <thread>
#include <chrono>
#include <cstdio>
#include <deque>
#include <map>
#include <ranges>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace pc_material=ps2::renderer::gpu::hw::pc_material;
enum class WorldPath {field,model,particle,particle_model,none};
enum class PipelineUse {Draw,Collect,Program};
constexpr At1HalStringView sv(const char *text) {return {text,AT1_HAL_STRLEN};}
bool g_native_color_state=true;
bool g_memlog{};
struct Context {At1HalDevice device{};};
struct Gpu {
    Context *ctx{};
    At1HalShaderModule render_module{},pc_dual_module{};
    At1HalPipelineLayout world_pl{},world_indirect_pl{};
    std::unordered_map<std::uint64_t,At1HalRenderPipeline> pc_pipelines;
    bool pc_dual_source=true,world_indirect=true;
} g_gpu;
void prepare_pc_dual_program() {g_gpu.pc_dual_module=reinterpret_cast<At1HalShaderModule>(2);}
namespace witness {
void need(bool value,const char *why) {if(!value)throw std::runtime_error(why);}
struct Pipeline {
    const Pipeline *program{};
    bool blend{};
    At1HalBlendFactor source{},destination{};
    At1HalBlendOperation operation{};
    At1HalColorWriteMask mask{};
    At1HalCompareFunction depth{};
    std::array<std::uint32_t,AT1_HAL_RASTER_PARAMETER_WORDS> parameters{};
};
std::deque<Pipeline> programs,materials;
std::mutex compiler;
const Pipeline &value(At1HalRenderPipeline handle){return *reinterpret_cast<const Pipeline *>(handle);}
}
namespace memlog {
struct {int rpipe{};} S;
template<class... T> void note(T...) {}
At1HalRenderPipeline new_rpipe(At1HalDevice,const At1HalRenderPipelineDescriptor *desc) {
    witness::need(desc && desc->nativeRaster && desc->fragment && desc->fragment->targetCount==1,
        "incomplete native program descriptor");
    const std::lock_guard lock(witness::compiler);
    witness::programs.emplace_back();
    return reinterpret_cast<At1HalRenderPipeline>(&witness::programs.back());
}
void del_rpipe(At1HalRenderPipeline) {}
}
extern "C" At1HalRenderPipeline at1HalDeviceCreateRenderPipeline(At1HalDevice device,const At1HalRenderPipelineDescriptor *desc) {
    return memlog::new_rpipe(device,desc);
}
extern "C" At1HalRenderPipeline at1HalCreateRasterMaterial(At1HalRenderPipeline program,
        const At1HalRasterMaterialState *state) {
    witness::need(program && state && state->colorCount==1,"incomplete native material state");
    const auto &color=state->colors[0];
    witness::Pipeline value{.program=&witness::value(program),.blend=bool(color.blend),
        .mask=color.writeMask,.depth=state->depthCompare};
    if(color.blend) {
        value.source=color.blend->color.srcFactor;value.destination=color.blend->color.dstFactor;
        value.operation=color.blend->color.operation;
    }
    std::ranges::copy(state->parameters,value.parameters.begin());
    witness::materials.push_back(value);
    return reinterpret_cast<At1HalRenderPipeline>(&witness::materials.back());
}

#include "native_pc_pipeline_production.inc"

int main() try {
    using namespace pc_material;
    using witness::need;
    Context context{};g_gpu.ctx=&context;
    g_gpu.render_module=reinterpret_cast<At1HalShaderModule>(1);
    g_gpu.world_pl=reinterpret_cast<At1HalPipelineLayout>(1);
    g_gpu.world_indirect_pl=reinterpret_cast<At1HalPipelineLayout>(2);
    prepare_native_scene_pipelines();
    compile_raster_programs();
    const auto compiled=witness::programs.size();
    need(compiled>0,"native programs must be realized at initialization");
    Material material;
    const CoveragePass alpha{Gate::passed,8,false,true,false};
    const auto path=WorldPath::model;
    const auto first=pc_pipeline_for(material,alpha,path,false,PipelineUse::Draw);
    const auto &draw=witness::value(first);
    need(!draw.blend && draw.mask==8 && draw.parameters[13]==0 && draw.parameters[14]==0,
        "raw opacity changed its shader/blend contract");
    for(unsigned source=0;source!=6;++source)for(unsigned destination=0;destination!=6;++destination)
        for(unsigned operation=0;operation!=3;++operation)for(unsigned multiply=0;multiply!=3;++multiply) {
            material.source=Factor(source);material.destination=Factor(destination);
            material.operation=Operation(operation);material.premultiply=Premultiply(multiply);
            need(pc_pipeline_for(material,alpha,path,false,PipelineUse::Draw)==first,
                "irrelevant RGB state duplicated the opacity material");
        }
    material={};auto color=alpha;color.alpha_only=false;color.color_mask=15;
    const auto opaque=pc_pipeline_for(material,color,path,false,PipelineUse::Draw);
    material.source=Factor::source_alpha;material.destination=Factor::inverse_source_alpha;
    const auto blended=pc_pipeline_for(material,color,path,false,PipelineUse::Draw);
    const auto &blend=witness::value(blended);
    need(blended!=opaque && blend.program==witness::value(opaque).program && blend.blend &&
        blend.source==At1HalBlendFactor_SrcAlpha && blend.destination==At1HalBlendFactor_OneMinusSrcAlpha &&
        blend.parameters[14]==1,"source-over must change values without compiling a program");
    material.premultiply=Premultiply::weight;
    const auto weighted=pc_pipeline_for(material,color,path,false,PipelineUse::Draw);
    need(witness::value(weighted).parameters[13]==1 && witness::value(weighted).program==blend.program,
        "premultiplication must be a value of the shared program");
    material.depth=DepthCompare::greater_equal;
    need(witness::value(pc_pipeline_for(material,alpha,path,false,PipelineUse::Draw)).depth==At1HalCompareFunction_GreaterEqual,
        "material depth comparison was lost");
    auto failed=alpha;failed.gate=Gate::failed;
    need(witness::value(pc_pipeline_for(material,failed,path,false,PipelineUse::Draw)).parameters[11]==unsigned(Gate::failed),
        "opposite coverage lost its material gate");
    const auto particle=pc_pipeline_for(material,color,WorldPath::particle,true,PipelineUse::Draw);
    need(witness::value(particle).program==blend.program && witness::value(particle).parameters[15]==2 &&
        witness::value(particle).parameters[2]==1,"World path and source replacement must be material values");
    const auto indirect=pc_pipeline_for(material,color,path,false,PipelineUse::Draw,true);
    need(witness::value(indirect).program!=blend.program,"distinct native vertex input layouts require separate programs");
    need(witness::programs.size()==compiled,"new material values compiled a Vulkan program after initialization");
    std::puts("PASS native material pipeline identity and descriptor behavior");
} catch(const std::exception &error) {std::fprintf(stderr,"FAIL %s\n",error.what());return 1;}
