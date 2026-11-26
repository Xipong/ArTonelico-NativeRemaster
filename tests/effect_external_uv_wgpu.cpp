#include "effect_external_uv_wgpu.hpp"

#include <webgpu/wgpu.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <string_view>

namespace external_uv {
namespace {

constexpr WGPUStringView name(std::string_view text) { return {text.data(),text.size()}; }
constexpr std::string_view shader=R"(
struct VertexOut {
    @builtin(position) position: vec4f,
    @location(0) uv: vec2f,
    @location(1) @interpolate(flat) rectangle: vec4u,
}
@group(0) @binding(0) var<storage, read_write> coordinates: array<vec2f>;
@vertex fn vertex(@location(0) xy: vec2f, @location(1) uv: vec2f,
                  @location(2) rectangle: vec4u) -> VertexOut {
    return VertexOut(vec4f(xy, 0.0, 1.0), uv, rectangle);
}
@fragment fn fragment(in: VertexOut) -> @location(0) vec4f {
    let p = vec2u(in.position.xy) - in.rectangle.yz;
    let index = in.rectangle.x + p.y * in.rectangle.w + p.x;
    coordinates[index] = in.uv * 4096.0;
    return vec4f(0.0);
}
)";

struct PackedVertex {
    float x,y,u,v;
    std::uint32_t base,left,top,stride;
};

class Device {
    WGPUInstance instance{};
    WGPUAdapter adapter{};
    WGPUDevice device{};
    WGPUQueue queue{};
    WGPUBindGroupLayout bindings{};
    WGPURenderPipeline pipeline{};
    std::atomic_uint errors{};

public:
    Device() {
        instance=wgpuCreateInstance(nullptr);assert(instance);
        auto options=WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
        options.backendType=WGPUBackendType_Vulkan;
        auto acb=WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
        acb.mode=WGPUCallbackMode_AllowProcessEvents;acb.userdata1=&adapter;
        acb.callback=[](WGPURequestAdapterStatus status,WGPUAdapter value,WGPUStringView,void *p,void*) {
            assert(status==WGPURequestAdapterStatus_Success);
            *static_cast<WGPUAdapter*>(p)=value;
        };
        wgpuInstanceRequestAdapter(instance,&options,acb);
        while (!adapter) wgpuInstanceProcessEvents(instance);
        auto desc=WGPU_DEVICE_DESCRIPTOR_INIT;
        desc.uncapturedErrorCallbackInfo.userdata1=&errors;
        desc.uncapturedErrorCallbackInfo.callback=[](WGPUDevice const*,WGPUErrorType,WGPUStringView message,void *p,void*) {
            ++*static_cast<std::atomic_uint*>(p);
            std::cerr<<"source UV raster: "<<std::string_view(message.data,message.length)<<'\n';
        };
        auto dcb=WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
        dcb.mode=WGPUCallbackMode_AllowProcessEvents;dcb.userdata1=&device;
        dcb.callback=[](WGPURequestDeviceStatus status,WGPUDevice value,WGPUStringView,void *p,void*) {
            assert(status==WGPURequestDeviceStatus_Success);
            *static_cast<WGPUDevice*>(p)=value;
        };
        wgpuAdapterRequestDevice(adapter,&desc,dcb);
        while (!device) wgpuInstanceProcessEvents(instance);
        queue=wgpuDeviceGetQueue(device);assert(queue);

        auto entry=WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        entry.binding=0;entry.visibility=WGPUShaderStage_Fragment;
        entry.buffer.type=WGPUBufferBindingType_Storage;
        entry.buffer.minBindingSize=sizeof(std::array<float,2>);
        auto layout_desc=WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
        layout_desc.entryCount=1;layout_desc.entries=&entry;
        bindings=wgpuDeviceCreateBindGroupLayout(device,&layout_desc);assert(bindings);
        auto pipeline_layout_desc=WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
        pipeline_layout_desc.bindGroupLayoutCount=1;pipeline_layout_desc.bindGroupLayouts=&bindings;
        const auto layout=wgpuDeviceCreatePipelineLayout(device,&pipeline_layout_desc);assert(layout);
        auto wgsl=WGPU_SHADER_SOURCE_WGSL_INIT;wgsl.code=name(shader);
        auto module_desc=WGPU_SHADER_MODULE_DESCRIPTOR_INIT;module_desc.nextInChain=&wgsl.chain;
        const auto module=wgpuDeviceCreateShaderModule(device,&module_desc);assert(module);

        WGPUVertexAttribute attributes[]{WGPU_VERTEX_ATTRIBUTE_INIT,WGPU_VERTEX_ATTRIBUTE_INIT,WGPU_VERTEX_ATTRIBUTE_INIT};
        attributes[0].format=WGPUVertexFormat_Float32x2;attributes[0].offset=offsetof(PackedVertex,x);attributes[0].shaderLocation=0;
        attributes[1].format=WGPUVertexFormat_Float32x2;attributes[1].offset=offsetof(PackedVertex,u);attributes[1].shaderLocation=1;
        attributes[2].format=WGPUVertexFormat_Uint32x4;attributes[2].offset=offsetof(PackedVertex,base);attributes[2].shaderLocation=2;
        auto vertices=WGPU_VERTEX_BUFFER_LAYOUT_INIT;
        vertices.arrayStride=sizeof(PackedVertex);vertices.stepMode=WGPUVertexStepMode_Vertex;
        vertices.attributeCount=3;vertices.attributes=attributes;
        auto color=WGPU_COLOR_TARGET_STATE_INIT;
        color.format=WGPUTextureFormat_RGBA8Unorm;color.writeMask=WGPUColorWriteMask_None;
        auto fragment=WGPU_FRAGMENT_STATE_INIT;
        fragment.module=module;fragment.entryPoint=name("fragment");fragment.targetCount=1;fragment.targets=&color;
        auto pipeline_desc=WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        pipeline_desc.layout=layout;pipeline_desc.vertex.module=module;pipeline_desc.vertex.entryPoint=name("vertex");
        pipeline_desc.vertex.bufferCount=1;pipeline_desc.vertex.buffers=&vertices;
        pipeline_desc.primitive.topology=WGPUPrimitiveTopology_TriangleList;
        pipeline_desc.primitive.cullMode=WGPUCullMode_None;pipeline_desc.fragment=&fragment;
        pipeline=wgpuDeviceCreateRenderPipeline(device,&pipeline_desc);assert(pipeline && !errors);
        wgpuShaderModuleRelease(module);wgpuPipelineLayoutRelease(layout);
    }

