// Readbacks exercise the exact C entrypoints used by PLAYER, linked only to HAL.
#include <at1/hal.h>
#include "vulkan_pipeline_cache.hpp"
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <vector>

extern "C" std::uint32_t at1HalAbiVersion();
namespace {
constexpr unsigned width=8,height=4,pitch=256;
using Pixel=std::array<std::uint8_t,4>;
At1HalStringView text(const char *value){return {value,std::strlen(value)};}
At1HalDevice device{};
At1HalQueue queue{};
unsigned errors{};

At1HalBuffer buffer(std::uint64_t size,At1HalBufferUsage usage,const void *data=nullptr){
    auto d=AT1_HAL_BUFFER_DESCRIPTOR_INIT;
    d.size=size;d.usage=usage;d.mappedAtCreation=data!=nullptr;
    auto result=at1HalDeviceCreateBuffer(device,&d);assert(result);
    if(data){auto out=at1HalBufferGetMappedRange(result,0,size);assert(out);std::memcpy(out,data,size);at1HalBufferUnmap(result);}
    return result;
}
At1HalTexture texture(At1HalTextureFormat format,At1HalTextureUsage usage){
    auto d=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;d.size={width,height,1};d.format=format;d.usage=usage;
    auto result=at1HalDeviceCreateTexture(device,&d);assert(result);return result;
}
At1HalShaderModule shader(bool dual){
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
    auto d=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    d.code = text(source);
    auto result=at1HalCompileShader(device,&d);assert(result);return result;
}
At1HalRenderPipeline pipeline(At1HalShaderModule module,bool dual,int stencil_mode=0,bool constant_blend=false,bool specialize=false,unsigned vertex_slot=0){
    auto attribute=AT1_HAL_VERTEX_ATTRIBUTE_INIT;attribute.format=At1HalVertexFormat_Float32x2;
    std::array<At1HalVertexBufferLayout,2> vertices{AT1_HAL_VERTEX_BUFFER_LAYOUT_INIT,AT1_HAL_VERTEX_BUFFER_LAYOUT_INIT};
    assert(vertex_slot<vertices.size());
    vertices[vertex_slot].arrayStride=2*sizeof(float);vertices[vertex_slot].attributeCount=1;vertices[vertex_slot].attributes=&attribute;
    auto target=AT1_HAL_COLOR_TARGET_STATE_INIT;target.format=At1HalTextureFormat_RGBA8Unorm;
    auto blend=AT1_HAL_BLEND_STATE_INIT;
    if(dual){blend.color.srcFactor=At1HalBlendFactor_Src1;blend.color.dstFactor=At1HalBlendFactor_OneMinusSrc1;target.blend=&blend;}
    if(constant_blend){blend.color.srcFactor=At1HalBlendFactor_Constant;blend.color.dstFactor=At1HalBlendFactor_OneMinusConstant;target.blend=&blend;}
    if(stencil_mode==1)target.writeMask=At1HalColorWriteMask_None;
    auto fragment=AT1_HAL_FRAGMENT_STATE_INIT;fragment.module=module;fragment.entryPoint=text("fs");fragment.targetCount=1;fragment.targets=&target;
    auto depth=AT1_HAL_DEPTH_STENCIL_STATE_INIT;depth.format=At1HalTextureFormat_Depth24PlusStencil8;depth.depthWriteEnabled=At1HalOptionalBool_False;depth.depthCompare=At1HalCompareFunction_Always;
    depth.stencilFront.compare=stencil_mode==1?At1HalCompareFunction_Always:At1HalCompareFunction_Equal;
    depth.stencilFront.passOp=stencil_mode==1?At1HalStencilOperation_Replace:At1HalStencilOperation_Keep;depth.stencilBack=depth.stencilFront;
    depth.stencilReadMask=depth.stencilWriteMask=0xff;
    auto desc=AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
    desc.vertex.module=module;desc.vertex.entryPoint=text("vs");desc.vertex.bufferCount=vertex_slot+1;desc.vertex.buffers=vertices.data();desc.fragment=&fragment;
    const At1HalConstantEntry vertex_constant{text("vertex_scale"),1.0};
    const At1HalConstantEntry fragment_constants[]{{text("9"),1.0},{text("alpha"),1.0}};
    if(specialize){desc.vertex.constantCount=1;desc.vertex.constants=&vertex_constant;fragment.constantCount=2;fragment.constants=fragment_constants;}
    if(stencil_mode)desc.depthStencil=&depth;
    auto result=at1HalDeviceCreateRenderPipeline(device,&desc);assert(result);return result;
}
At1HalBindGroup binding(At1HalRenderPipeline pipeline,const std::array<float,4>&color){
    auto data=buffer(sizeof(color),At1HalBufferUsage_Uniform,color.data());
    auto layout=at1HalRenderPipelineGetBindGroupLayout(pipeline,0);assert(layout);
    auto entry=AT1_HAL_BIND_GROUP_ENTRY_INIT;entry.binding=3;entry.buffer=data;entry.size=sizeof(color);
    auto d=AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;d.layout=layout;d.entryCount=1;d.entries=&entry;
    auto result=at1HalDeviceCreateBindGroup(device,&d);assert(result);
    at1HalBufferRelease(data);at1HalBindGroupLayoutRelease(layout);return result;
}
std::array<Pixel,width*height> readback(At1HalEncoder encoder,At1HalTexture target){
    auto read=buffer(pitch*height,At1HalBufferUsage_MapRead|At1HalBufferUsage_CopyDst);
    auto src=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;src.texture=target;
    auto dst=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;dst.buffer=read;dst.layout.bytesPerRow=pitch;dst.layout.rowsPerImage=height;
    const At1HalExtent3D extent{width,height,1};at1HalEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
    auto commands=at1HalEncoderFinish(encoder,nullptr);assert(commands);
    at1HalEncoderRelease(encoder);at1HalTextureRelease(target);
    at1HalSubmit(queue,1,&commands);at1HalCommandBufferRelease(commands);
    int mapped{};auto callback=AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;callback.userdata1=&mapped;
    callback.callback=[](At1HalMapAsyncStatus status,At1HalStringView,void*out){*static_cast<int*>(out)=status==At1HalMapAsyncStatus_Success?1:-1;};
    at1HalBufferMapAsync(read,At1HalMapMode_Read,0,pitch*height,callback);
    while(!mapped)at1HalDevicePoll(device,true,nullptr);
    assert(mapped==1);
    const auto *data=static_cast<const std::uint8_t*>(at1HalBufferGetConstMappedRange(read,0,pitch*height));assert(data);
    std::array<Pixel,width*height> pixels{};
    for(unsigned y=0;y<height;++y)std::memcpy(pixels.data()+y*width,data+y*pitch,width*4);
    at1HalBufferUnmap(read);at1HalBufferRelease(read);return pixels;
}
void whole_mip_chain(){
    auto desc=AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    desc.size={9,5,1};
    desc.mipLevelCount=3;
    desc.format=At1HalTextureFormat_RGBA8Unorm;
    desc.usage=At1HalTextureUsage_CopyDst|At1HalTextureUsage_CopySrc;
    const auto target=at1HalDeviceCreateTexture(device,&desc);assert(target);

    std::array<std::uint32_t,45> base{};
    std::array<std::uint32_t,8> middle{};
    std::array<std::uint32_t,2> small{};
    const std::array<std::span<std::uint32_t>,3> spans{base,middle,small};
    std::array<At1HalRgba8MipData,3> mips{};
    for(unsigned level=0;level<mips.size();++level) {
        const auto words=spans[level];
        for(unsigned i=0;i<words.size();++i)words[i]=0xfe000000u|(level<<16)|(41u*i+3u);
        mips[level]={words.data(),words.size()};
    }
    // A prior queued write ensures the chain also works at a nonzero arena offset.
    auto src=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;src.texture=target;
    const auto layout=AT1_HAL_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    const At1HalExtent3D first{9,5,1};
    std::array<std::uint32_t,45> wrong{};
    at1HalQueueWriteTexture(queue,&src,wrong.data(),sizeof(wrong),&layout,&first);
    assert(at1HalQueueWriteRgba8MipChain(queue,target,static_cast<std::uint32_t>(mips.size()),mips.data()));

    const auto encoder=at1HalBeginEncoding(device,nullptr);assert(encoder);
    constexpr std::size_t stride=2048, bytes=stride*3;
    const auto read=buffer(bytes,At1HalBufferUsage_MapRead|At1HalBufferUsage_CopyDst);
    auto dst=AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;dst.buffer=read;
    for(unsigned level=0;level<mips.size();++level) {
        const At1HalExtent3D size{9u>>level,5u>>level,1};
        src.mipLevel=level;
        dst.layout={stride*level,pitch,size.height};
        at1HalEncoderCopyTextureToBuffer(encoder,&src,&dst,&size);
    }
    const auto commands=at1HalEncoderFinish(encoder,nullptr);assert(commands);
    at1HalEncoderRelease(encoder);
    at1HalTextureRelease(target);
    assert(at1HalSubmit(queue,1,&commands)!=0);
    at1HalCommandBufferRelease(commands);
    int mapped{};
    auto callback=AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;callback.userdata1=&mapped;
    callback.callback=[](At1HalMapAsyncStatus s,At1HalStringView,void *out){
        *static_cast<int *>(out)=s==At1HalMapAsyncStatus_Success?1:-1;
    };
    at1HalBufferMapAsync(read,At1HalMapMode_Read,0,bytes,callback);
    while(!mapped)at1HalDevicePoll(device,true,nullptr);
    assert(mapped==1);
    const auto *pixels=static_cast<const std::uint8_t *>(at1HalBufferGetConstMappedRange(read,0,bytes));
    assert(pixels);
    for(unsigned level=0;level<mips.size();++level) {
        const auto w=9u>>level,h=5u>>level;
        for(unsigned y=0;y<h;++y)
            assert(std::memcmp(pixels+stride*level+pitch*y,spans[level].data()+w*y,4*w)==0);
    }
    at1HalBufferUnmap(read);
    at1HalBufferRelease(read);
    std::puts("PASS queued full mip chain preserves each mip and write order");
}
At1HalBuffer vertices(){
    // firstVertex=3 skips deliberately degenerate vertices. No COPY_DST usage:
    // mappedAtCreation must still deliver the vertex bytes before submission.
    constexpr std::array<float,12> values{0,0,0,0,0,0,-1,-1,3,-1,-1,3};
    return buffer(sizeof(values),At1HalBufferUsage_Vertex,values.data());
}
void color_output(bool dual,unsigned vertex_slot=0){
    auto module=shader(dual);auto render=pipeline(module,dual,0,false,false,vertex_slot);at1HalShaderModuleRelease(module);
    auto group=binding(render,{1,0,0,1});auto vertex=vertices();
    auto target=texture(At1HalTextureFormat_RGBA8Unorm,At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc);
    auto view=at1HalTextureCreateView(target,nullptr);assert(view);
    auto encoder=at1HalBeginEncoding(device,nullptr);
    auto color=AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;color.view=view;color.loadOp=At1HalLoadOp_Clear;color.storeOp=At1HalStoreOp_Store;color.clearValue={0,0,1,1};
    auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;desc.colorAttachmentCount=1;desc.colorAttachments=&color;
    auto pass=at1HalEncoderBeginRenderPass(encoder,&desc);assert(pass);
    at1HalRenderPassSetPipeline(pass,render);at1HalRenderPassSetBindGroup(pass,0,group,0,nullptr);
    // Slot 1 leaves slot 0 entirely unbound: an unused layout must not collapse
    // the authored slot numbers or require a dummy GPU buffer.
    at1HalRenderPassSetVertexBuffer(pass,vertex_slot,vertex,0,AT1_HAL_WHOLE_SIZE);at1HalRenderPassDraw(pass,3,1,3,5);
    at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
    // Commands retain every referenced object after public handles disappear.
    at1HalRenderPipelineRelease(render);at1HalBindGroupRelease(group);at1HalBufferRelease(vertex);at1HalTextureViewRelease(view);
    auto pixels=readback(encoder,target);
    const Pixel expected=dual?Pixel{64,0,191,255}:Pixel{255,0,0,255};
    for(auto pixel:pixels)if(pixel!=expected){std::fprintf(stderr,"color dual=%u vertex_slot=%u: %u %u %u %u\n",dual,vertex_slot,pixel[0],pixel[1],pixel[2],pixel[3]);std::abort();}
    std::printf("PASS sparse auto layout + mapped vertex/uniform + firstVertex/firstInstance + early release%s (vertex slot %u)\n",dual?" + dual-source blend":"",vertex_slot);
}
void blend_default(){
    auto module=shader(false);auto render=pipeline(module,false,0,true);at1HalShaderModuleRelease(module);
    auto group=binding(render,{1,0,0,1});auto vertex=vertices();
    auto target=texture(At1HalTextureFormat_RGBA8Unorm,At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc);
    auto view=at1HalTextureCreateView(target,nullptr);assert(view);
    auto encoder=at1HalBeginEncoding(device,nullptr);
    auto color=AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;color.view=view;color.loadOp=At1HalLoadOp_Clear;color.storeOp=At1HalStoreOp_Store;color.clearValue={0,0,1,1};
    auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;desc.colorAttachmentCount=1;desc.colorAttachments=&color;
    for(unsigned index=0;index<2;++index){
        auto pass=at1HalEncoderBeginRenderPass(encoder,&desc);assert(pass);
        at1HalRenderPassSetPipeline(pass,render);at1HalRenderPassSetBindGroup(pass,0,group,0,nullptr);
        if(index==0){const At1HalColor constant{1,1,1,1};at1HalRenderPassSetBlendConstant(pass,&constant);}
        at1HalRenderPassSetVertexBuffer(pass,0,vertex,0,AT1_HAL_WHOLE_SIZE);at1HalRenderPassDraw(pass,3,1,3,5);
        at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
    }
    at1HalRenderPipelineRelease(render);at1HalBindGroupRelease(group);at1HalBufferRelease(vertex);at1HalTextureViewRelease(view);
    const Pixel blue{0,0,255,255};for(auto pixel:readback(encoder,target))assert(pixel==blue);
    std::puts("PASS blend constant resets to zero for each render pass");
}
void override_output(){
    auto sd=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    sd.code =text(R"(
override vertex_scale:f32=0.0;
@id(9) override red:f32=0.0;
override alpha:f32=0.0;
@vertex fn vs(@location(0) position:vec2f)->@builtin(position) vec4f{return vec4f(position*vertex_scale,0.5,1.0);}
@fragment fn fs()->@location(0) vec4f{return vec4f(red,0.0,0.0,alpha);}
)");
    auto module=at1HalCompileShader(device,&sd);assert(module);
    auto render=pipeline(module,false,0,false,true);at1HalShaderModuleRelease(module);auto vertex=vertices();
    auto target=texture(At1HalTextureFormat_RGBA8Unorm,At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc);
    auto view=at1HalTextureCreateView(target,nullptr);assert(view);
    auto encoder=at1HalBeginEncoding(device,nullptr);
    auto color=AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;color.view=view;color.loadOp=At1HalLoadOp_Clear;color.storeOp=At1HalStoreOp_Store;color.clearValue={0,0,1,1};
    auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;desc.colorAttachmentCount=1;desc.colorAttachments=&color;
    auto pass=at1HalEncoderBeginRenderPass(encoder,&desc);assert(pass);
    at1HalRenderPassSetPipeline(pass,render);at1HalRenderPassSetVertexBuffer(pass,0,vertex,0,AT1_HAL_WHOLE_SIZE);at1HalRenderPassDraw(pass,3,1,3,5);
    at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
    at1HalRenderPipelineRelease(render);at1HalBufferRelease(vertex);at1HalTextureViewRelease(view);
    const Pixel red{255,0,0,255};for(auto pixel:readback(encoder,target))assert(pixel==red);
    std::puts("PASS independent vertex/fragment override values by name and numeric ID");
}
void stage_reuse_output() {
    auto sd = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    sd.code = text(R"(
override tone:f32=0.0;
override alpha:f32=1.0;
struct Out { @builtin(position) position:vec4f, @location(0) @interpolate(flat) tone:f32 };
@vertex fn vs(@builtin(vertex_index) index:u32)->Out {
    let positions=array<vec2f,3>(vec2f(-1,-1),vec2f(3,-1),vec2f(-1,3));
    var out:Out;out.position=vec4f(positions[index],0,1);out.tone=tone;return out;
}
@fragment fn fs(in:Out)->@location(0) vec4f { return vec4f(in.tone,tone,0,alpha); }
@fragment fn blue(in:Out)->@location(0) vec4f { return vec4f(0,tone,in.tone,alpha); }
)");
    const auto module = at1HalCompileShader(device, &sd);assert(module);
    // The same code can be used with an extra, unused descriptor set.
    auto group_desc = AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    const auto group = at1HalDeviceCreateBindGroupLayout(device, &group_desc);assert(group);
    auto layout_desc = AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    layout_desc.bindGroupLayoutCount = 1;layout_desc.bindGroupLayouts = &group;
    const auto layout = at1HalDeviceCreatePipelineLayout(device, &layout_desc);assert(layout);
    struct Variant { double vertex, fragment; const char *entry; bool reversed, defaults; Pixel expected; };
    const std::array<Variant, 6> variants{{
        {1,0,"fs",false,false,{255,0,0,255}},
        {0,1,"fs",false,false,{0,255,0,255}},
        {1,0,"fs",true,false,{255,0,0,255}},
        {0,1,"fs",true,false,{0,255,0,255}},
        {0,0,"fs",false,true,{0,0,0,255}},
        {1,0,"blue",true,false,{0,0,255,255}},
    }};
    std::array<At1HalRenderPipeline, variants.size()> pipelines{};
    for (unsigned i = 0; i < variants.size(); ++i) {
        const auto &variant = variants[i];
        auto target = AT1_HAL_COLOR_TARGET_STATE_INIT;target.format = At1HalTextureFormat_RGBA8Unorm;
        auto fragment = AT1_HAL_FRAGMENT_STATE_INIT;
        fragment.module = module;fragment.entryPoint = text(variant.entry);
        fragment.targetCount = 1;fragment.targets = &target;
        auto desc = AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
        desc.vertex.module = module;desc.vertex.entryPoint = text("vs");desc.fragment = &fragment;
        desc.layout = variant.reversed ? layout : nullptr;
        const At1HalConstantEntry vertex_constant{text("tone"), variant.vertex};
        std::array<At1HalConstantEntry, 2> constants{{{text("tone"), variant.fragment}, {text("alpha"), 1.0}}};
        if (variant.reversed) std::swap(constants[0], constants[1]);
        if (!variant.defaults) {
            desc.vertex.constantCount = 1;desc.vertex.constants = &vertex_constant;
            fragment.constantCount = constants.size();fragment.constants = constants.data();
        }
        pipelines[i] = at1HalDeviceCreateRenderPipeline(device, &desc);assert(pipelines[i]);
    }
    at1HalShaderModuleRelease(module);
    at1HalPipelineLayoutRelease(layout);at1HalBindGroupLayoutRelease(group);
    for (unsigned i = 0; i < pipelines.size(); ++i) {
        const auto target = texture(At1HalTextureFormat_RGBA8Unorm, At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_CopySrc);
        const auto view = at1HalTextureCreateView(target, nullptr);assert(view);
        const auto encoder = at1HalBeginEncoding(device, nullptr);assert(encoder);
        auto color = AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = view;color.loadOp = At1HalLoadOp_Clear;color.storeOp = At1HalStoreOp_Store;color.clearValue = {1,1,1,1};
        auto pass_desc = AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
        pass_desc.colorAttachmentCount = 1;pass_desc.colorAttachments = &color;
        const auto pass = at1HalEncoderBeginRenderPass(encoder, &pass_desc);assert(pass);
        at1HalRenderPassSetPipeline(pass, pipelines[i]);at1HalRenderPassDraw(pass, 3, 1, 0, 0);
        at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
        at1HalRenderPipelineRelease(pipelines[i]);at1HalTextureViewRelease(view);
        for (const auto pixel : readback(encoder, target)) assert(pixel == variants[i].expected);
    }
    std::puts("PASS shared SPIR-V preserves entry points, stage overrides, defaults and layouts after module release");
}
void stencil_output(bool default_reference=false){
    auto module=shader(false);auto write=pipeline(module,false,1), test=pipeline(module,false,2);at1HalShaderModuleRelease(module);
    auto group=binding(write,{0,1,0,1}), checked=binding(test,{0,1,0,1});auto vertex=vertices();
    auto target=texture(At1HalTextureFormat_RGBA8Unorm,At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc);
    auto depth=texture(At1HalTextureFormat_Depth24PlusStencil8,At1HalTextureUsage_RenderAttachment);
    auto view=at1HalTextureCreateView(target,nullptr), depth_view=at1HalTextureCreateView(depth,nullptr);assert(view&&depth_view);
    auto encoder=at1HalBeginEncoding(device,nullptr);
    auto color=AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;color.view=view;color.loadOp=At1HalLoadOp_Clear;color.storeOp=At1HalStoreOp_Store;color.clearValue={0,0,1,1};
    auto ds=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;ds.view=depth_view;ds.depthLoadOp=At1HalLoadOp_Clear;ds.depthStoreOp=At1HalStoreOp_Store;ds.depthClearValue=1;ds.stencilLoadOp=At1HalLoadOp_Clear;ds.stencilStoreOp=At1HalStoreOp_Store;
    auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;desc.colorAttachmentCount=1;desc.colorAttachments=&color;desc.depthStencilAttachment=&ds;
    auto pass=at1HalEncoderBeginRenderPass(encoder,&desc);assert(pass);
    at1HalRenderPassSetPipeline(pass,write);at1HalRenderPassSetBindGroup(pass,0,group,0,nullptr);at1HalRenderPassSetStencilReference(pass,3);
    at1HalRenderPassSetScissorRect(pass,0,0,width/2,height);at1HalRenderPassSetVertexBuffer(pass,0,vertex,0,AT1_HAL_WHOLE_SIZE);at1HalRenderPassDraw(pass,3,1,3,5);
    if(default_reference){
        at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
        color.loadOp=At1HalLoadOp_Load;ds.depthLoadOp=At1HalLoadOp_Load;ds.stencilLoadOp=At1HalLoadOp_Load;
        pass=at1HalEncoderBeginRenderPass(encoder,&desc);assert(pass);
        at1HalRenderPassSetVertexBuffer(pass,0,vertex,0,AT1_HAL_WHOLE_SIZE);
    }
    at1HalRenderPassSetPipeline(pass,test);at1HalRenderPassSetBindGroup(pass,0,checked,0,nullptr);at1HalRenderPassSetScissorRect(pass,0,0,width,height);at1HalRenderPassDraw(pass,3,1,3,5);
    at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
    at1HalRenderPipelineRelease(write);at1HalRenderPipelineRelease(test);at1HalBindGroupRelease(group);at1HalBindGroupRelease(checked);at1HalBufferRelease(vertex);at1HalTextureViewRelease(view);at1HalTextureViewRelease(depth_view);at1HalTextureRelease(depth);
    auto pixels=readback(encoder,target);
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)assert(pixels[y*width+x]==((x<width/2)!=default_reference?Pixel{0,255,0,255}:Pixel{0,0,255,255}));
    std::puts(default_reference?"PASS stencil reference resets to zero for each render pass":"PASS stencil replacement/test, scissor, color write mask and retained attachment lifetime");
}

