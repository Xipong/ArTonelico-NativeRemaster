// Readbacks exercise the exact C entrypoints used by PLAYER, linked only to HAL.
#include <webgpu/wgpu.h>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" std::uint32_t at1HalAbiVersion();
namespace {
constexpr unsigned width=8,height=4,pitch=256;
using Pixel=std::array<std::uint8_t,4>;
WGPUStringView text(const char *value){return {value,std::strlen(value)};}
WGPUDevice device{};
WGPUQueue queue{};
unsigned errors{};

WGPUBuffer buffer(std::uint64_t size,WGPUBufferUsage usage,const void *data=nullptr){
    auto d=WGPU_BUFFER_DESCRIPTOR_INIT;
    d.size=size;d.usage=usage;d.mappedAtCreation=data!=nullptr;
    auto result=wgpuDeviceCreateBuffer(device,&d);assert(result);
    if(data){auto out=wgpuBufferGetMappedRange(result,0,size);assert(out);std::memcpy(out,data,size);wgpuBufferUnmap(result);}
    return result;
}
WGPUTexture texture(WGPUTextureFormat format,WGPUTextureUsage usage){
    auto d=WGPU_TEXTURE_DESCRIPTOR_INIT;d.size={width,height,1};d.format=format;d.usage=usage;
    auto result=wgpuDeviceCreateTexture(device,&d);assert(result);return result;
}
WGPUShaderModule shader(bool dual){
    const char *common=R"(
@group(0) @binding(3) var<uniform> tint:vec4f;
@group(0) @binding(0) var<storage,read_write> unrelated:array<u32>;
@compute @workgroup_size(1) fn unused_copy(){unrelated[0]=123u;}
struct Vertex { @builtin(position) position:vec4f,@location(0) @interpolate(flat) valid:u32 };
@vertex fn vs(@location(0) position:vec2f,@builtin(vertex_index) index:u32,@builtin(instance_index) instance:u32)->Vertex{
  var out:Vertex;out.position=vec4f(position,0.5,1.0);
  out.valid=select(0u,1u,index>=3u&&instance==5u);return out;
}
)";
    const char *plain=R"(
@fragment fn fs(in:Vertex)->@location(0) vec4f{return select(vec4f(0.0),tint,in.valid!=0u);}
)";
    const char *secondary=R"(