    ~Device() {
        wgpuRenderPipelineRelease(pipeline);wgpuBindGroupLayoutRelease(bindings);
        wgpuQueueRelease(queue);wgpuDeviceRelease(device);
        wgpuAdapterRelease(adapter);wgpuInstanceRelease(instance);
    }

    std::vector<Raster> rasterize(std::span<const Primitive> primitives) {
        std::vector<Raster> result(primitives.size());
        std::vector<PackedVertex> vertices;
        std::vector<std::array<float,2>> initial;
        unsigned width=1,height=1;
        const auto nan=std::numeric_limits<float>::quiet_NaN();
        for (std::size_t i=0;i<primitives.size();++i) {
            const auto &p=primitives[i];
            assert((p.count==3 || p.count==6) && p.width && p.height && p.width<=4096 && p.height<=4096);
            double left=p.width,right=0,top=p.height,bottom=0;
            for (unsigned j=0;j<p.count;++j) {
                const auto &v=p.vertices[j];
                assert(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.u) && std::isfinite(v.v));
                const auto x=(double(v.x)+1)*p.width/2,y=(1-double(v.y))*p.height/2;
                left=std::min(left,x);right=std::max(right,x);top=std::min(top,y);bottom=std::max(bottom,y);
            }
            auto &r=result[i];
            r.left=unsigned(std::clamp(std::floor(left)-1,0.,double(p.width)));
            r.top=unsigned(std::clamp(std::floor(top)-1,0.,double(p.height)));
            r.width=unsigned(std::clamp(std::ceil(right)+1,0.,double(p.width)))-r.left;
            r.height=unsigned(std::clamp(std::ceil(bottom)+1,0.,double(p.height)))-r.top;
            const auto base=initial.size();
            initial.resize(base+std::size_t(r.width)*r.height,{nan,nan});
            assert(initial.size()<=std::numeric_limits<std::uint32_t>::max());
            for (unsigned j=0;j<p.count;++j) {
                const auto &v=p.vertices[j];
                vertices.push_back({v.x,v.y,v.u,v.v,std::uint32_t(base),r.left,r.top,r.width});
            }
            width=std::max(width,p.width);height=std::max(height,p.height);
        }
        if (initial.empty()) return result;
        const auto size=initial.size()*sizeof(initial[0]);
        auto limits=WGPU_LIMITS_INIT;assert(wgpuDeviceGetLimits(device,&limits)==WGPUStatus_Success);
        assert(size<=limits.maxStorageBufferBindingSize && size<=limits.maxBufferSize);