// A colorless depth draw must not change the write masks of the next MRT.
// This crosses real backend pipeline state with independent RGBA8/R32Uint
// attachments; the masked integer output deliberately differs from its seed.
void integer_mask_after_depth(bool authored) {
    auto module_desc=AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    module_desc.code=text(R"WGSL(
@vertex fn vertex(@builtin(vertex_index) i:u32) -> @builtin(position) vec4f {
    let p=array<vec2f,3>(vec2f(-1.,-1.),vec2f(3.,-1.),vec2f(-1.,3.));
    return vec4f(p[i],0.,1.);
}
struct Result { @location(0) color:vec4f, @location(1) integer:u32, @builtin(frag_depth) depth:f32 }
@fragment fn color() -> Result { return Result(vec4f(1.,0.,0.,1.),0x1234abcdu,.5); }
@fragment fn depth() -> @builtin(frag_depth) f32 { return bitcast<f32>(0x3e000001u); }
)WGSL");
    auto module=at1HalCompileShader(device,&module_desc);assert(module);
    At1HalColorTargetState targets[]{AT1_HAL_COLOR_TARGET_STATE_INIT,AT1_HAL_COLOR_TARGET_STATE_INIT};
    targets[0].format=At1HalTextureFormat_RGBA8Unorm;
    targets[1].format=At1HalTextureFormat_R32Uint;targets[1].writeMask=At1HalColorWriteMask_None;
    auto fragment=AT1_HAL_FRAGMENT_STATE_INIT;fragment.module=module;fragment.entryPoint=text("color");
    fragment.targetCount=2;fragment.targets=targets;
    auto z=AT1_HAL_DEPTH_STENCIL_STATE_INIT;z.format=At1HalTextureFormat_Depth32Float;
    z.depthCompare=At1HalCompareFunction_Always;z.depthWriteEnabled=At1HalOptionalBool_False;
    auto pipeline_desc=AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pipeline_desc.vertex.module=module;pipeline_desc.vertex.entryPoint=text("vertex");
    pipeline_desc.fragment=&fragment;pipeline_desc.depthStencil=&z;
    auto color_pipeline=at1HalDeviceCreateRenderPipeline(device,&pipeline_desc);assert(color_pipeline);
    fragment.entryPoint=text("depth");fragment.targetCount=0;fragment.targets=nullptr;
    z.depthWriteEnabled=At1HalOptionalBool_True;
    auto depth_pipeline=at1HalDeviceCreateRenderPipeline(device,&pipeline_desc);assert(depth_pipeline);
    at1HalShaderModuleRelease(module);

    constexpr auto usage=At1HalTextureUsage_RenderAttachment|At1HalTextureUsage_CopySrc|At1HalTextureUsage_CopyDst;
    auto color=texture(At1HalTextureFormat_RGBA8Unorm,usage);
    auto integer=texture(At1HalTextureFormat_R32Uint,usage);
    auto depth=texture(At1HalTextureFormat_Depth32Float,usage);
    auto color_view=at1HalTextureCreateView(color,nullptr),integer_view=at1HalTextureCreateView(integer,nullptr);
    auto depth_view=at1HalTextureCreateView(depth,nullptr);assert(color_view&&integer_view&&depth_view);
    std::array<unsigned,width*height> raw;raw.fill(0x200000u);
    auto destination=AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;destination.texture=integer;
    auto rows=AT1_HAL_TEXEL_COPY_BUFFER_LAYOUT_INIT;rows.bytesPerRow=width*4;rows.rowsPerImage=height;
    const At1HalExtent3D extent{width,height,1};
    at1HalQueueWriteTexture(queue,&destination,raw.data(),sizeof(raw),&rows,&extent);

    auto encoder=at1HalBeginEncoding(device,nullptr);
    At1HalRenderPassColorAttachment colors[]{AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT};
    colors[0].view=color_view;colors[1].view=integer_view;
    for(auto &attachment:colors){attachment.loadOp=At1HalLoadOp_Load;attachment.storeOp=At1HalStoreOp_Store;}
    auto depth_attachment=AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;depth_attachment.view=depth_view;
    depth_attachment.depthLoadOp=At1HalLoadOp_Clear;depth_attachment.depthStoreOp=At1HalStoreOp_Store;
    depth_attachment.depthClearValue=.125f;
    auto desc=AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;desc.colorAttachmentCount=2;desc.colorAttachments=colors;
    desc.depthStencilAttachment=&depth_attachment;
    auto pass=at1HalEncoderBeginRenderPass(encoder,&desc);assert(pass);
    at1HalRenderPassSetScissorRect(pass,0,0,width/2,height);
    at1HalRenderPassSetPipeline(pass,color_pipeline);at1HalRenderPassDraw(pass,3,1,0,0);
    at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
    depth_attachment.depthLoadOp=At1HalLoadOp_Load;
    if(authored){
        desc.colorAttachmentCount=0;desc.colorAttachments=nullptr;
        pass=at1HalEncoderBeginRenderPass(encoder,&desc);assert(pass);
        at1HalRenderPassSetPipeline(pass,depth_pipeline);at1HalRenderPassDraw(pass,3,1,0,0);
        at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
    }
    desc.colorAttachmentCount=2;desc.colorAttachments=colors;
    pass=at1HalEncoderBeginRenderPass(encoder,&desc);assert(pass);
    at1HalRenderPassSetScissorRect(pass,width/2,0,width/2,height);
    at1HalRenderPassSetPipeline(pass,color_pipeline);at1HalRenderPassDraw(pass,3,1,0,0);
    at1HalRenderPassEnd(pass);at1HalRenderPassRelease(pass);
    at1HalTextureViewRelease(color_view);at1HalTextureViewRelease(integer_view);at1HalTextureViewRelease(depth_view);
    at1HalRenderPipelineRelease(color_pipeline);at1HalRenderPipelineRelease(depth_pipeline);
    const auto word=[](const Pixel &pixel){unsigned value;std::memcpy(&value,pixel.data(),4);return value;};
    for(auto pixel:readback(encoder,integer))assert(word(pixel)==0x200000u);
    const Pixel red{255,0,0,255};
    for(auto pixel:readback(at1HalBeginEncoding(device,nullptr),color))assert(pixel==red);
    for(auto pixel:readback(at1HalBeginEncoding(device,nullptr),depth))
        assert(word(pixel)==(authored?0x3e000001u:0x3e000000u));
    std::printf("PASS 32 exact RGBA8/R32Uint/Depth32Float samples; masked MRT after %s\n",
                authored?"colorless authored depth":"ordinary color");
}

