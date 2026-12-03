// The production material cache and descriptor builder run against a recording
// HAL. The witness below observes driver requests and returned pipeline handles.
#include <at1/hal.h>
#include "native_pc_material.hpp"
#include <array>
#include <chrono>
#include <cstdio>
#include <deque>
#include <map>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace pc_material=ps2::renderer::gpu::hw::pc_material;
enum class WorldPath {field,model,particle,particle_model,none};
constexpr auto world_path_count=static_cast<unsigned>(WorldPath::none);
enum class PipelineUse {Draw,Startup,StartupBatch,Cached};
constexpr std::array pipeline_path_names{"field","model","particle","particle_model","screen"};
constexpr At1HalStringView sv(const char *text) {return {text,AT1_HAL_STRLEN};}
namespace tail_trace {
using Clock=std::chrono::steady_clock;
inline std::uint64_t source_frame=97;
bool includes(std::uint64_t) {return false;}
template<class... T> void event(T...) {}
}
namespace hitch_history {struct Scope {template<class... T> Scope(T...) {}};}
bool trace_pipeline_miss(bool=false) {return false;}
struct Context {At1HalDevice device{};bool indirect_vertex_index_is_local{};};
struct Gpu {
    Context *ctx{};
    At1HalShaderModule render_module{};
    At1HalPipelineLayout world_pl{},world_indirect_pl{};
    std::unordered_map<std::uint64_t,At1HalRenderPipeline> pc_pipelines;
    bool pc_dual_source=true,world_indirect=true;
} g_gpu;
At1HalShaderModule pc_dual_module() {return reinterpret_cast<At1HalShaderModule>(2);}
bool qmap_raster_depth_qa() {return false;}

namespace witness {
void need(bool value,const char *why) {if(!value)throw std::runtime_error(why);}
struct Pipeline {
    bool blend{};
    At1HalBlendFactor source{},destination{};
    At1HalBlendOperation operation{};
    At1HalColorWriteMask mask{};
    At1HalCompareFunction depth{};
    std::map<std::string,double> constants;
};
std::deque<Pipeline> pipelines;
}
namespace memlog {
At1HalRenderPipeline new_rpipe(At1HalDevice,const At1HalRenderPipelineDescriptor *desc) {
    witness::need(desc && desc->fragment && desc->fragment->targetCount==1,"incomplete material descriptor");
    const auto &fragment=*desc->fragment;
    const auto &color=fragment.targets[0];
    witness::Pipeline pipeline{.blend=bool(color.blend),.mask=color.writeMask,
        .depth=desc->depthStencil->depthCompare};
    if(color.blend) {
        pipeline.source=color.blend->color.srcFactor;
        pipeline.destination=color.blend->color.dstFactor;
        pipeline.operation=color.blend->color.operation;
    }
    for(unsigned i=0;i<fragment.constantCount;++i) {
        const auto &entry=fragment.constants[i];
        pipeline.constants[entry.key.data]=entry.value;
    }
    witness::pipelines.push_back(std::move(pipeline));
    return reinterpret_cast<At1HalRenderPipeline>(&witness::pipelines.back());
}
}

#include "native_pc_pipeline_production.inc"