        auto bd=WGPU_BUFFER_DESCRIPTOR_INIT;
        bd.size=size;bd.usage=WGPUBufferUsage_Storage|WGPUBufferUsage_CopySrc|WGPUBufferUsage_CopyDst;
        const auto storage=wgpuDeviceCreateBuffer(device,&bd);assert(storage);
        wgpuQueueWriteBuffer(queue,storage,0,initial.data(),size);
        bd.size=vertices.size()*sizeof(vertices[0]);bd.usage=WGPUBufferUsage_Vertex|WGPUBufferUsage_CopyDst;
        const auto vertex_buffer=wgpuDeviceCreateBuffer(device,&bd);assert(vertex_buffer);
        wgpuQueueWriteBuffer(queue,vertex_buffer,0,vertices.data(),bd.size);
        bd.size=size;bd.usage=WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead;
        const auto readback=wgpuDeviceCreateBuffer(device,&bd);assert(readback);
        auto bind_entry=WGPU_BIND_GROUP_ENTRY_INIT;
        bind_entry.binding=0;bind_entry.buffer=storage;bind_entry.size=size;
        auto bind_desc=WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        bind_desc.layout=bindings;bind_desc.entryCount=1;bind_desc.entries=&bind_entry;
        const auto group=wgpuDeviceCreateBindGroup(device,&bind_desc);assert(group);
        auto td=WGPU_TEXTURE_DESCRIPTOR_INIT;
        td.size={width,height,1};td.format=WGPUTextureFormat_RGBA8Unorm;td.usage=WGPUTextureUsage_RenderAttachment;
        const auto target=wgpuDeviceCreateTexture(device,&td);assert(target);
        const auto view=wgpuTextureCreateView(target,nullptr);assert(view);
        auto attachment=WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        attachment.view=view;attachment.loadOp=WGPULoadOp_Clear;attachment.storeOp=WGPUStoreOp_Discard;
        auto pass_desc=WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        pass_desc.colorAttachmentCount=1;pass_desc.colorAttachments=&attachment;
        const auto encoder=wgpuDeviceCreateCommandEncoder(device,nullptr);assert(encoder);
        const auto pass=wgpuCommandEncoderBeginRenderPass(encoder,&pass_desc);assert(pass);
        wgpuRenderPassEncoderSetPipeline(pass,pipeline);
        wgpuRenderPassEncoderSetBindGroup(pass,0,group,0,nullptr);
        wgpuRenderPassEncoderSetVertexBuffer(pass,0,vertex_buffer,0,vertices.size()*sizeof(vertices[0]));
        unsigned first=0;
        for (std::size_t i=0;i<primitives.size();++i) {
            const auto &p=primitives[i];const auto &r=result[i];
            if (r.width && r.height) {
                wgpuRenderPassEncoderSetViewport(pass,0,0,float(p.width),float(p.height),0,1);
                wgpuRenderPassEncoderSetScissorRect(pass,0,0,p.width,p.height);
                wgpuRenderPassEncoderDraw(pass,p.count,1,first,0);
            }
            first+=p.count;
        }
        wgpuRenderPassEncoderEnd(pass);wgpuRenderPassEncoderRelease(pass);
        wgpuCommandEncoderCopyBufferToBuffer(encoder,storage,0,readback,0,size);
        const auto commands=wgpuCommandEncoderFinish(encoder,nullptr);assert(commands);
        wgpuQueueSubmit(queue,1,&commands);
        std::atomic_int mapped{};
        auto callback=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        callback.mode=WGPUCallbackMode_AllowSpontaneous;callback.userdata1=&mapped;
        callback.callback=[](WGPUMapAsyncStatus status,WGPUStringView,void *p,void*) {
            *static_cast<std::atomic_int*>(p)=status==WGPUMapAsyncStatus_Success ? 1 : -1;
        };
        wgpuBufferMapAsync(readback,WGPUMapMode_Read,0,size,callback);
        while (!mapped.load()) wgpuDevicePoll(device,true,nullptr);
        assert(mapped.load()==1 && !errors);
        const auto *data=static_cast<const std::array<float,2>*>(wgpuBufferGetConstMappedRange(readback,0,size));assert(data);
        std::size_t base=0;
        for (auto &r:result) {
            const auto count=std::size_t(r.width)*r.height;
            r.uv.assign(data+base,data+base+count);base+=count;
        }
        assert(base==initial.size());
        wgpuBufferUnmap(readback);
        wgpuCommandBufferRelease(commands);wgpuCommandEncoderRelease(encoder);
        wgpuTextureViewRelease(view);wgpuTextureRelease(target);wgpuBindGroupRelease(group);
        wgpuBufferRelease(readback);wgpuBufferRelease(vertex_buffer);wgpuBufferRelease(storage);
        return result;
    }
};
} // namespace

std::vector<Raster> rasterize(std::span<const Primitive> primitives) {
    static Device device;
    return device.rasterize(primitives);
}

} // namespace external_uv