void submit(At1HalEncoder encoder) {
    auto commands = at1HalEncoderFinish(encoder, nullptr);
    assert(commands);
    at1HalEncoderRelease(encoder);
    at1HalSubmit(queue, 1, &commands);
    at1HalCommandBufferRelease(commands);
}

void color_pass(At1HalEncoder encoder, At1HalTextureView target, At1HalLoadOp load,
                At1HalStoreOp store, At1HalColor value = {}) {
    auto color = AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view = target;
    color.loadOp = load;
    color.storeOp = store;
    color.clearValue = value;
    auto desc = AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachmentCount = 1;
    desc.colorAttachments = &color;
    auto pass = at1HalEncoderBeginRenderPass(encoder, &desc);
    assert(pass);
    at1HalRenderPassEnd(pass);
    at1HalRenderPassRelease(pass);
}

void integer_clear_output(At1HalTextureFormat format, unsigned channels) {
    auto target = texture(format, At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_CopySrc);
    auto view = at1HalTextureCreateView(target, nullptr);
    assert(view);
    auto encoder = at1HalBeginEncoding(device, nullptr);
    constexpr std::array<std::uint32_t, 4> expected{17, 29, 43, 61};
    color_pass(encoder, view, At1HalLoadOp_Clear, At1HalStoreOp_Store, {17, 29, 43, 61});
    at1HalTextureViewRelease(view);
    auto read = buffer(pitch * height, At1HalBufferUsage_MapRead | At1HalBufferUsage_CopyDst);
    auto src = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
    src.texture = target;
    auto dst = AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
    dst.buffer = read;
    dst.layout.bytesPerRow = pitch;
    dst.layout.rowsPerImage = height;
    const At1HalExtent3D extent{width, height, 1};
    at1HalEncoderCopyTextureToBuffer(encoder, &src, &dst, &extent);
    submit(encoder);
    at1HalTextureRelease(target);
    int mapped{};
    auto callback = AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
    callback.userdata1 = &mapped;
    callback.callback = [](At1HalMapAsyncStatus status, At1HalStringView, void *out) {
        *static_cast<int *>(out) = status == At1HalMapAsyncStatus_Success ? 1 : -1;
    };
    at1HalBufferMapAsync(read, At1HalMapMode_Read, 0, pitch * height, callback);
    while (!mapped) at1HalDevicePoll(device, true, nullptr);
    assert(mapped == 1);
    const auto *pixels = static_cast<const std::uint8_t *>(
        at1HalBufferGetConstMappedRange(read, 0, pitch * height));
    assert(pixels);
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            for (unsigned channel = 0; channel < channels; ++channel) {
                std::uint32_t value{};
                std::memcpy(&value, pixels + y * pitch + (x * channels + channel) * sizeof(value), sizeof(value));
                if (value != expected[channel]) {
                    std::fprintf(stderr, "integer clear channels=%u: got %u, expected %u\n",
                                 channels, value, expected[channel]);
                    std::abort();
                }
            }
        }
    }
    at1HalBufferUnmap(read);
    at1HalBufferRelease(read);
    std::printf("PASS %u-channel integer attachment clear preserves integer values\n", channels);
}

