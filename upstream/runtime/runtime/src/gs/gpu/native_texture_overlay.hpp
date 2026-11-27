#pragma once
// Typed native attachment views feed aliased texture resources directly. The
// address conversion chooses native samples; no packed framebuffer is written.
#include "native_memory_bridge.hpp"
#include <webgpu/webgpu.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace ps2::gs::gpu::hw {

// All mip levels share one dispatch. Level zero keeps its natural 2D grid;
// smaller levels follow in tile order with padding only at the very end.
// levels[].w is the exclusive end tile in this grid.
inline constexpr char native_mip_coordinates[] = R"WGSL(
fn mip_texel(id:vec3<u32>, pitch:u32)->vec3<u32> {
    let count=setups[61u];
    if(count==1u || id.y/8u < (levels[0].z+7u)/8u) {return vec3<u32>(id.xy,0u);}
    let tile=(id.y/8u)*pitch+id.x/8u;
    var start=levels[0].w;
    for(var level=1u;level<count;level++) {
        let desc=levels[level];
        if(tile<desc.w) {
            let columns=(desc.y+7u)/8u;
            let index=tile-start;
            let xy=vec2<u32>(index%columns,index/columns)*8u+(id.xy&vec2<u32>(7u));
            return vec3<u32>(xy,level);
        }
        start=desc.w;
    }
    return vec3<u32>(0u,0u,count);
}
)WGSL";

class NativeTextureOverlay {
    WGPUDevice device_{};
    WGPUQueue queue_{};
    WGPUBuffer forward_{},inverse_{},empty_{},dummy_levels_{};
    WGPUBindGroupLayout layout_{};
    WGPUPipelineLayout pipeline_layout_{};
    WGPUComputePipeline pipeline_{};
    NativeParameterArena<16,WGPUBufferUsage_Uniform> params_;