struct Colors{@location(0) @blend_src(0) color:vec4f,@location(0) @blend_src(1) weight:vec4f};
@fragment fn fs(in:Vertex)->Colors{
 var out:Colors;out.color=select(vec4f(0.0),tint,in.valid!=0u);out.weight=vec4f(0.25);return out;
}
)";
    char source[4096]{};
    std::snprintf(source,sizeof(source),"%s%s%s",dual?"enable dual_source_blending;\n":"",common,dual?secondary:plain);
    auto code=WGPU_SHADER_SOURCE_WGSL_INIT;code.code=text(source);
    auto d=WGPU_SHADER_MODULE_DESCRIPTOR_INIT;d.nextInChain=&code.chain;
    auto result=wgpuDeviceCreateShaderModule(device,&d);assert(result);return result;
}
WGPURenderPipeline pipeline(WGPUShaderModule module,bool dual,int stencil_mode=0,bool constant_blend=false,bool specialize=false){
    auto attribute=WGPU_VERTEX_ATTRIBUTE_INIT;attribute.format=WGPUVertexFormat_Float32x2;
    auto vertices=WGPU_VERTEX_BUFFER_LAYOUT_INIT;vertices.arrayStride=2*sizeof(float);vertices.attributeCount=1;vertices.attributes=&attribute;
    auto target=WGPU_COLOR_TARGET_STATE_INIT;target.format=WGPUTextureFormat_RGBA8Unorm;
    auto blend=WGPU_BLEND_STATE_INIT;
    if(dual){blend.color.srcFactor=WGPUBlendFactor_Src1;blend.color.dstFactor=WGPUBlendFactor_OneMinusSrc1;target.blend=&blend;}
    if(constant_blend){blend.color.srcFactor=WGPUBlendFactor_Constant;blend.color.dstFactor=WGPUBlendFactor_OneMinusConstant;target.blend=&blend;}
    if(stencil_mode==1)target.writeMask=WGPUColorWriteMask_None;
    auto fragment=WGPU_FRAGMENT_STATE_INIT;fragment.module=module;fragment.entryPoint=text("fs");fragment.targetCount=1;fragment.targets=&target;
    auto depth=WGPU_DEPTH_STENCIL_STATE_INIT;depth.format=WGPUTextureFormat_Depth24PlusStencil8;depth.depthWriteEnabled=WGPUOptionalBool_False;depth.depthCompare=WGPUCompareFunction_Always;
    depth.stencilFront.compare=stencil_mode==1?WGPUCompareFunction_Always:WGPUCompareFunction_Equal;
    depth.stencilFront.passOp=stencil_mode==1?WGPUStencilOperation_Replace:WGPUStencilOperation_Keep;depth.stencilBack=depth.stencilFront;
    depth.stencilReadMask=depth.stencilWriteMask=0xff;
    auto desc=WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    desc.vertex.module=module;desc.vertex.entryPoint=text("vs");desc.vertex.bufferCount=1;desc.vertex.buffers=&vertices;desc.fragment=&fragment;
    const WGPUConstantEntry vertex_constant{nullptr,text("vertex_scale"),1.0};
    const WGPUConstantEntry fragment_constants[]{{nullptr,text("9"),1.0},{nullptr,text("alpha"),1.0}};
    if(specialize){desc.vertex.constantCount=1;desc.vertex.constants=&vertex_constant;fragment.constantCount=2;fragment.constants=fragment_constants;}
    if(stencil_mode)desc.depthStencil=&depth;
    auto result=wgpuDeviceCreateRenderPipeline(device,&desc);assert(result);return result;
}
WGPUBindGroup binding(WGPURenderPipeline pipeline,const std::array<float,4>&color){
    auto data=buffer(sizeof(color),WGPUBufferUsage_Uniform,color.data());
    auto layout=wgpuRenderPipelineGetBindGroupLayout(pipeline,0);assert(layout);
    auto entry=WGPU_BIND_GROUP_ENTRY_INIT;entry.binding=3;entry.buffer=data;entry.size=sizeof(color);
    auto d=WGPU_BIND_GROUP_DESCRIPTOR_INIT;d.layout=layout;d.entryCount=1;d.entries=&entry;
    auto result=wgpuDeviceCreateBindGroup(device,&d);assert(result);
    wgpuBufferRelease(data);wgpuBindGroupLayoutRelease(layout);return result;
}
std::array<Pixel,width*height> readback(WGPUCommandEncoder encoder,WGPUTexture target){
    auto read=buffer(pitch*height,WGPUBufferUsage_MapRead|WGPUBufferUsage_CopyDst);
    auto src=WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;src.texture=target;
    auto dst=WGPU_TEXEL_COPY_BUFFER_INFO_INIT;dst.buffer=read;dst.layout.bytesPerRow=pitch;dst.layout.rowsPerImage=height;
    const WGPUExtent3D extent{width,height,1};wgpuCommandEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
    auto commands=wgpuCommandEncoderFinish(encoder,nullptr);assert(commands);
    wgpuCommandEncoderRelease(encoder);wgpuTextureRelease(target);
    wgpuQueueSubmit(queue,1,&commands);wgpuCommandBufferRelease(commands);
    int mapped{};auto callback=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;callback.mode=WGPUCallbackMode_AllowSpontaneous;callback.userdata1=&mapped;
    callback.callback=[](WGPUMapAsyncStatus status,WGPUStringView,void*out,void*){*static_cast<int*>(out)=status==WGPUMapAsyncStatus_Success?1:-1;};
    wgpuBufferMapAsync(read,WGPUMapMode_Read,0,pitch*height,callback);
    while(!mapped)wgpuDevicePoll(device,true,nullptr);
    assert(mapped==1);
    const auto *data=static_cast<const std::uint8_t*>(wgpuBufferGetConstMappedRange(read,0,pitch*height));assert(data);
    std::array<Pixel,width*height> pixels{};
    for(unsigned y=0;y<height;++y)std::memcpy(pixels.data()+y*width,data+y*pitch,width*4);
    wgpuBufferUnmap(read);wgpuBufferRelease(read);return pixels;
}
WGPUBuffer vertices(){
    // firstVertex=3 skips deliberately degenerate vertices. No COPY_DST usage:
    // mappedAtCreation must still deliver the vertex bytes before submission.
    constexpr std::array<float,12> values{0,0,0,0,0,0,-1,-1,3,-1,-1,3};
    return buffer(sizeof(values),WGPUBufferUsage_Vertex,values.data());
}
void color_output(bool dual){
    auto module=shader(dual);auto render=pipeline(module,dual);wgpuShaderModuleRelease(module);
    auto group=binding(render,{1,0,0,1});auto vertex=vertices();
    auto target=texture(WGPUTextureFormat_RGBA8Unorm,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc);
    auto view=wgpuTextureCreateView(target,nullptr);assert(view);
    auto encoder=wgpuDeviceCreateCommandEncoder(device,nullptr);
    auto color=WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;color.view=view;color.loadOp=WGPULoadOp_Clear;color.storeOp=WGPUStoreOp_Store;color.clearValue={0,0,1,1};
    auto desc=WGPU_RENDER_PASS_DESCRIPTOR_INIT;desc.colorAttachmentCount=1;desc.colorAttachments=&color;
    auto pass=wgpuCommandEncoderBeginRenderPass(encoder,&desc);assert(pass);
    wgpuRenderPassEncoderSetPipeline(pass,render);wgpuRenderPassEncoderSetBindGroup(pass,0,group,0,nullptr);
    wgpuRenderPassEncoderSetVertexBuffer(pass,0,vertex,0,WGPU_WHOLE_SIZE);wgpuRenderPassEncoderDraw(pass,3,1,3,5);
    wgpuRenderPassEncoderEnd(pass);wgpuRenderPassEncoderRelease(pass);
    // Commands retain every referenced object after public handles disappear.
    wgpuRenderPipelineRelease(render);wgpuBindGroupRelease(group);wgpuBufferRelease(vertex);wgpuTextureViewRelease(view);
    auto pixels=readback(encoder,target);
    const Pixel expected=dual?Pixel{64,0,191,255}:Pixel{255,0,0,255};
    for(auto pixel:pixels)if(pixel!=expected){std::fprintf(stderr,"color dual=%u: %u %u %u %u\n",dual,pixel[0],pixel[1],pixel[2],pixel[3]);std::abort();}
    std::printf("PASS sparse auto layout + mapped vertex/uniform + firstVertex/firstInstance + early release%s\n",dual?" + dual-source blend":"");
}
void blend_default(){
    auto module=shader(false);auto render=pipeline(module,false,0,true);wgpuShaderModuleRelease(module);
    auto group=binding(render,{1,0,0,1});auto vertex=vertices();
    auto target=texture(WGPUTextureFormat_RGBA8Unorm,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc);
    auto view=wgpuTextureCreateView(target,nullptr);assert(view);
    auto encoder=wgpuDeviceCreateCommandEncoder(device,nullptr);
    auto color=WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;color.view=view;color.loadOp=WGPULoadOp_Clear;color.storeOp=WGPUStoreOp_Store;color.clearValue={0,0,1,1};
    auto desc=WGPU_RENDER_PASS_DESCRIPTOR_INIT;desc.colorAttachmentCount=1;desc.colorAttachments=&color;
    for(unsigned index=0;index<2;++index){
        auto pass=wgpuCommandEncoderBeginRenderPass(encoder,&desc);assert(pass);
        wgpuRenderPassEncoderSetPipeline(pass,render);wgpuRenderPassEncoderSetBindGroup(pass,0,group,0,nullptr);
        if(index==0){const WGPUColor constant{1,1,1,1};wgpuRenderPassEncoderSetBlendConstant(pass,&constant);}
        wgpuRenderPassEncoderSetVertexBuffer(pass,0,vertex,0,WGPU_WHOLE_SIZE);wgpuRenderPassEncoderDraw(pass,3,1,3,5);
        wgpuRenderPassEncoderEnd(pass);wgpuRenderPassEncoderRelease(pass);
    }
    wgpuRenderPipelineRelease(render);wgpuBindGroupRelease(group);wgpuBufferRelease(vertex);wgpuTextureViewRelease(view);
    const Pixel blue{0,0,255,255};for(auto pixel:readback(encoder,target))assert(pixel==blue);
    std::puts("PASS blend constant resets to zero for each render pass");
}
void override_output(){
    auto code=WGPU_SHADER_SOURCE_WGSL_INIT;code.code=text(R"(
override vertex_scale:f32=0.0;
@id(9) override red:f32=0.0;
override alpha:f32=0.0;
@vertex fn vs(@location(0) position:vec2f)->@builtin(position) vec4f{return vec4f(position*vertex_scale,0.5,1.0);}
@fragment fn fs()->@location(0) vec4f{return vec4f(red,0.0,0.0,alpha);}
)");
    auto sd=WGPU_SHADER_MODULE_DESCRIPTOR_INIT;sd.nextInChain=&code.chain;
    auto module=wgpuDeviceCreateShaderModule(device,&sd);assert(module);
    auto render=pipeline(module,false,0,false,true);wgpuShaderModuleRelease(module);auto vertex=vertices();
    auto target=texture(WGPUTextureFormat_RGBA8Unorm,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc);
    auto view=wgpuTextureCreateView(target,nullptr);assert(view);
    auto encoder=wgpuDeviceCreateCommandEncoder(device,nullptr);
    auto color=WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;color.view=view;color.loadOp=WGPULoadOp_Clear;color.storeOp=WGPUStoreOp_Store;color.clearValue={0,0,1,1};
    auto desc=WGPU_RENDER_PASS_DESCRIPTOR_INIT;desc.colorAttachmentCount=1;desc.colorAttachments=&color;
    auto pass=wgpuCommandEncoderBeginRenderPass(encoder,&desc);assert(pass);
    wgpuRenderPassEncoderSetPipeline(pass,render);wgpuRenderPassEncoderSetVertexBuffer(pass,0,vertex,0,WGPU_WHOLE_SIZE);wgpuRenderPassEncoderDraw(pass,3,1,3,5);
    wgpuRenderPassEncoderEnd(pass);wgpuRenderPassEncoderRelease(pass);
    wgpuRenderPipelineRelease(render);wgpuBufferRelease(vertex);wgpuTextureViewRelease(view);
    const Pixel red{255,0,0,255};for(auto pixel:readback(encoder,target))assert(pixel==red);
    std::puts("PASS independent vertex/fragment override values by name and numeric ID");
}
void stencil_output(bool default_reference=false){
    auto module=shader(false);auto write=pipeline(module,false,1), test=pipeline(module,false,2);wgpuShaderModuleRelease(module);
    auto group=binding(write,{0,1,0,1}), checked=binding(test,{0,1,0,1});auto vertex=vertices();
    auto target=texture(WGPUTextureFormat_RGBA8Unorm,WGPUTextureUsage_RenderAttachment|WGPUTextureUsage_CopySrc);
    auto depth=texture(WGPUTextureFormat_Depth24PlusStencil8,WGPUTextureUsage_RenderAttachment);
    auto view=wgpuTextureCreateView(target,nullptr), depth_view=wgpuTextureCreateView(depth,nullptr);assert(view&&depth_view);
    auto encoder=wgpuDeviceCreateCommandEncoder(device,nullptr);
    auto color=WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;color.view=view;color.loadOp=WGPULoadOp_Clear;color.storeOp=WGPUStoreOp_Store;color.clearValue={0,0,1,1};
    auto ds=WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;ds.view=depth_view;ds.depthLoadOp=WGPULoadOp_Clear;ds.depthStoreOp=WGPUStoreOp_Store;ds.depthClearValue=1;ds.stencilLoadOp=WGPULoadOp_Clear;ds.stencilStoreOp=WGPUStoreOp_Store;
    auto desc=WGPU_RENDER_PASS_DESCRIPTOR_INIT;desc.colorAttachmentCount=1;desc.colorAttachments=&color;desc.depthStencilAttachment=&ds;
    auto pass=wgpuCommandEncoderBeginRenderPass(encoder,&desc);assert(pass);
    wgpuRenderPassEncoderSetPipeline(pass,write);wgpuRenderPassEncoderSetBindGroup(pass,0,group,0,nullptr);wgpuRenderPassEncoderSetStencilReference(pass,3);
    wgpuRenderPassEncoderSetScissorRect(pass,0,0,width/2,height);wgpuRenderPassEncoderSetVertexBuffer(pass,0,vertex,0,WGPU_WHOLE_SIZE);wgpuRenderPassEncoderDraw(pass,3,1,3,5);
    if(default_reference){
        wgpuRenderPassEncoderEnd(pass);wgpuRenderPassEncoderRelease(pass);
        color.loadOp=WGPULoadOp_Load;ds.depthLoadOp=WGPULoadOp_Load;ds.stencilLoadOp=WGPULoadOp_Load;
        pass=wgpuCommandEncoderBeginRenderPass(encoder,&desc);assert(pass);
        wgpuRenderPassEncoderSetVertexBuffer(pass,0,vertex,0,WGPU_WHOLE_SIZE);
    }
    wgpuRenderPassEncoderSetPipeline(pass,test);wgpuRenderPassEncoderSetBindGroup(pass,0,checked,0,nullptr);wgpuRenderPassEncoderSetScissorRect(pass,0,0,width,height);wgpuRenderPassEncoderDraw(pass,3,1,3,5);
    wgpuRenderPassEncoderEnd(pass);wgpuRenderPassEncoderRelease(pass);
    wgpuRenderPipelineRelease(write);wgpuRenderPipelineRelease(test);wgpuBindGroupRelease(group);wgpuBindGroupRelease(checked);wgpuBufferRelease(vertex);wgpuTextureViewRelease(view);wgpuTextureViewRelease(depth_view);wgpuTextureRelease(depth);
    auto pixels=readback(encoder,target);
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)assert(pixels[y*width+x]==((x<width/2)!=default_reference?Pixel{0,255,0,255}:Pixel{0,0,255,255}));
    std::puts(default_reference?"PASS stencil reference resets to zero for each render pass":"PASS stencil replacement/test, scissor, color write mask and retained attachment lifetime");
}
}
int main(){
    assert(at1HalAbiVersion()==1);
    auto instance=wgpuCreateInstance(nullptr);assert(instance);
    WGPUAdapter adapter{};auto options=WGPU_REQUEST_ADAPTER_OPTIONS_INIT;options.backendType=WGPUBackendType_Vulkan;
    auto acb=WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;acb.mode=WGPUCallbackMode_AllowSpontaneous;acb.userdata1=&adapter;
    acb.callback=[](WGPURequestAdapterStatus status,WGPUAdapter adapter,WGPUStringView,void*out,void*){assert(status==WGPURequestAdapterStatus_Success);*static_cast<WGPUAdapter*>(out)=adapter;};
    wgpuInstanceRequestAdapter(instance,&options,acb);assert(adapter);
    const bool dual=wgpuAdapterHasFeature(adapter,WGPUFeatureName_DualSourceBlending);
    auto desc=WGPU_DEVICE_DESCRIPTOR_INIT;WGPUFeatureName feature=WGPUFeatureName_DualSourceBlending;
    if(dual){desc.requiredFeatureCount=1;desc.requiredFeatures=&feature;}
    desc.uncapturedErrorCallbackInfo.callback=[](const WGPUDevice*,WGPUErrorType,WGPUStringView message,void*,void*){++errors;std::fprintf(stderr,"HAL error: %.*s\n",int(message.length),message.data);};
    auto dcb=WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;dcb.mode=WGPUCallbackMode_AllowSpontaneous;dcb.userdata1=&device;
    dcb.callback=[](WGPURequestDeviceStatus status,WGPUDevice device,WGPUStringView,void*out,void*){assert(status==WGPURequestDeviceStatus_Success);*static_cast<WGPUDevice*>(out)=device;};
    wgpuAdapterRequestDevice(adapter,&desc,dcb);assert(device);queue=wgpuDeviceGetQueue(device);assert(queue);
    color_output(false);if(dual)color_output(true);else std::puts("SKIP dual-source blend: adapter lacks feature");
    stencil_output();blend_default();stencil_output(true);override_output();wgpuDevicePoll(device,true,nullptr);assert(!errors);
    wgpuQueueRelease(queue);wgpuDeviceRelease(device);wgpuAdapterRelease(adapter);wgpuInstanceRelease(instance);
}