void partial_depth_clear(bool separate_encoders) {
    auto depth = texture(At1HalTextureFormat_Depth32Float,
                         At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_CopySrc);
    auto depth_view = at1HalTextureCreateView(depth, nullptr);
    assert(depth_view);
    auto ds = AT1_HAL_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    ds.view = depth_view;
    ds.depthLoadOp = At1HalLoadOp_Clear;
    ds.depthStoreOp = At1HalStoreOp_Discard;
    ds.depthClearValue = .75f;
    auto desc = AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
    desc.depthStencilAttachment = &ds;
    auto encoder = at1HalBeginEncoding(device, nullptr);
    auto pass = at1HalEncoderBeginRenderPass(encoder, &desc);
    assert(pass);
    at1HalRenderPassEnd(pass);
    at1HalRenderPassRelease(pass);
    if (separate_encoders) {
        submit(encoder);
        encoder = at1HalBeginEncoding(device, nullptr);
    }

    // The smaller color attachment restricts the render area. A depth clear
    // now overwrites only this rectangle; discarded texels outside it are zero.
    auto small_desc = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    small_desc.size = {width / 2, height / 2, 1};
    small_desc.format = At1HalTextureFormat_RGBA8Unorm;
    small_desc.usage = At1HalTextureUsage_RenderAttachment;
    auto small = at1HalDeviceCreateTexture(device, &small_desc);
    assert(small);
    auto small_view = at1HalTextureCreateView(small, nullptr);
    assert(small_view);
    auto color = AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view = small_view;
    color.loadOp = At1HalLoadOp_Clear;
    color.storeOp = At1HalStoreOp_Store;
    desc.colorAttachmentCount = 1;
    desc.colorAttachments = &color;
    ds.depthStoreOp = At1HalStoreOp_Store;
    ds.depthClearValue = .25f;
    pass = at1HalEncoderBeginRenderPass(encoder, &desc);
    assert(pass);
    at1HalRenderPassEnd(pass);
    at1HalRenderPassRelease(pass);
    at1HalTextureViewRelease(small_view);
    at1HalTextureRelease(small);
    at1HalTextureViewRelease(depth_view);
    const auto pixels = readback(encoder, depth);
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            float value{};
            std::memcpy(&value, pixels[y * width + x].data(), sizeof(value));
            const float expected = x < width / 2 && y < height / 2 ? .25f : 0.f;
            if (value != expected) {
                std::fprintf(stderr, "partial depth clear separate=%u (%u,%u): got %g, expected %g\n",
                             separate_encoders, x, y, value, expected);
                std::abort();
            }
        }
    }
    std::printf("PASS partial depth clear initializes discarded texels outside render area (separate=%u)\n",
                separate_encoders);
}