    static WGPUStringView text(const char *s) {return {s,std::strlen(s)};}
    static constexpr std::array<std::uint32_t,8> formats_{0,1,2,10,48,49,50,58};
    static constexpr std::array<std::uint32_t,8> tables_{0,0,4096,8192,2048,2048,12288,16384};
    WGPUBuffer buffer(std::size_t bytes,WGPUBufferUsage usage,const void *initial) {
        auto desc=WGPU_BUFFER_DESCRIPTOR_INIT;
        desc.label=text("native texture view metadata");desc.size=bytes;
        desc.usage=usage;desc.mappedAtCreation=true;
        auto value=wgpuDeviceCreateBuffer(device_,&desc);
        if(!value) throw std::runtime_error("Cannot allocate native texture view metadata");
        auto mapped=wgpuBufferGetMappedRange(value,0,bytes);
        if(!mapped) {wgpuBufferRelease(value);throw std::runtime_error("Cannot map native texture view metadata");}
        std::memcpy(mapped,initial,bytes);wgpuBufferUnmap(value);return value;
    }
    void run(WGPUComputePassEncoder pass,NativeBufferSlice setup,WGPUBuffer levels,WGPUBuffer raw,
             const native_memory::NativePlane &plane,WGPUExtent3D grid,bool palette) {
        if(!pipeline_ || !setup.buffer || !levels || !raw) throw std::runtime_error("Native texture view is not initialized");
        const auto &l=plane.layout;
        const auto format=plane.depth ? l.zpsm : l.fpsm;
        const auto found=std::find(formats_.begin(),formats_.end(),format);
        if(found==formats_.end() || !l.valid()) return;
        const auto type=std::uint32_t(found-formats_.begin());
        const auto half=(format&15u)==2u || (format&15u)==10u;
        const std::array<std::uint32_t,16> values{
            plane.depth ? l.zbp : l.fbp,l.fbw,format,half ? 64u : 32u,
            l.logical_w,l.logical_h,l.width,l.height,
            l.x_projection,std::uint32_t(plane.depth),type*4096u,std::uint32_t(palette),
            l.scale,0u,0u,0u};
        const auto excluded=plane.excluded ? plane.excluded->buffer(device_,queue_) : empty_;
        const std::array<WGPUBuffer,9> buffers{nullptr,levels,forward_,inverse_,raw,nullptr,nullptr,nullptr,excluded};
        std::array<WGPUBindGroupEntry,9> entries{};
        for(unsigned i=0;i<entries.size();++i) {
            entries[i]=WGPU_BIND_GROUP_ENTRY_INIT;entries[i].binding=i;
            if(i==6) entries[i].textureView=plane.color_view;
            else if(i==7) entries[i].textureView=plane.depth_view;
            else {entries[i].buffer=buffers[i];entries[i].size=WGPU_WHOLE_SIZE;}
        }
        setup.bind(entries[0]);
        params_.upload(device_,queue_,values).bind(entries[5]);
        auto gd=WGPU_BIND_GROUP_DESCRIPTOR_INIT;gd.layout=layout_;
        gd.entries=entries.data();gd.entryCount=entries.size();
        const auto group=wgpuDeviceCreateBindGroup(device_,&gd);
        if(!group) throw std::runtime_error("Cannot bind native aliased texture view");
        wgpuComputePassEncoderSetPipeline(pass,pipeline_);
        wgpuComputePassEncoderSetBindGroup(pass,0,group,0,nullptr);
        wgpuComputePassEncoderDispatchWorkgroups(pass,grid.width,grid.height,1);
        wgpuBindGroupRelease(group);
    }
public:
    NativeTextureOverlay()=default;
    NativeTextureOverlay(const NativeTextureOverlay &)=delete;
    NativeTextureOverlay &operator=(const NativeTextureOverlay &)=delete;
    ~NativeTextureOverlay() {reset();}
    void reset() {
        params_.reset();
        if(pipeline_) wgpuComputePipelineRelease(pipeline_);
        if(pipeline_layout_) wgpuPipelineLayoutRelease(pipeline_layout_);
        if(layout_) wgpuBindGroupLayoutRelease(layout_);
        if(forward_) wgpuBufferRelease(forward_);
        if(inverse_) wgpuBufferRelease(inverse_);
        if(empty_) wgpuBufferRelease(empty_);
        if(dummy_levels_) wgpuBufferRelease(dummy_levels_);
        if(queue_) wgpuQueueRelease(queue_);
        pipeline_=nullptr;pipeline_layout_=nullptr;layout_=nullptr;
        forward_=inverse_=empty_=dummy_levels_=nullptr;queue_=nullptr;device_=nullptr;
    }
    bool init(WGPUDevice device,std::span<const std::uint32_t> forward_tables) {
        if(device_==device && pipeline_) return true;
        reset();device_=device;queue_=wgpuDeviceGetQueue(device);
        if(forward_tables.size()<20480) return false;
        std::vector<std::uint32_t> inverse(formats_.size()*4096,~0u);
        for(unsigned type=0;type<formats_.size();++type) {
            const bool half=(formats_[type]&15u)==2u || (formats_[type]&15u)==10u;
            const auto rows=half ? 64u : 32u;
            for(unsigned y=0;y<rows;++y) for(unsigned x=0;x<64;++x) {
                const auto byte=forward_tables[tables_[type]+y*64+x];
                if(byte>=8192 || (byte&1u)) throw std::runtime_error("Invalid native attachment address table");
                const auto at=type*4096u+(byte>>1u);
                inverse[at]=x|(y<<16u);
                if(!half) inverse[at+1]=inverse[at];
            }
        }
        forward_=buffer(forward_tables.size_bytes(),WGPUBufferUsage_Storage,forward_tables.data());
        inverse_=buffer(inverse.size()*sizeof(std::uint32_t),WGPUBufferUsage_Storage,inverse.data());
        const std::array<std::uint32_t,512> empty{};
        empty_=buffer(sizeof(empty),WGPUBufferUsage_Storage,empty.data());
        const std::array<std::uint32_t,32> dummy{};
        dummy_levels_=buffer(sizeof(dummy),WGPUBufferUsage_Storage,dummy.data());
        std::array<WGPUBindGroupLayoutEntry,9> entries{};
        for(unsigned i=0;i<entries.size();++i) {
            entries[i]=WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;entries[i].binding=i;
            entries[i].visibility=WGPUShaderStage_Compute;
            if(i==6 || i==7) {
                entries[i].texture.sampleType=i==6 ? WGPUTextureSampleType_UnfilterableFloat : WGPUTextureSampleType_Uint;
                entries[i].texture.viewDimension=WGPUTextureViewDimension_2D;
            } else entries[i].buffer.type=i==4 ? WGPUBufferBindingType_Storage :
                i==5 ? WGPUBufferBindingType_Uniform : WGPUBufferBindingType_ReadOnlyStorage;
        }
        auto ld=WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        ld.entries=entries.data();ld.entryCount=entries.size();layout_=wgpuDeviceCreateBindGroupLayout(device,&ld);
        auto pd=WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;pd.bindGroupLayoutCount=1;pd.bindGroupLayouts=&layout_;
        pipeline_layout_=wgpuDeviceCreatePipelineLayout(device,&pd);
        auto code=WGPU_SHADER_SOURCE_WGSL_INIT;code.code=text(shader());
        auto md=WGPU_SHADER_MODULE_DESCRIPTOR_INIT;md.nextInChain=&code.chain;
        const auto module=wgpuDeviceCreateShaderModule(device,&md);
        auto cd=WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;cd.layout=pipeline_layout_;
        cd.compute.module=module;cd.compute.entryPoint=text("overlay_native_texture");
        pipeline_=wgpuDeviceCreateComputePipeline(device,&cd);wgpuShaderModuleRelease(module);
        return pipeline_!=nullptr;
    }
    void overlay(WGPUComputePassEncoder pass,NativeBufferSlice setup64,WGPUBuffer levels,WGPUBuffer raw_pixels,
                 const native_memory::NativePlane &plane,WGPUExtent3D grid) {
        run(pass,setup64,levels,raw_pixels,plane,grid,false);
    }
    void overlay_palette(WGPUComputePassEncoder pass,NativeBufferSlice setup64,WGPUBuffer raw_palette,
                         const native_memory::NativePlane &plane) {
        run(pass,setup64,dummy_levels_,raw_palette,plane,{4,1,1},true);
    }
    static const char *shader() {
        static const std::string source=std::string{R"AT1_OVERLAY(
// Conversion between a physical texture view and typed native attachments.
@group(0) @binding(0) var<storage,read> setups:array<u32>;
@group(0) @binding(1) var<storage,read> levels:array<vec4<u32>>;
@group(0) @binding(2) var<storage,read> forward_table:array<u32>;
@group(0) @binding(3) var<storage,read> inverse_table:array<u32>;
@group(0) @binding(4) var<storage,read_write> raw_pixels:array<u32>;
struct Params { v:array<vec4<u32>,4>, }
@group(0) @binding(5) var<uniform> params:Params;
@group(0) @binding(6) var native_color:texture_2d<f32>;
@group(0) @binding(7) var native_depth:texture_2d<u32>;
@group(0) @binding(8) var<storage,read> coverage:array<u32>;
fn p(i:u32)->u32 {return params.v[i/4u][i%4u];}
struct Address {word:u32,shift:u32,mask:u32,}
fn source_address(x:u32,y:u32,level:u32)->Address {
    let bits=setups[28u];let pws=bits&15u;let phs=(bits>>4u)&15u;
    var base=setups[25u];var row=setups[26u];
    if(level!=0u) {
        let mip=setups[52u+level];base=(mip&0x3fffu)*256u;
        row=max(1u,(((mip>>14u)&63u)*64u)>>pws);
    }
    let n=forward_table[setups[27u]+((y&((1u<<phs)-1u))<<pws)+(x&((1u<<pws)-1u))];
    let nibble=(bits>>10u)&1u;
    let byte=base+(x>>pws)*8192u+(y>>phs)*row*8192u+(n>>nibble);
    let shift=(bits>>11u)+(byte&((bits>>8u)&3u))*8u+(n&nibble)*4u;
    return Address((byte&0x3fffffu)>>2u,shift,setups[29u]);
}
fn palette_address(entry:u32)->Address {
    var x=entry&7u;var y=(entry&15u)>>3u;
    let format=setups[14u];
    if(format==0x13u || format==0x1bu) {
        let shuffled=(entry&~0x18u)|((entry&8u)<<1u)|((entry&16u)>>1u);
        x=shuffled&15u;y=shuffled>>4u;
    }
    let byte=setups[44u]*256u+forward_table[y*64u+x];
    return Address((byte&0x3fffffu)>>2u,0u,0xffffffffu);
}
fn native_raw(cell:vec2<u32>)->u32 {
    let logical=vec2<f32>(f32(p(4u)),f32(p(5u)));
    // Aliased views use the source grid's first sample, matching source
    // upload semantics. Compatible views sample native charts directly.
    var position=vec2<f32>(cell)+vec2<f32>(0.5/f32(max(p(12u),1u)));
    let projection=p(8u);
    if(projection!=0u) {
        let xs=select(bitcast<f32>(projection),0.75,projection==1u);
        position.x=xs*position.x+0.5*(1.0-xs)*logical.x;
    }
    let extent=vec2<u32>(p(6u),p(7u));
    let pixel=vec2<i32>(min(vec2<u32>(position*vec2<f32>(extent)/logical),extent-vec2<u32>(1u)));
    if(p(9u)!=0u) {return textureLoad(native_depth,pixel,0).r;}
    let rgba=vec4<u32>(round(textureLoad(native_color,pixel,0)*255.0));
    let format=p(2u)&15u;
    if(format==2u || format==10u) {
        return (rgba.r>>3u)|((rgba.g>>3u)<<5u)|((rgba.b>>3u)<<10u)|((rgba.a>>7u)<<15u);
    }
    return rgba.r|(rgba.g<<8u)|(rgba.b<<16u)|(rgba.a<<24u);
}
fn replace_native(address:Address,original:u32)->u32 {
    let relative=(address.word*4u-p(0u)*256u)&0x3fffffu;
    let page=relative/8192u;let lane=(relative%8192u)/2u;
    let stride=max(p(1u),1u);
    let page_cell=vec2<u32>((page%stride)*64u,(page/stride)*p(3u));
    let format=p(2u)&15u;
    let half=format==2u || format==10u;
    var value=(original&address.mask)<<address.shift;
    let requested=(address.mask<<address.shift)&~covered_word(address.word);
    if(requested==0u) {return original&address.mask;}
    for(var part=0u;part<2u;part++) {
        if(part==1u && !half) {break;}
        var mask=select(0xffffffffu,0xffffffu,format==1u);
        if(half) {mask=65535u<<(part*16u);}
        let changed=mask&requested;
        if(changed==0u) {continue;}
        let xy=inverse_table[p(10u)+lane+part];
        if(xy==0xffffffffu) {continue;}
        let cell=page_cell+vec2<u32>(xy&65535u,xy>>16u);
        if(cell.x>=p(4u) || cell.y>=p(5u)) {continue;}
        var source=native_raw(cell);
        if(half) {source=(source&65535u)<<(part*16u);}
        value=(value&~changed)|(source&changed);
    }
    return (value>>address.shift)&address.mask;
}
)AT1_OVERLAY"} + native_memory::coverage_lookup + native_mip_coordinates + R"AT1_OVERLAY(
@compute @workgroup_size(8,8,1)
fn overlay_native_texture(@builtin(global_invocation_id) invocation:vec3<u32>,@builtin(num_workgroups) groups:vec3<u32>) {
    if(p(11u)!=0u) {
        // Each 8x8 tile covers 64 consecutive palette entries.
        let entry=(invocation.x/8u)*64u+invocation.y*8u+(invocation.x&7u);
        raw_pixels[entry]=replace_native(palette_address(entry),raw_pixels[entry]);return;
    }
    let id=mip_texel(invocation,groups.x);
    if(id.z>=setups[61u]) {return;}
    let l=levels[id.z];if(id.x>=l.y || id.y>=l.z) {return;}
    let at=l.x+id.y*l.y+id.x;
    raw_pixels[at]=replace_native(source_address(id.x,id.y,id.z),raw_pixels[at]);
}
)AT1_OVERLAY";
        return source.c_str();
    }
};

} // namespace ps2::gs::gpu::hw