int main() {
    using namespace pc_material;
    using witness::need;
    try {
        Context context{};g_gpu.ctx=&context;
        g_gpu.render_module=reinterpret_cast<At1HalShaderModule>(1);
        Material material{};
        const CoveragePass alpha{Gate::passed,8,false,true,false};
        const auto path=WorldPath::model;
        const auto first=pc_pipeline_for(material,alpha,path,false,PipelineUse::Draw);
        const auto &draw=*reinterpret_cast<const witness::Pipeline *>(first);
        need(!draw.blend && draw.mask==8 && draw.constants.at("PC_PREMULTIPLY")==0 &&
             draw.constants.at("PC_FACTOR_ALPHA")==0,"raw opacity pass changed its shader/blend contract");
        const auto prepared=witness::pipelines.size();
        for(unsigned source=0;source!=6;++source)for(unsigned destination=0;destination!=6;++destination)
            for(unsigned operation=0;operation!=3;++operation)for(unsigned multiply=0;multiply!=3;++multiply) {
                material.source=Factor(source);material.destination=Factor(destination);
                material.operation=Operation(operation);material.premultiply=Premultiply(multiply);
                need(pc_pipeline_for(material,alpha,path,false,PipelineUse::Draw)==first,
                     "an RGB-only material change recompiled the identical opacity pipeline");
            }
        need(witness::pipelines.size()==prepared,"opacity-only changes reached pipeline creation");

        material={};
        auto color=alpha;color.alpha_only=false;color.color_mask=15;
        const auto opaque=pc_pipeline_for(material,color,path,false,PipelineUse::Draw);
        material.source=Factor::source_alpha;material.destination=Factor::inverse_source_alpha;
        const auto blended=pc_pipeline_for(material,color,path,false,PipelineUse::Draw);
        need(blended!=opaque,"real RGB blending was merged with opaque rendering");
        const auto &blend=*reinterpret_cast<const witness::Pipeline *>(blended);
        need(blend.blend && blend.source==At1HalBlendFactor_SrcAlpha &&
             blend.destination==At1HalBlendFactor_OneMinusSrcAlpha &&
             blend.constants.at("PC_FACTOR_ALPHA")==1,"source-over descriptor lost its weighting");
        material.premultiply=Premultiply::weight;
        need(pc_pipeline_for(material,color,path,false,PipelineUse::Draw)!=blended,
             "RGB premultiplication variant was merged with an incompatible shader");
        material={};material.depth=DepthCompare::greater_equal;
        need(pc_pipeline_for(material,alpha,path,false,PipelineUse::Draw)!=first,
             "depth comparison was removed from the opacity pipeline key");
        material={};auto failed=alpha;failed.gate=Gate::failed;
        need(pc_pipeline_for(material,failed,path,false,PipelineUse::Draw)!=first,
             "opposite coverage outcomes shared a pipeline");
        need(pc_pipeline_for(material,alpha,WorldPath::particle,false,PipelineUse::Draw)!=first,
             "different vertex programs shared a pipeline");
        need(pc_pipeline_for(material,alpha,path,true,PipelineUse::Draw)!=first,
             "replacement and source sampling shared a pipeline");
        need(pc_pipeline_for(material,alpha,path,false,PipelineUse::Draw,true)!=first,
             "direct and indirect vertex inputs shared a pipeline");

        prepare_native_scene_pipelines();
        auto prepared_families=witness::pipelines.size();
        // These are normal recorded material programs used with actor and
        // particle-model geometry, independent of the warmup implementation.
        for(const auto model_path:{WorldPath::model,WorldPath::particle_model}) {
            for(const auto key:observed_pc_pipelines) {
                const auto actor=(key&~(7ull<<24))|(std::uint64_t(model_path)<<24);
                need(warm_pc_pipeline(actor),"actor material program was not available");
                need(warm_pc_pipeline(actor&~(1ull<<27)),"direct actor material was not available");
            }
        }
        need(witness::pipelines.size()==prepared_families,
             "first actor/particle-model material required synchronous compilation");
        prepare_native_scene_pipelines();
        need(witness::pipelines.size()==prepared_families,"repeated startup preparation rebuilt retained PSOs");
        g_gpu.pc_pipelines.clear();g_gpu.world_indirect=false;
        prepare_native_scene_pipelines();prepared_families=witness::pipelines.size();
        for(const auto key:observed_pc_pipelines)
            need(warm_pc_pipeline((key&~((7ull<<24)|(1ull<<27)))|(1ull<<24)),
                 "a direct-only device lost an actor material template");
        need(witness::pipelines.size()==prepared_families,
             "a direct-only device compiled the first actor material during drawing");
        std::puts("PASS native material pipeline identity and descriptor behavior");
    } catch(const std::exception &error) {
        std::fprintf(stderr,"FAIL %s\n",error.what());return 1;
    }
}