void partial_resolve_output() {
    auto target = texture(At1HalTextureFormat_RGBA8Unorm,
                          At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_CopySrc);
    auto view = at1HalTextureCreateView(target, nullptr);
    assert(view);
    auto encoder = at1HalBeginEncoding(device, nullptr);
    color_pass(encoder, view, At1HalLoadOp_Clear, At1HalStoreOp_Discard, {1, 0, 0, 1});

    auto small_desc = AT1_HAL_TEXTURE_DESCRIPTOR_INIT;
    small_desc.size = {width / 2, height / 2, 1};
    small_desc.sampleCount = 4;
    small_desc.format = At1HalTextureFormat_RGBA8Unorm;
    small_desc.usage = At1HalTextureUsage_RenderAttachment;
    auto small = at1HalDeviceCreateTexture(device, &small_desc);
    assert(small);
    auto small_view = at1HalTextureCreateView(small, nullptr);
    assert(small_view);
    auto color = AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view = small_view;
    color.resolveTarget = view;
    color.loadOp = At1HalLoadOp_Clear;
    color.storeOp = At1HalStoreOp_Discard;
    color.clearValue = {0, 1, 0, 1};
    auto desc = AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachmentCount = 1;
    desc.colorAttachments = &color;
    auto pass = at1HalEncoderBeginRenderPass(encoder, &desc);
    assert(pass);
    at1HalRenderPassEnd(pass);
    at1HalRenderPassRelease(pass);
    at1HalTextureViewRelease(small_view);
    at1HalTextureRelease(small);
    at1HalTextureViewRelease(view);
    const auto pixels = readback(encoder, target);
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            const Pixel expected = x < width / 2 && y < height / 2 ? Pixel{0, 255, 0, 255} : Pixel{};
            assert(pixels[y * width + x] == expected);
        }
    }
    std::puts("PASS partial MSAA resolve initializes discarded texels outside render area");
}

void discard_output(bool separate_encoders) {
    auto target = texture(At1HalTextureFormat_RGBA8Unorm,
                          At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_CopySrc);
    auto view = at1HalTextureCreateView(target, nullptr);
    auto encoder = at1HalBeginEncoding(device, nullptr);
    color_pass(encoder, view, At1HalLoadOp_Clear, At1HalStoreOp_Discard, {1, 0, 0, 1});
    if (separate_encoders) {
        submit(encoder);
        encoder = at1HalBeginEncoding(device, nullptr);
    }
    color_pass(encoder, view, At1HalLoadOp_Load, At1HalStoreOp_Store);
    at1HalTextureViewRelease(view);
    const Pixel discarded{};
    for (auto pixel : readback(encoder, target)) assert(pixel == discarded);
    std::puts(separate_encoders ? "PASS discarded color after queue submission"
                                : "PASS discarded color within one encoder");
}

void aliased_attachments() {
    auto target = texture(At1HalTextureFormat_RGBA8Unorm,
                          At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_CopySrc);
    auto first = at1HalTextureCreateView(target, nullptr);
    auto second = at1HalTextureCreateView(target, nullptr);
    assert(first && second);
    auto encoder = at1HalBeginEncoding(device, nullptr);
    color_pass(encoder, first, At1HalLoadOp_Clear, At1HalStoreOp_Store, {1, 0, 0, 1});
    submit(encoder);

    std::array<At1HalRenderPassColorAttachment, 2> colors{
        AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT, AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT};
    colors[0].view = first;
    colors[1].view = second;
    for (auto &color : colors) {
        color.loadOp = At1HalLoadOp_Clear;
        color.storeOp = At1HalStoreOp_Store;
        color.clearValue = {0, 1, 0, 1};
    }
    auto desc = AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachmentCount = colors.size();
    desc.colorAttachments = colors.data();
    encoder = at1HalBeginEncoding(device, nullptr);
    const auto before = errors;
    assert(!at1HalEncoderBeginRenderPass(encoder, &desc) && errors == before + 1);
    assert(!at1HalEncoderFinish(encoder, nullptr) && errors == before + 2);
    errors = before;
    at1HalEncoderRelease(encoder);
    at1HalTextureViewRelease(second);
    at1HalTextureViewRelease(first);
    const Pixel red{255, 0, 0, 255};
    for (auto pixel : readback(at1HalBeginEncoding(device, nullptr), target)) assert(pixel == red);
    std::puts("PASS aliased clear attachments are rejected without altering pixels");
}

void dynamic_binding_lifetime() {
    auto shader_desc = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    shader_desc.code = text(R"(
@group(0) @binding(0) var<uniform> tint: vec4f;
@vertex fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
    let positions = array(vec2f(-1, -1), vec2f(3, -1), vec2f(-1, 3));
    return vec4f(positions[i], 0, 1);
}
@fragment fn fs() -> @location(0) vec4f { return tint; }
)");
    auto module = at1HalCompileShader(device, &shader_desc);
    assert(module);
    auto binding = AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT;
    binding.visibility = At1HalShaderStage_Fragment;
    binding.buffer.type = At1HalBufferBindingType_Uniform;
    binding.buffer.hasDynamicOffset = true;
    binding.buffer.minBindingSize = 4 * sizeof(float);
    auto bindings_desc = AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    bindings_desc.entryCount = 1;
    bindings_desc.entries = &binding;
    auto bindings = at1HalDeviceCreateBindGroupLayout(device, &bindings_desc);
    assert(bindings);
    auto layout_desc = AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    layout_desc.bindGroupLayoutCount = 1;
    layout_desc.bindGroupLayouts = &bindings;
    auto color_target = AT1_HAL_COLOR_TARGET_STATE_INIT;
    color_target.format = At1HalTextureFormat_RGBA8Unorm;
    auto fragment = AT1_HAL_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = text("fs");
    fragment.targetCount = 1;
    fragment.targets = &color_target;
    auto pipeline_desc = AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pipeline_desc.vertex.module = module;
    pipeline_desc.vertex.entryPoint = text("vs");
    pipeline_desc.fragment = &fragment;
    std::array<At1HalRenderPipeline, 2> pipelines{};
    for (auto &render : pipelines) {
        // Distinct compatible layouts preserve the binding's existing lifetime
        // while the recorder reapplies its dynamic descriptor offsets.
        pipeline_desc.layout = at1HalDeviceCreatePipelineLayout(device, &layout_desc);
        assert(pipeline_desc.layout);
        render = at1HalDeviceCreateRenderPipeline(device, &pipeline_desc);
        assert(render);
        at1HalPipelineLayoutRelease(pipeline_desc.layout);
    }
    at1HalShaderModuleRelease(module);

    auto limits = AT1_HAL_LIMITS_INIT;
    assert(at1HalDeviceGetLimits(device, &limits) == At1HalStatus_Success);
    const std::uint32_t stride = limits.minUniformBufferOffsetAlignment;
    assert(stride >= 4 * sizeof(float));
    constexpr std::array<std::array<float, 4>, 6> palette{{
        {1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1},
        {1, 1, 1, 1}, {0, 1, 1, 1}, {1, 0, 1, 1},
    }};
    std::vector<std::uint8_t> bytes(palette.size() * stride);
    for (unsigned i = 0; i < palette.size(); ++i)
        std::memcpy(bytes.data() + i * stride, palette[i].data(), sizeof(palette[i]));
    auto uniform = buffer(bytes.size(), At1HalBufferUsage_Uniform, bytes.data());
    std::array<At1HalBindGroup, 2> groups{};
    for (unsigned i = 0; i < groups.size(); ++i) {
        auto entry = AT1_HAL_BIND_GROUP_ENTRY_INIT;
        entry.buffer = uniform;
        entry.offset = i * 4 * stride;
        entry.size = sizeof(palette[0]);
        auto desc = AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
        desc.layout = bindings;
        desc.entryCount = 1;
        desc.entries = &entry;
        groups[i] = at1HalDeviceCreateBindGroup(device, &desc);
        assert(groups[i]);
    }
    at1HalBufferRelease(uniform);
    at1HalBindGroupLayoutRelease(bindings);
    auto target = texture(At1HalTextureFormat_RGBA8Unorm,
                         At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_CopySrc);
    auto view = at1HalTextureCreateView(target, nullptr);
    assert(view);
    auto encoder = at1HalBeginEncoding(device, nullptr);
    auto color = AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view = view;
    color.loadOp = At1HalLoadOp_Clear;
    color.storeOp = At1HalStoreOp_Store;
    auto pass_desc = AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
    pass_desc.colorAttachmentCount = 1;
    pass_desc.colorAttachments = &color;
    auto pass = at1HalEncoderBeginRenderPass(encoder, &pass_desc);
    assert(pass);
    // Repeated bindings, offset-only changes and pipeline changes with an
    // identical binding all have to preserve the intended column color.
    constexpr std::array<unsigned, width> choices{0, 0, 1, 1, 4, 5, 3, 0};
    constexpr std::array<unsigned, width> pipeline_choices{0, 0, 0, 1, 0, 1, 0, 0};
    for (unsigned x = 0; x < width; ++x) {
        At1HalRenderDrawState draw{};
        draw.setPipeline = draw.setScissor = true;
        draw.pipeline = pipelines[pipeline_choices[x]];
        draw.groupMask = 1;
        draw.groups[0].group = groups[choices[x] / 4];
        draw.groups[0].offsetCount = 1;
        draw.groups[0].offsets[0] = (choices[x] % 4) * stride;
        draw.scissor[0] = x;
        draw.scissor[2] = 1;
        draw.scissor[3] = height;
        at1HalRenderPassDrawWithState(pass, &draw, 3, 1, 0, 0);
    }
    at1HalRenderPassEnd(pass);
    at1HalRenderPassRelease(pass);
    for (auto render : pipelines) at1HalRenderPipelineRelease(render);
    for (auto group : groups) at1HalBindGroupRelease(group);
    at1HalTextureViewRelease(view);
    const auto pixels = readback(encoder, target);
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            for (unsigned channel = 0; channel < 4; ++channel)
                assert(pixels[y * width + x][channel] == palette[choices[x]][channel] * 255);
        }
    }
    std::puts("PASS dynamic offsets, compatible layout changes and rebound groups survive caller release");
}

void unused_attachment_binding() {
    auto shader_desc = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
    shader_desc.code = text(R"(
@group(0) @binding(0) var color_input: texture_2d<f32>;
@group(0) @binding(1) var other_input: texture_2d<f32>;
@vertex fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
    let positions = array(vec2f(-1, -1), vec2f(3, -1), vec2f(-1, 3));
    return vec4f(positions[i], 0, 1);
}
fn read_color(p: vec2i) -> vec4f { return textureLoad(color_input, p, 0); }
@fragment fn used(@builtin(position) p: vec4f) -> @location(0) vec4f {
    return read_color(vec2i(p.xy));
}
@fragment fn unused(@builtin(position) p: vec4f) -> @location(0) vec4f {
    return textureLoad(other_input, vec2i(p.xy), 0);
}
)");
    auto module = at1HalCompileShader(device, &shader_desc);
    assert(module);

    std::array<At1HalBindGroupLayoutEntry, 2> slots{
        AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT, AT1_HAL_BIND_GROUP_LAYOUT_ENTRY_INIT};
    for (unsigned i = 0; i < slots.size(); ++i) {
        slots[i].binding = i;
        slots[i].visibility = At1HalShaderStage_Fragment;
        slots[i].texture.sampleType = At1HalTextureSampleType_Float;
        slots[i].texture.viewDimension = At1HalTextureViewDimension_2D;
    }
    auto bindings_desc = AT1_HAL_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    bindings_desc.entryCount = slots.size();
    bindings_desc.entries = slots.data();
    auto bindings = at1HalDeviceCreateBindGroupLayout(device, &bindings_desc);
    assert(bindings);
    auto layout_desc = AT1_HAL_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    layout_desc.bindGroupLayoutCount = 1;
    layout_desc.bindGroupLayouts = &bindings;
    auto layout = at1HalDeviceCreatePipelineLayout(device, &layout_desc);
    assert(layout);

    auto color_target = AT1_HAL_COLOR_TARGET_STATE_INIT;
    color_target.format = At1HalTextureFormat_RGBA8Unorm;
    auto fragment = AT1_HAL_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = text("used");
    fragment.targetCount = 1;
    fragment.targets = &color_target;
    auto pipeline_desc = AT1_HAL_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pipeline_desc.layout = layout;
    pipeline_desc.vertex.module = module;
    pipeline_desc.vertex.entryPoint = text("vs");
    pipeline_desc.fragment = &fragment;
    auto render = at1HalDeviceCreateRenderPipeline(device, &pipeline_desc);
    assert(render);

    constexpr auto usage = At1HalTextureUsage_RenderAttachment | At1HalTextureUsage_TextureBinding;
    auto input = texture(At1HalTextureFormat_RGBA8Unorm, usage);
    auto second_input = texture(At1HalTextureFormat_RGBA8Unorm, usage);
    auto target = texture(At1HalTextureFormat_RGBA8Unorm, usage | At1HalTextureUsage_CopySrc);
    auto input_view = at1HalTextureCreateView(input, nullptr);
    auto second_view = at1HalTextureCreateView(second_input, nullptr);
    auto target_view = at1HalTextureCreateView(target, nullptr);
    assert(input_view && second_view && target_view);
    std::array<At1HalBindGroupEntry, 2> entries{AT1_HAL_BIND_GROUP_ENTRY_INIT, AT1_HAL_BIND_GROUP_ENTRY_INIT};
    entries[0].binding = 0;
    entries[0].textureView = input_view;
    entries[1].binding = 1;
    entries[1].textureView = target_view;
    auto group_desc = AT1_HAL_BIND_GROUP_DESCRIPTOR_INIT;
    group_desc.layout = bindings;
    group_desc.entryCount = entries.size();
    group_desc.entries = entries.data();
    auto group = at1HalDeviceCreateBindGroup(device, &group_desc);
    entries[0].textureView = second_view;
    auto second_group = at1HalDeviceCreateBindGroup(device, &group_desc);
    assert(group && second_group);
    at1HalShaderModuleRelease(module);
    at1HalPipelineLayoutRelease(layout);
    at1HalBindGroupLayoutRelease(bindings);

    auto encoder = at1HalBeginEncoding(device, nullptr);
    color_pass(encoder, input_view, At1HalLoadOp_Clear, At1HalStoreOp_Store, {0, 1, 0, 1});
    color_pass(encoder, second_view, At1HalLoadOp_Clear, At1HalStoreOp_Store, {0, 0, 1, 1});
    auto color = AT1_HAL_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view = target_view;
    color.loadOp = At1HalLoadOp_Clear;
    color.storeOp = At1HalStoreOp_Store;
    color.clearValue = {1, 0, 0, 1};
    auto pass_desc = AT1_HAL_RENDER_PASS_DESCRIPTOR_INIT;
    pass_desc.colorAttachmentCount = 1;
    pass_desc.colorAttachments = &color;
    auto pass = at1HalEncoderBeginRenderPass(encoder, &pass_desc);
    assert(pass);
    At1HalRenderDrawState draw{};
    draw.setPipeline = draw.setScissor = true;
    draw.pipeline = render;
    draw.groupMask = 1;
    draw.groups[0].group = group;
    draw.scissor[2] = width / 2;
    draw.scissor[3] = height;
    at1HalRenderPassDrawWithState(pass, &draw, 3, 1, 0, 0);
    draw.setPipeline = false;
    draw.groups[0].group = second_group;
    draw.scissor[0] = width / 2;
    at1HalRenderPassDrawWithState(pass, &draw, 3, 1, 0, 0);
    at1HalRenderPassEnd(pass);
    at1HalRenderPassRelease(pass);
    at1HalRenderPipelineRelease(render);
    at1HalBindGroupRelease(group);
    at1HalBindGroupRelease(second_group);
    at1HalTextureViewRelease(input_view);
    at1HalTextureViewRelease(second_view);
    at1HalTextureViewRelease(target_view);
    at1HalTextureRelease(input);
    at1HalTextureRelease(second_input);
    const Pixel green{0, 255, 0, 255}, blue{0, 0, 255, 255};
    const auto pixels = readback(encoder, target);
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            assert(pixels[y * width + x] == (x < width / 2 ? green : blue));
        }
    }
    std::puts("PASS sampled binding switch preserves earlier color with an unused attachment alias");
}
}
int main(int argc, char **argv){
    const bool cache_probe = argc == 2 && std::strcmp(argv[1], "vulkan-cache") == 0;
    assert(argc == 1 || cache_probe);
    assert(at1HalAbiVersion()==3);
    auto instance=at1HalCreateContext(nullptr);assert(instance);
    At1HalAdapter adapter{};auto options=AT1_HAL_ADAPTER_OPTIONS_INIT;
    options.backendType=At1HalBackendType_Vulkan;
    options.forceFallbackAdapter = cache_probe;
    adapter = at1HalSelectAdapter(instance,&options);assert(adapter);
    auto info = AT1_HAL_ADAPTER_INFO_INIT;
    assert(at1HalAdapterGetInfo(adapter, &info) == At1HalStatus_Success);
    assert(info.backendType == options.backendType);
    if (cache_probe) assert(info.adapterType == At1HalAdapterType_CPU);
    std::printf("Adapter: %.*s (%.*s) on %s\n", int(info.device.length), info.device.data,
                int(info.description.length), info.description.data, "Vulkan");
    at1HalAdapterInfoFreeMembers(info);
    const bool dual=at1HalAdapterHasFeature(adapter,At1HalFeatureName_DualSourceBlending);
    auto desc=AT1_HAL_DEVICE_DESCRIPTOR_INIT;At1HalFeatureName feature=At1HalFeatureName_DualSourceBlending;
    if(dual){desc.requiredFeatureCount=1;desc.requiredFeatures=&feature;}
    desc.uncapturedErrorCallbackInfo.callback=[](const At1HalDevice*,At1HalErrorType,At1HalStringView message,void*){++errors;std::fprintf(stderr,"HAL error: %.*s\n",int(message.length),message.data);};
    device = at1HalOpenDevice(adapter,&desc);assert(device);queue=at1HalDeviceGetQueue(device);assert(queue);
    namespace cache = ps2::renderer::gpu::vulkan_pipeline_cache;
    const bool save_cache = cache_probe && cache::enable(device);
    if (cache_probe) {
        static constexpr char wgsl[] = "@compute @workgroup_size(1) fn run() {}";
        auto shader = AT1_HAL_SHADER_MODULE_DESCRIPTOR_INIT;
        shader.code = {wgsl, sizeof(wgsl) - 1};
        const auto module = at1HalCompileShader(device, &shader);
        assert(module);
        auto pipeline = AT1_HAL_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        pipeline.compute.module = module;
        pipeline.compute.entryPoint = {"run", 3};
        const auto compute = at1HalDeviceCreateComputePipeline(device, &pipeline);
        assert(compute);
        at1HalComputePipelineRelease(compute);
        at1HalShaderModuleRelease(module);
    }
    color_output(false);color_output(false,1);if(dual)color_output(true);else std::puts("SKIP dual-source blend: adapter lacks feature");
    stencil_output();blend_default();stencil_output(true);override_output();stage_reuse_output();
    integer_mask_after_depth(false);integer_mask_after_depth(true);
    partial_depth_clear(false);partial_depth_clear(true);partial_resolve_output();
    integer_clear_output(At1HalTextureFormat_RG32Uint,2);integer_clear_output(At1HalTextureFormat_RGBA32Uint,4);
    discard_output(false);discard_output(true);aliased_attachments();dynamic_binding_lifetime();unused_attachment_binding();whole_mip_chain();
    at1HalDevicePoll(device,true,nullptr);assert(!errors);
    if (save_cache) cache::save(device);
    at1HalQueueRelease(queue);at1HalDeviceRelease(device);at1HalAdapterRelease(adapter);at1HalContextRelease(instance);
}
