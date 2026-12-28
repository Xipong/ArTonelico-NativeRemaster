// Readbacks exercise the exact C entrypoints used by PLAYER, linked only to Vulkan.
#include <at1/vulkan.h>
#include "../../native_pipeline_layout.hpp"
#include "vulkan_pipeline_cache.hpp"
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <memory>
#include <string>
#include <vector>

namespace {
constexpr unsigned width=8,height=4,pitch=256;
using Pixel=std::array<std::uint8_t,4>;
At1VkStringView text(const char *value){return {value,std::strlen(value)};}
At1VkDevice device{};
At1VkSubmissionIndex last_submission{};
unsigned errors{};
std::unique_ptr<vulkan_test::NativePipelineLayout> tint_layout;

At1VkBuffer buffer(std::uint64_t size,At1VkBufferUsage usage,const void *data=nullptr,At1VkMemory memory=At1VkMemory_Device){
    auto d=AT1_VK_BUFFER_DESCRIPTOR_INIT;
    d.size=size;d.usage=usage;d.memory=data ? At1VkMemory_Upload : memory;
    auto result=at1VkDeviceCreateBuffer(device,&d);assert(result);
    if(data){auto out=at1VkBufferHostPointer(result);assert(out);std::memcpy(out,data,size);assert(at1VkBufferFlush(result,0,size));}
    return result;
}
At1VkTexture texture(At1VkTextureFormat format,At1VkTextureUsage usage){
    auto d=AT1_VK_TEXTURE_DESCRIPTOR_INIT;d.size={width,height,1};d.format=format;d.usage=usage;
    auto result=at1VkDeviceCreateTexture(device,&d);assert(result);return result;
}
At1VkShaderModule shader(bool dual){
    auto result=at1VkLoadShaderProgram(device,dual?At1VkShaderProgram_FixtureTintDual:At1VkShaderProgram_FixtureTint);
    assert(result);return result;
}
At1VkRenderPipeline pipeline(At1VkShaderModule module,bool dual,int stencil_mode=0,bool constant_blend=false,unsigned vertex_slot=0){
    auto attribute=AT1_VK_VERTEX_ATTRIBUTE_INIT;attribute.format=At1VkTextureFormat_RG32Float;
    std::array<At1VkVertexBufferLayout,2> vertices{AT1_VK_VERTEX_BUFFER_LAYOUT_INIT,AT1_VK_VERTEX_BUFFER_LAYOUT_INIT};
    assert(vertex_slot<vertices.size());
    vertices[vertex_slot].arrayStride=2*sizeof(float);vertices[vertex_slot].attributeCount=1;vertices[vertex_slot].attributes=&attribute;
    auto target=AT1_VK_COLOR_TARGET_STATE_INIT;target.format=At1VkTextureFormat_RGBA8Unorm;
    auto blend=AT1_VK_BLEND_STATE_INIT;
    if(dual){blend.color.srcFactor=At1VkBlendFactor_Src1;blend.color.dstFactor=At1VkBlendFactor_OneMinusSrc1;target.blend=&blend;}
    if(constant_blend){blend.color.srcFactor=At1VkBlendFactor_Constant;blend.color.dstFactor=At1VkBlendFactor_OneMinusConstant;target.blend=&blend;}
    if(stencil_mode==1)target.writeMask=At1VkColorWriteMask_None;
    auto fragment=AT1_VK_FRAGMENT_STATE_INIT;fragment.module=module;fragment.entryPoint=text("fs");fragment.targetCount=1;fragment.targets=&target;
    auto depth=AT1_VK_DEPTH_STENCIL_STATE_INIT;depth.format=At1VkTextureFormat_Depth24PlusStencil8;depth.depthWriteEnabled=AT1_VK_FALSE;depth.depthCompare=At1VkCompareFunction_Always;
    depth.stencilFront.compare=stencil_mode==1?At1VkCompareFunction_Always:At1VkCompareFunction_Equal;
    depth.stencilFront.passOp=stencil_mode==1?At1VkStencilOperation_Replace:At1VkStencilOperation_Keep;depth.stencilBack=depth.stencilFront;
    depth.stencilReadMask=depth.stencilWriteMask=0xff;
    auto desc=AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
    desc.vertex.module=module;desc.vertex.entryPoint=text("vs");desc.vertex.bufferCount=vertex_slot+1;desc.vertex.buffers=vertices.data();desc.fragment=&fragment;
    if(stencil_mode)desc.depthStencil=&depth;
    desc.layout=tint_layout->value;
    auto result=at1VkDeviceCreateRenderPipeline(device,&desc);assert(result);return result;
}
At1VkDescriptorSet binding(const std::array<float,4>&color){
    auto data=buffer(sizeof(color),At1VkBufferUsage_Uniform,color.data());
    const auto layout=tint_layout->groups[0];
    auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entry.binding=3;entry.buffer=data;entry.size=sizeof(color);
    auto d=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;d.layout=layout;d.entryCount=1;d.entries=&entry;
    auto result=at1VkDeviceCreateDescriptorSet(device,&d);assert(result);
    at1VkBufferRelease(data);return result;
}
const std::uint8_t *read_host(At1VkBuffer buffer,std::uint64_t bytes) {
    assert(last_submission);
    at1VkDevicePoll(device,true,&last_submission);
    assert(at1VkBufferInvalidate(buffer,0,bytes));
    const auto *data=static_cast<const std::uint8_t *>(at1VkBufferHostPointer(buffer));
    assert(data);return data;
}
std::array<Pixel,width*height> readback(At1VkEncoder encoder,At1VkTexture target){
    auto read=buffer(pitch*height,At1VkBufferUsage_CopyDst,nullptr,At1VkMemory_Readback);
    auto src=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;src.texture=target;
    auto dst=AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;dst.buffer=read;dst.layout.bytesPerRow=pitch;dst.layout.rowsPerImage=height;
    const At1VkExtent3D extent{width,height,1};at1VkEncoderCopyTextureToBuffer(encoder,&src,&dst,&extent);
    auto commands=at1VkEncoderFinish(encoder);assert(commands);
    at1VkEncoderRelease(encoder);at1VkTextureRelease(target);
    last_submission=at1VkSubmit(device,1,&commands);at1VkCommandBufferRelease(commands);
    const auto *data=read_host(read,pitch*height);
    std::array<Pixel,width*height> pixels{};
    for(unsigned y=0;y<height;++y)std::memcpy(pixels.data()+y*width,data+y*pitch,width*4);
    at1VkBufferRelease(read);return pixels;
}
void ordered_color_attachment(bool integer) {
    if(!at1VkDeviceHasFeature(device,At1VkFeatureName_OrderedColorAttachmentRead))return;
    const auto program=integer?At1VkShaderProgram_FixtureLocalInteger:At1VkShaderProgram_FixtureLocalColor;
    const auto vs=at1VkLoadShaderProgram(device,program);
    const auto fs=at1VkLoadShaderProgram(device,program);
    assert(vs && fs);
    const vulkan_test::NativePipelineLayout layout(device,{{vulkan_test::binding(0,At1VkDescriptor_InputAttachment,At1VkShaderStage_Fragment)}});
    auto color=AT1_VK_COLOR_TARGET_STATE_INIT;
    color.format=integer ? At1VkTextureFormat_R32Uint : At1VkTextureFormat_RGBA8Unorm;
    auto fragment=AT1_VK_FRAGMENT_STATE_INIT;
    fragment.module=fs;fragment.entryPoint=text("blend");fragment.targetCount=1;fragment.targets=&color;
    auto pd=AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pd.layout=layout.value;pd.vertex.module=vs;pd.vertex.entryPoint=text("vertex");pd.fragment=&fragment;
    const auto matching=color.format;
    color.format=integer ? At1VkTextureFormat_RGBA8Unorm : At1VkTextureFormat_R32Uint;
    const auto previous_errors=errors;
    assert(!at1VkDeviceCreateRenderPipeline(device,&pd) && errors>previous_errors);
    errors=previous_errors;
    color.format=matching;
    const auto pipeline=at1VkDeviceCreateRenderPipeline(device,&pd);assert(pipeline);
    const auto target=texture(color.format,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_InputAttachment|
        At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopySrc);
    auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entry.binding=0;entry.textureView=target;
    auto gd=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;gd.layout=layout.groups[0];gd.entryCount=1;gd.entries=&entry;
    const auto group=at1VkDeviceCreateDescriptorSet(device,&gd);assert(group);
    auto attachment=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;attachment.view=target;
    attachment.loadOp=At1VkLoadOp_Clear;attachment.storeOp=At1VkStoreOp_Store;
    auto pass_desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;pass_desc.colorAttachmentCount=1;pass_desc.colorAttachments=&attachment;
    const auto encoder=at1VkBeginEncoding(device);
    const auto pass=at1VkEncoderBeginColorInputPass(encoder,&pass_desc);assert(pass);
    at1VkRenderPassSetPipeline(pass,pipeline);at1VkRenderPassSetDescriptorSet(pass,0,group,0,nullptr);
    at1VkRenderPassDraw(pass,6,1,0,0);
    at1VkRenderPassDraw(pass,3,1,0,0);
    at1VkRenderPassEnd(pass);
    const auto pixels=readback(encoder,target);
    for(const auto &pixel:pixels) {
        if(integer) {
            std::uint32_t word{};
            std::memcpy(&word,pixel.data(),sizeof word);
            assert(word==3u*0x23000107u);
        } else assert((pixel==Pixel{9,15,21,3}));
    }
    at1VkDescriptorSetRelease(group);at1VkRenderPipelineRelease(pipeline);
    at1VkShaderModuleRelease(fs);at1VkShaderModuleRelease(vs);
    std::puts("Ordered local color read: three overlapping triangles accumulate in native primitive order.");
}

void whole_mip_chain(){
    auto desc=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    desc.size={9,5,1};
    desc.mipLevelCount=3;
    desc.format=At1VkTextureFormat_RGBA8Unorm;
    desc.usage=At1VkTextureUsage_CopyDst|At1VkTextureUsage_CopySrc;
    const auto target=at1VkDeviceCreateTexture(device,&desc);assert(target);

    std::array<std::uint32_t,45> base{};
    std::array<std::uint32_t,8> middle{};
    std::array<std::uint32_t,2> small{};
    const std::array<std::span<std::uint32_t>,3> spans{base,middle,small};
    std::array<At1VkRgba8MipData,3> mips{};
    for(unsigned level=0;level<mips.size();++level) {
        const auto words=spans[level];
        for(unsigned i=0;i<words.size();++i)words[i]=0xfe000000u|(level<<16)|(41u*i+3u);
        mips[level]={words.data(),words.size()};
    }
    // A prior queued write ensures the chain also works at a nonzero arena offset.
    auto src=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;src.texture=target;
    const auto layout=AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    const At1VkExtent3D first{9,5,1};
    std::array<std::uint32_t,45> wrong{};
    at1VkUploadTexture(device,&src,wrong.data(),sizeof(wrong),&layout,&first);
    assert(at1VkUploadRgba8MipChain(device,target,static_cast<std::uint32_t>(mips.size()),mips.data()));

    const auto encoder=at1VkBeginEncoding(device);assert(encoder);
    constexpr std::size_t stride=2048, bytes=stride*3;
    const auto read=buffer(bytes,At1VkBufferUsage_CopyDst,nullptr,At1VkMemory_Readback);
    auto dst=AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;dst.buffer=read;
    for(unsigned level=0;level<mips.size();++level) {
        const At1VkExtent3D size{9u>>level,5u>>level,1};
        src.mipLevel=level;
        dst.layout={stride*level,pitch,size.height};
        at1VkEncoderCopyTextureToBuffer(encoder,&src,&dst,&size);
    }
    const auto commands=at1VkEncoderFinish(encoder);assert(commands);
    at1VkEncoderRelease(encoder);
    at1VkTextureRelease(target);
    last_submission=at1VkSubmit(device,1,&commands);assert(last_submission);
    at1VkCommandBufferRelease(commands);
    const auto *pixels=read_host(read,bytes);
    for(unsigned level=0;level<mips.size();++level) {
        const auto w=9u>>level,h=5u>>level;
        for(unsigned y=0;y<h;++y)
            assert(std::memcmp(pixels+stride*level+pitch*y,spans[level].data()+w*y,4*w)==0);
    }

    at1VkBufferRelease(read);
    std::puts("PASS queued full mip chain preserves each mip and write order");
}
At1VkBuffer vertices(){
    // firstVertex=3 skips deliberately degenerate vertices. No COPY_DST usage:
    // Persistently mapped vertex data must be visible to the submitted draw.
    constexpr std::array<float,12> values{0,0,0,0,0,0,-1,-1,3,-1,-1,3};
    return buffer(sizeof(values),At1VkBufferUsage_Vertex,values.data());
}
void color_output(bool dual,unsigned vertex_slot=0){
    auto module=shader(dual);auto render=pipeline(module,dual,0,false,vertex_slot);at1VkShaderModuleRelease(module);
    auto group=binding({1,0,0,1});auto vertex=vertices();
    auto target=texture(At1VkTextureFormat_RGBA8Unorm,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    auto view=at1VkTextureAddRef(target);assert(view);
    auto encoder=at1VkBeginEncoding(device);
    auto color=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;color.view=view;color.loadOp=At1VkLoadOp_Clear;color.storeOp=At1VkStoreOp_Store;color.clearValue={0,0,1,1};
    auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;desc.colorAttachmentCount=1;desc.colorAttachments=&color;
    auto pass=at1VkEncoderBeginRenderPass(encoder,&desc);assert(pass);
    at1VkRenderPassSetPipeline(pass,render);at1VkRenderPassSetDescriptorSet(pass,0,group,0,nullptr);
    // Slot 1 leaves slot 0 entirely unbound: an unused layout must not collapse
    // the authored slot numbers or require a dummy GPU buffer.
    at1VkRenderPassSetVertexBuffer(pass,vertex_slot,vertex,0,AT1_VK_WHOLE_SIZE);at1VkRenderPassDraw(pass,3,1,3,5);
    at1VkRenderPassEnd(pass);
    // Commands retain every referenced object after public handles disappear.
    at1VkRenderPipelineRelease(render);at1VkDescriptorSetRelease(group);at1VkBufferRelease(vertex);at1VkTextureRelease(view);
    auto pixels=readback(encoder,target);
    const Pixel expected=dual?Pixel{64,0,191,255}:Pixel{255,0,0,255};
    for(auto pixel:pixels)if(pixel!=expected){std::fprintf(stderr,"color dual=%u vertex_slot=%u: %u %u %u %u\n",dual,vertex_slot,pixel[0],pixel[1],pixel[2],pixel[3]);std::abort();}
    std::printf("PASS sparse explicit layout + host-upload vertex/uniform + firstVertex/firstInstance + early release%s (vertex slot %u)\n",dual?" + dual-source blend":"",vertex_slot);
}
void blend_default(){
    auto module=shader(false);auto render=pipeline(module,false,0,true);at1VkShaderModuleRelease(module);
    auto group=binding({1,0,0,1});auto vertex=vertices();
    auto target=texture(At1VkTextureFormat_RGBA8Unorm,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    auto view=at1VkTextureAddRef(target);assert(view);
    auto encoder=at1VkBeginEncoding(device);
    auto color=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;color.view=view;color.loadOp=At1VkLoadOp_Clear;color.storeOp=At1VkStoreOp_Store;color.clearValue={0,0,1,1};
    auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;desc.colorAttachmentCount=1;desc.colorAttachments=&color;
    for(unsigned index=0;index<2;++index){
        auto pass=at1VkEncoderBeginRenderPass(encoder,&desc);assert(pass);
        at1VkRenderPassSetPipeline(pass,render);at1VkRenderPassSetDescriptorSet(pass,0,group,0,nullptr);
        if(index==0){const At1VkColor constant{1,1,1,1};at1VkRenderPassSetBlendConstant(pass,&constant);}
        at1VkRenderPassSetVertexBuffer(pass,0,vertex,0,AT1_VK_WHOLE_SIZE);at1VkRenderPassDraw(pass,3,1,3,5);
        at1VkRenderPassEnd(pass);
    }
    at1VkRenderPipelineRelease(render);at1VkDescriptorSetRelease(group);at1VkBufferRelease(vertex);at1VkTextureRelease(view);
    const Pixel blue{0,0,255,255};for(auto pixel:readback(encoder,target))assert(pixel==blue);
    std::puts("PASS blend constant resets to zero for each render pass");
}
void prepared_pair_output(){
    auto module=at1VkLoadShaderProgram(device,At1VkShaderProgram_FixturePreparedPair);assert(module);
    auto render=pipeline(module,false);at1VkShaderModuleRelease(module);auto vertex=vertices();
    auto target=texture(At1VkTextureFormat_RGBA8Unorm,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    auto view=at1VkTextureAddRef(target);assert(view);
    auto encoder=at1VkBeginEncoding(device);
    auto color=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;color.view=view;color.loadOp=At1VkLoadOp_Clear;color.storeOp=At1VkStoreOp_Store;color.clearValue={0,0,1,1};
    auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;desc.colorAttachmentCount=1;desc.colorAttachments=&color;
    auto pass=at1VkEncoderBeginRenderPass(encoder,&desc);assert(pass);
    at1VkRenderPassSetPipeline(pass,render);at1VkRenderPassSetVertexBuffer(pass,0,vertex,0,AT1_VK_WHOLE_SIZE);at1VkRenderPassDraw(pass,3,1,3,5);
    at1VkRenderPassEnd(pass);
    at1VkRenderPipelineRelease(render);at1VkBufferRelease(vertex);at1VkTextureRelease(view);
    const Pixel red{255,0,0,255};for(auto pixel:readback(encoder,target))assert(pixel==red);
    std::puts("PASS independent prepared vertex/fragment stages");
}
void stage_reuse_output(bool native_raster) {
    const auto module=at1VkLoadShaderProgram(device,At1VkShaderProgram_FixtureStageReuse);assert(module);
    // The same code can be used with an extra, unused descriptor set.
    auto group_desc = AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
    const auto group = at1VkDeviceCreateDescriptorSetLayout(device, &group_desc);assert(group);
    auto layout_desc = AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    layout_desc.descriptorSetLayoutCount = 1;layout_desc.descriptorSetLayouts = &group;
    if (native_raster) layout_desc.pushConstantBytes = AT1_VK_RASTER_PARAMETER_WORDS * sizeof(std::uint32_t);
    const auto layout = at1VkDeviceCreatePipelineLayout(device, &layout_desc);assert(layout);
    struct Variant {
        double vertex, fragment;
        const char *entry;
        Pixel expected;
        At1VkCullMode cull = At1VkCullMode_None;
        At1VkFrontFace front = At1VkFrontFace_CCW;
    };
    const std::array<Variant, 9> variants{{
        {1,0,"fs",{255,0,0,255}},
        {0,1,"fs",{0,255,0,255}},
        {1,0,"fs",{255,0,0,255}},
        {0,1,"fs",{0,255,0,255}},
        {0,0,"fs",{0,0,0,255}},
        {1,0,"blue",{0,0,255,255}},
        {1,0,"fs",{255,255,255,255},At1VkCullMode_Front},
        {1,0,"fs",{255,0,0,255},At1VkCullMode_Back},
        {1,0,"fs",{255,0,0,255},At1VkCullMode_Front,At1VkFrontFace_CW},
    }};
    std::array<At1VkRenderPipeline, variants.size()> pipelines{};
    for (unsigned i = 0; i < variants.size(); ++i) {
        const auto &variant = variants[i];
        auto target = AT1_VK_COLOR_TARGET_STATE_INIT;target.format = At1VkTextureFormat_RGBA8Unorm;
        auto fragment = AT1_VK_FRAGMENT_STATE_INIT;
        fragment.module=module;fragment.entryPoint=text(std::strcmp(variant.entry,"blue")==0?"blue":variant.fragment!=0?"fs_1":"fs_0");
        fragment.targetCount = 1;fragment.targets = &target;
        auto desc = AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
        desc.vertex.module=module;desc.vertex.entryPoint=text(variant.vertex!=0?"vs_1":"vs_0");desc.fragment=&fragment;
        desc.layout = layout;
        desc.nativeRaster = native_raster;
        desc.primitive.cullMode = variant.cull;
        desc.primitive.frontFace = variant.front;
        pipelines[i] = at1VkDeviceCreateRenderPipeline(device, &desc);assert(pipelines[i]);
    }
    at1VkShaderModuleRelease(module);
    at1VkPipelineLayoutRelease(layout);at1VkDescriptorSetLayoutRelease(group);
    for (unsigned i = 0; i < pipelines.size(); ++i) {
        const auto target = texture(At1VkTextureFormat_RGBA8Unorm, At1VkTextureUsage_ColorAttachment | At1VkTextureUsage_CopySrc);
        const auto view = at1VkTextureAddRef(target);assert(view);
        const auto encoder = at1VkBeginEncoding(device);assert(encoder);
        auto color = AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = view;color.loadOp = At1VkLoadOp_Clear;color.storeOp = At1VkStoreOp_Store;color.clearValue = {1,1,1,1};
        auto pass_desc = AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
        pass_desc.colorAttachmentCount = 1;pass_desc.colorAttachments = &color;
        const auto pass = at1VkEncoderBeginRenderPass(encoder, &pass_desc);assert(pass);
        at1VkRenderPassSetPipeline(pass, pipelines[i]);at1VkRenderPassDraw(pass, 3, 1, 0, 0);
        at1VkRenderPassEnd(pass);
        at1VkRenderPipelineRelease(pipelines[i]);at1VkTextureRelease(view);
        for (const auto pixel : readback(encoder, target)) assert(pixel == variants[i].expected);
    }
    std::printf("PASS %s shader stages preserve culling, prepared stage profiles after module release\n",
                native_raster ? "native raster" : "ordinary");
}
void stencil_output(bool default_reference=false){
    auto module=shader(false);auto write=pipeline(module,false,1), test=pipeline(module,false,2);at1VkShaderModuleRelease(module);
    auto group=binding({0,1,0,1}), checked=binding({0,1,0,1});auto vertex=vertices();
    auto target=texture(At1VkTextureFormat_RGBA8Unorm,At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    auto depth=texture(At1VkTextureFormat_Depth24PlusStencil8,At1VkTextureUsage_DepthStencilAttachment);
    auto view=at1VkTextureAddRef(target), depth_view=at1VkTextureAddRef(depth);assert(view&&depth_view);
    auto encoder=at1VkBeginEncoding(device);
    auto color=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;color.view=view;color.loadOp=At1VkLoadOp_Clear;color.storeOp=At1VkStoreOp_Store;color.clearValue={0,0,1,1};
    auto ds=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;ds.view=depth_view;ds.depthLoadOp=At1VkLoadOp_Clear;ds.depthStoreOp=At1VkStoreOp_Store;ds.depthClearValue=1;ds.stencilLoadOp=At1VkLoadOp_Clear;ds.stencilStoreOp=At1VkStoreOp_Store;
    auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;desc.colorAttachmentCount=1;desc.colorAttachments=&color;desc.depthStencilAttachment=&ds;
    auto pass=at1VkEncoderBeginRenderPass(encoder,&desc);assert(pass);
    at1VkRenderPassSetPipeline(pass,write);at1VkRenderPassSetDescriptorSet(pass,0,group,0,nullptr);at1VkRenderPassSetStencilReference(pass,3);
    at1VkRenderPassSetScissorRect(pass,0,0,width/2,height);at1VkRenderPassSetVertexBuffer(pass,0,vertex,0,AT1_VK_WHOLE_SIZE);at1VkRenderPassDraw(pass,3,1,3,5);
    if(default_reference){
        at1VkRenderPassEnd(pass);
        color.loadOp=At1VkLoadOp_Load;ds.depthLoadOp=At1VkLoadOp_Load;ds.stencilLoadOp=At1VkLoadOp_Load;
        pass=at1VkEncoderBeginRenderPass(encoder,&desc);assert(pass);
        at1VkRenderPassSetVertexBuffer(pass,0,vertex,0,AT1_VK_WHOLE_SIZE);
    }
    at1VkRenderPassSetPipeline(pass,test);at1VkRenderPassSetDescriptorSet(pass,0,checked,0,nullptr);at1VkRenderPassSetScissorRect(pass,0,0,width,height);at1VkRenderPassDraw(pass,3,1,3,5);
    at1VkRenderPassEnd(pass);
    at1VkRenderPipelineRelease(write);at1VkRenderPipelineRelease(test);at1VkDescriptorSetRelease(group);at1VkDescriptorSetRelease(checked);at1VkBufferRelease(vertex);at1VkTextureRelease(view);at1VkTextureRelease(depth_view);at1VkTextureRelease(depth);
    auto pixels=readback(encoder,target);
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)assert(pixels[y*width+x]==((x<width/2)!=default_reference?Pixel{0,255,0,255}:Pixel{0,0,255,255}));
    std::puts(default_reference?"PASS stencil reference resets to zero for each render pass":"PASS stencil replacement/test, scissor, color write mask and retained attachment lifetime");
}

// A colorless depth draw must not change the write masks of the next MRT.
// This crosses real backend pipeline state with independent RGBA8/R32Uint
// attachments; the masked integer output deliberately differs from its seed.
void integer_mask_after_depth(bool authored) {
    auto module=at1VkLoadShaderProgram(device,At1VkShaderProgram_FixtureMrtDepth);assert(module);
    At1VkColorTargetState targets[]{AT1_VK_COLOR_TARGET_STATE_INIT,AT1_VK_COLOR_TARGET_STATE_INIT};
    targets[0].format=At1VkTextureFormat_RGBA8Unorm;
    targets[1].format=At1VkTextureFormat_R32Uint;targets[1].writeMask=At1VkColorWriteMask_None;
    auto fragment=AT1_VK_FRAGMENT_STATE_INIT;fragment.module=module;fragment.entryPoint=text("color");
    fragment.targetCount=2;fragment.targets=targets;
    auto z=AT1_VK_DEPTH_STENCIL_STATE_INIT;z.format=At1VkTextureFormat_Depth32Float;
    z.depthCompare=At1VkCompareFunction_Always;z.depthWriteEnabled=AT1_VK_FALSE;
    auto pipeline_desc=AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pipeline_desc.vertex.module=module;pipeline_desc.vertex.entryPoint=text("vertex");
    pipeline_desc.fragment=&fragment;pipeline_desc.depthStencil=&z;
    const vulkan_test::NativePipelineLayout layout(device,{});pipeline_desc.layout=layout.value;
    auto color_pipeline=at1VkDeviceCreateRenderPipeline(device,&pipeline_desc);assert(color_pipeline);
    fragment.entryPoint=text("depth");fragment.targetCount=0;fragment.targets=nullptr;
    z.depthWriteEnabled=AT1_VK_TRUE;
    auto depth_pipeline=at1VkDeviceCreateRenderPipeline(device,&pipeline_desc);assert(depth_pipeline);
    at1VkShaderModuleRelease(module);

    constexpr auto usage=At1VkTextureUsage_CopySrc|At1VkTextureUsage_CopyDst;
    auto color=texture(At1VkTextureFormat_RGBA8Unorm,usage|At1VkTextureUsage_ColorAttachment);
    auto integer=texture(At1VkTextureFormat_R32Uint,usage|At1VkTextureUsage_ColorAttachment);
    auto depth=texture(At1VkTextureFormat_Depth32Float,usage|At1VkTextureUsage_DepthStencilAttachment);
    auto color_view=at1VkTextureAddRef(color),integer_view=at1VkTextureAddRef(integer);
    auto depth_view=at1VkTextureAddRef(depth);assert(color_view&&integer_view&&depth_view);
    std::array<unsigned,width*height> raw;raw.fill(0x200000u);
    auto destination=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;destination.texture=integer;
    auto rows=AT1_VK_TEXEL_COPY_BUFFER_LAYOUT_INIT;rows.bytesPerRow=width*4;rows.rowsPerImage=height;
    const At1VkExtent3D extent{width,height,1};
    at1VkUploadTexture(device,&destination,raw.data(),sizeof(raw),&rows,&extent);

    auto encoder=at1VkBeginEncoding(device);
    At1VkRenderPassColorAttachment colors[]{AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
    colors[0].view=color_view;colors[1].view=integer_view;
    for(auto &attachment:colors){attachment.loadOp=At1VkLoadOp_Load;attachment.storeOp=At1VkStoreOp_Store;}
    auto depth_attachment=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;depth_attachment.view=depth_view;
    depth_attachment.depthLoadOp=At1VkLoadOp_Clear;depth_attachment.depthStoreOp=At1VkStoreOp_Store;
    depth_attachment.depthClearValue=.125f;
    auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;desc.colorAttachmentCount=2;desc.colorAttachments=colors;
    desc.depthStencilAttachment=&depth_attachment;
    auto pass=at1VkEncoderBeginRenderPass(encoder,&desc);assert(pass);
    at1VkRenderPassSetScissorRect(pass,0,0,width/2,height);
    at1VkRenderPassSetPipeline(pass,color_pipeline);at1VkRenderPassDraw(pass,3,1,0,0);
    at1VkRenderPassEnd(pass);
    depth_attachment.depthLoadOp=At1VkLoadOp_Load;
    if(authored){
        desc.colorAttachmentCount=0;desc.colorAttachments=nullptr;
        pass=at1VkEncoderBeginRenderPass(encoder,&desc);assert(pass);
        at1VkRenderPassSetPipeline(pass,depth_pipeline);at1VkRenderPassDraw(pass,3,1,0,0);
        at1VkRenderPassEnd(pass);
    }
    desc.colorAttachmentCount=2;desc.colorAttachments=colors;
    pass=at1VkEncoderBeginRenderPass(encoder,&desc);assert(pass);
    at1VkRenderPassSetScissorRect(pass,width/2,0,width/2,height);
    at1VkRenderPassSetPipeline(pass,color_pipeline);at1VkRenderPassDraw(pass,3,1,0,0);
    at1VkRenderPassEnd(pass);
    at1VkTextureRelease(color_view);at1VkTextureRelease(integer_view);at1VkTextureRelease(depth_view);
    at1VkRenderPipelineRelease(color_pipeline);at1VkRenderPipelineRelease(depth_pipeline);
    const auto word=[](const Pixel &pixel){unsigned value;std::memcpy(&value,pixel.data(),4);return value;};
    for(auto pixel:readback(encoder,integer))assert(word(pixel)==0x200000u);
    const Pixel red{255,0,0,255};
    for(auto pixel:readback(at1VkBeginEncoding(device),color))assert(pixel==red);
    for(auto pixel:readback(at1VkBeginEncoding(device),depth))
        assert(word(pixel)==(authored?0x3e000001u:0x3e000000u));
    std::printf("PASS 32 exact RGBA8/R32Uint/Depth32Float samples; masked MRT after %s\n",
                authored?"colorless authored depth":"ordinary color");
}

void submit(At1VkEncoder encoder) {
    auto commands = at1VkEncoderFinish(encoder);
    assert(commands);
    at1VkEncoderRelease(encoder);
    last_submission=at1VkSubmit(device, 1, &commands);
    at1VkCommandBufferRelease(commands);
}

void color_pass(At1VkEncoder encoder, At1VkTexture target, At1VkLoadOp load,
                At1VkStoreOp store, At1VkColor value = {}) {
    auto color = AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view = target;
    color.loadOp = load;
    color.storeOp = store;
    color.clearValue = value;
    auto desc = AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachmentCount = 1;
    desc.colorAttachments = &color;
    auto pass = at1VkEncoderBeginRenderPass(encoder, &desc);
    assert(pass);
    at1VkRenderPassEnd(pass);
}

void integer_clear_output(At1VkTextureFormat format, unsigned channels) {
    auto target = texture(format, At1VkTextureUsage_ColorAttachment | At1VkTextureUsage_CopySrc);
    auto view = at1VkTextureAddRef(target);
    assert(view);
    auto encoder = at1VkBeginEncoding(device);
    constexpr std::array<std::uint32_t, 4> expected{17, 29, 43, 61};
    color_pass(encoder, view, At1VkLoadOp_Clear, At1VkStoreOp_Store, {17, 29, 43, 61});
    at1VkTextureRelease(view);
    auto read = buffer(pitch * height, At1VkBufferUsage_CopyDst,nullptr,At1VkMemory_Readback);
    auto src = AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
    src.texture = target;
    auto dst = AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;
    dst.buffer = read;
    dst.layout.bytesPerRow = pitch;
    dst.layout.rowsPerImage = height;
    const At1VkExtent3D extent{width, height, 1};
    at1VkEncoderCopyTextureToBuffer(encoder, &src, &dst, &extent);
    submit(encoder);
    at1VkTextureRelease(target);
    const auto *pixels=read_host(read,pitch*height);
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

    at1VkBufferRelease(read);
    std::printf("PASS %u-channel integer attachment clear preserves integer values\n", channels);
}

void partial_depth_clear(bool separate_encoders) {
    auto depth = texture(At1VkTextureFormat_Depth32Float,
                         At1VkTextureUsage_DepthStencilAttachment | At1VkTextureUsage_CopySrc);
    auto depth_view = at1VkTextureAddRef(depth);
    assert(depth_view);
    auto ds = AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    ds.view = depth_view;
    ds.depthLoadOp = At1VkLoadOp_Clear;
    ds.depthStoreOp = At1VkStoreOp_Store;
    ds.depthClearValue = .75f;
    auto desc = AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    desc.depthStencilAttachment = &ds;
    auto encoder = at1VkBeginEncoding(device);
    auto pass = at1VkEncoderBeginRenderPass(encoder, &desc);
    assert(pass);
    at1VkRenderPassEnd(pass);
    if (separate_encoders) {
        submit(encoder);
        encoder = at1VkBeginEncoding(device);
    }

    // The smaller color attachment restricts the render area. A depth clear
    // now overwrites only this rectangle; stored texels outside it remain unchanged.
    auto small_desc = AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    small_desc.size = {width / 2, height / 2, 1};
    small_desc.format = At1VkTextureFormat_RGBA8Unorm;
    small_desc.usage = At1VkTextureUsage_ColorAttachment;
    auto small = at1VkDeviceCreateTexture(device, &small_desc);
    assert(small);
    auto small_view = at1VkTextureAddRef(small);
    assert(small_view);
    auto color = AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view = small_view;
    color.loadOp = At1VkLoadOp_Clear;
    color.storeOp = At1VkStoreOp_Store;
    desc.colorAttachmentCount = 1;
    desc.colorAttachments = &color;
    ds.depthStoreOp = At1VkStoreOp_Store;
    ds.depthClearValue = .25f;
    pass = at1VkEncoderBeginRenderPass(encoder, &desc);
    assert(pass);
    at1VkRenderPassEnd(pass);
    at1VkTextureRelease(small_view);
    at1VkTextureRelease(small);
    at1VkTextureRelease(depth_view);
    const auto pixels = readback(encoder, depth);
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            float value{};
            std::memcpy(&value, pixels[y * width + x].data(), sizeof(value));
            const float expected = x < width / 2 && y < height / 2 ? .25f : .75f;
            if (value != expected) {
                std::fprintf(stderr, "partial depth clear separate=%u (%u,%u): got %g, expected %g\n",
                             separate_encoders, x, y, value, expected);
                std::abort();
            }
        }
    }
    std::printf("PASS partial depth clear preserves stored texels outside render area (separate=%u)\n",
                separate_encoders);
}

void sampled_readonly_depth(bool separate_encoders) {
    const auto module=at1VkLoadShaderProgram(device,At1VkShaderProgram_FixtureUnusedBinding);assert(module);
    const vulkan_test::NativePipelineLayout layout(device,{{
        vulkan_test::binding(0,At1VkDescriptor_SampledImage,At1VkShaderStage_Fragment)}});
    auto color_target=AT1_VK_COLOR_TARGET_STATE_INIT;color_target.format=At1VkTextureFormat_RGBA8Unorm;
    auto fragment=AT1_VK_FRAGMENT_STATE_INIT;fragment.module=module;fragment.entryPoint=text("depth_fs");
    fragment.targetCount=1;fragment.targets=&color_target;
    auto depth_state=AT1_VK_DEPTH_STENCIL_STATE_INIT;depth_state.format=At1VkTextureFormat_Depth32Float;
    depth_state.depthWriteEnabled=AT1_VK_FALSE;depth_state.depthCompare=At1VkCompareFunction_GreaterEqual;
    auto pipeline_desc=AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;pipeline_desc.layout=layout.value;
    pipeline_desc.vertex.module=module;pipeline_desc.vertex.entryPoint=text("depth_vs");
    pipeline_desc.fragment=&fragment;pipeline_desc.depthStencil=&depth_state;
    const auto render=at1VkDeviceCreateRenderPipeline(device,&pipeline_desc);assert(render);
    const auto depth=texture(At1VkTextureFormat_Depth32Float,
        At1VkTextureUsage_DepthStencilAttachment|At1VkTextureUsage_TextureBinding|At1VkTextureUsage_CopySrc);
    const auto target=texture(At1VkTextureFormat_RGBA8Unorm,
        At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc);
    auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entry.textureView=depth;
    auto group_desc=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;group_desc.layout=layout.groups[0];
    group_desc.entryCount=1;group_desc.entries=&entry;
    const auto group=at1VkDeviceCreateDescriptorSet(device,&group_desc);assert(group);
    auto encoder=at1VkBeginEncoding(device);
    auto ds=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;ds.view=depth;
    ds.depthLoadOp=At1VkLoadOp_Clear;ds.depthStoreOp=At1VkStoreOp_Store;ds.depthClearValue=.75f;
    auto pass_desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;pass_desc.depthStencilAttachment=&ds;
    auto pass=at1VkEncoderBeginRenderPass(encoder,&pass_desc);assert(pass);at1VkRenderPassEnd(pass);
    ds.depthClearValue=.25f;pass_desc.renderArea[2]=3;pass_desc.renderArea[3]=height;
    pass=at1VkEncoderBeginRenderPass(encoder,&pass_desc);assert(pass);at1VkRenderPassEnd(pass);
    ds.depthClearValue=.5f;pass_desc.renderArea[0]=3;pass_desc.renderArea[2]=2;
    pass=at1VkEncoderBeginRenderPass(encoder,&pass_desc);assert(pass);at1VkRenderPassEnd(pass);
    if(separate_encoders) {submit(encoder);encoder=at1VkBeginEncoding(device);}

    auto color=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;color.view=target;
    color.loadOp=At1VkLoadOp_Clear;color.storeOp=At1VkStoreOp_Store;color.clearValue={0,0,1,1};
    pass_desc.colorAttachmentCount=1;pass_desc.colorAttachments=&color;
    pass_desc.renderArea[0]=0;pass_desc.renderArea[2]=width;
    ds.depthLoadOp=At1VkLoadOp_Load;ds.depthReadOnly=AT1_VK_TRUE;
    pass=at1VkEncoderBeginRenderPass(encoder,&pass_desc);assert(pass);
    at1VkRenderPassSetPipeline(pass,render);at1VkRenderPassSetDescriptorSet(pass,0,group,0,nullptr);
    at1VkRenderPassDraw(pass,3,1,0,0);at1VkRenderPassEnd(pass);
    at1VkDescriptorSetRelease(group);at1VkRenderPipelineRelease(render);at1VkShaderModuleRelease(module);
    const auto pixels=readback(encoder,target);
    const auto depths=readback(at1VkBeginEncoding(device),depth);
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
        assert((pixels[y*width+x]==(x<3 ? Pixel{0,255,0,255} : x<5 ? Pixel{255,255,255,255} : Pixel{0,0,255,255})));
        float actual{};std::memcpy(&actual,depths[y*width+x].data(),sizeof actual);
        assert(actual==(x<3 ? .25f : x<5 ? .5f : .75f));
    }
    std::printf("PASS same D32 sampled and read-only depth-tested: visible/equal/occluded pixels and unchanged depth (separate=%u)\n",
                separate_encoders);
}

void attachmentless_ordered_color(bool separate_encoders) {
    const auto module=at1VkLoadShaderProgram(device,At1VkShaderProgram_FixtureUnusedBinding);assert(module);
    const vulkan_test::NativePipelineLayout layout(device,{{
        vulkan_test::binding(0,At1VkDescriptor_StorageImage,At1VkShaderStage_Fragment)}});
    auto fragment=AT1_VK_FRAGMENT_STATE_INIT;fragment.module=module;fragment.entryPoint=text("storage_fs");
    auto pd=AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;pd.layout=layout.value;
    pd.vertex.module=module;pd.vertex.entryPoint=text("vs");pd.fragment=&fragment;
    const auto render=at1VkDeviceCreateRenderPipeline(device,&pd);assert(render);
    const auto target=texture(At1VkTextureFormat_RGBA8Unorm,
        At1VkTextureUsage_StorageBinding|At1VkTextureUsage_CopyDst|At1VkTextureUsage_CopySrc);
    std::array<std::uint32_t,width*height> initial;
    initial.fill(0x4d1e140au);
    const At1VkRgba8MipData mip{initial.data(),initial.size()};
    assert(at1VkUploadRgba8MipChain(device,target,1,&mip));
    auto entry=AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;entry.textureView=target;
    auto gd=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;gd.layout=layout.groups[0];gd.entryCount=1;gd.entries=&entry;
    const auto group=at1VkDeviceCreateDescriptorSet(device,&gd);assert(group);
    auto encoder=separate_encoders ? at1VkBeginDeferredEncoding(device) : at1VkBeginEncoding(device);
    auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;desc.orderedColor=target;
    desc.renderArea[0]=2;desc.renderArea[1]=1;desc.renderArea[2]=4;desc.renderArea[3]=2;
    const auto draw=[&](const At1VkRenderDrawState *state=nullptr) {
        const auto pass=at1VkEncoderBeginRenderPass(encoder,&desc);assert(pass);
        at1VkRenderPassSetPipeline(pass,render);at1VkRenderPassSetDescriptorSet(pass,0,group,0,nullptr);
        if(state) {
            at1VkRenderPassDrawWithState(pass,state,3,1,0,0);
        } else {
            // A full-scene command must still respect the retained damage rectangle.
            if(!separate_encoders)at1VkRenderPassSetScissorRect(pass,0,0,width,height);
            at1VkRenderPassDraw(pass,3,1,0,0);
        }
        at1VkRenderPassEnd(pass);
    };
    draw();
    At1VkRenderDrawState state{};
    state.setScissor=true;
    state.scissor[0]=4;state.scissor[1]=2;state.scissor[2]=4;state.scissor[3]=2;
    draw(&state); // Only [4,6) x [2,3) overlaps the damage.
    state.scissor[0]=6;state.scissor[2]=2;
    draw(&state); // Touching the right edge contributes no fragments.
    if(separate_encoders) {submit(encoder);encoder=at1VkBeginEncoding(device);}
    for(auto &value:desc.renderArea)value=0;
    draw();
    at1VkDescriptorSetRelease(group);at1VkRenderPipelineRelease(render);at1VkShaderModuleRelease(module);
    const auto pixels=readback(encoder,target);
    for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x) {
        const auto repeats=1u+unsigned(x>=2 && x<6 && y>=1 && y<3)+unsigned(x>=4 && x<6 && y==2);
        const Pixel expected{std::uint8_t(10+repeats*(x+1)),std::uint8_t(20+repeats*(y+1)),
            std::uint8_t(30+repeats*3),77};
        assert(pixels[y*width+x]==expected);
    }
    std::printf("PASS attachmentless ordered color: bounded/full/partial/disjoint scissors, preserved alpha and storage dependency (separate=%u)\n",
                separate_encoders);
}

void discard_output(bool separate_encoders) {
    auto target = texture(At1VkTextureFormat_RGBA8Unorm,
                          At1VkTextureUsage_ColorAttachment | At1VkTextureUsage_CopySrc);
    auto view = at1VkTextureAddRef(target);
    auto encoder = at1VkBeginEncoding(device);
    color_pass(encoder, view, At1VkLoadOp_Clear, At1VkStoreOp_Discard, {1, 0, 0, 1});
    if (separate_encoders) {
        submit(encoder);
        encoder = at1VkBeginEncoding(device);
    }
    color_pass(encoder, view, At1VkLoadOp_Clear, At1VkStoreOp_Store, {0,1,0,1});
    at1VkTextureRelease(view);
    const Pixel reinitialized{0,255,0,255};
    for (auto pixel : readback(encoder, target)) assert(pixel == reinitialized);
    std::puts(separate_encoders ? "PASS explicit clear after discarded color after queue submission"
                                : "PASS explicit clear after discarded color within one encoder");
}

void aliased_attachments() {
    auto target = texture(At1VkTextureFormat_RGBA8Unorm,
                          At1VkTextureUsage_ColorAttachment | At1VkTextureUsage_CopySrc);
    auto first = at1VkTextureAddRef(target);
    auto second = at1VkTextureAddRef(target);
    assert(first && second);
    auto encoder = at1VkBeginEncoding(device);
    color_pass(encoder, first, At1VkLoadOp_Clear, At1VkStoreOp_Store, {1, 0, 0, 1});
    submit(encoder);

    std::array<At1VkRenderPassColorAttachment, 2> colors{
        AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT, AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
    colors[0].view = first;
    colors[1].view = second;
    for (auto &color : colors) {
        color.loadOp = At1VkLoadOp_Clear;
        color.storeOp = At1VkStoreOp_Store;
        color.clearValue = {0, 1, 0, 1};
    }
    auto desc = AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachmentCount = colors.size();
    desc.colorAttachments = colors.data();
    encoder = at1VkBeginEncoding(device);
    const auto before = errors;
    assert(!at1VkEncoderBeginRenderPass(encoder, &desc) && errors == before + 1);
    assert(!at1VkEncoderFinish(encoder) && errors == before + 2);
    errors = before;
    at1VkEncoderRelease(encoder);
    at1VkTextureRelease(second);
    at1VkTextureRelease(first);
    const Pixel red{255, 0, 0, 255};
    for (auto pixel : readback(at1VkBeginEncoding(device), target)) assert(pixel == red);
    std::puts("PASS aliased clear attachments are rejected without altering pixels");
}

void dynamic_binding_lifetime() {
    auto module=at1VkLoadShaderProgram(device,At1VkShaderProgram_FixtureDynamicTint);
    assert(module);
    auto binding = AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT;
    binding.visibility = At1VkShaderStage_Fragment;
    binding.type = At1VkDescriptor_DynamicUniformBuffer;
    auto bindings_desc = AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
    bindings_desc.entryCount = 1;
    bindings_desc.entries = &binding;
    auto bindings = at1VkDeviceCreateDescriptorSetLayout(device, &bindings_desc);
    assert(bindings);
    auto layout_desc = AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    layout_desc.descriptorSetLayoutCount = 1;
    layout_desc.descriptorSetLayouts = &bindings;
    auto color_target = AT1_VK_COLOR_TARGET_STATE_INIT;
    color_target.format = At1VkTextureFormat_RGBA8Unorm;
    auto fragment = AT1_VK_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = text("fs");
    fragment.targetCount = 1;
    fragment.targets = &color_target;
    auto pipeline_desc = AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pipeline_desc.vertex.module = module;
    pipeline_desc.vertex.entryPoint = text("vs");
    pipeline_desc.fragment = &fragment;
    std::array<At1VkRenderPipeline, 2> pipelines{};
    for (auto &render : pipelines) {
        // Distinct compatible layouts preserve the binding's existing lifetime
        // while the recorder reapplies its dynamic descriptor offsets.
        pipeline_desc.layout = at1VkDeviceCreatePipelineLayout(device, &layout_desc);
        assert(pipeline_desc.layout);
        render = at1VkDeviceCreateRenderPipeline(device, &pipeline_desc);
        assert(render);
        at1VkPipelineLayoutRelease(pipeline_desc.layout);
    }
    at1VkShaderModuleRelease(module);

    auto limits = AT1_VK_LIMITS_INIT;
    assert(at1VkDeviceGetLimits(device, &limits) == At1VkStatus_Success);
    const std::uint32_t stride = limits.minUniformBufferOffsetAlignment;
    assert(stride >= 4 * sizeof(float));
    constexpr std::array<std::array<float, 4>, 6> palette{{
        {1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1},
        {1, 1, 1, 1}, {0, 1, 1, 1}, {1, 0, 1, 1},
    }};
    std::vector<std::uint8_t> bytes(palette.size() * stride);
    for (unsigned i = 0; i < palette.size(); ++i)
        std::memcpy(bytes.data() + i * stride, palette[i].data(), sizeof(palette[i]));
    auto uniform = buffer(bytes.size(), At1VkBufferUsage_Uniform, bytes.data());
    std::array<At1VkDescriptorSet, 2> groups{};
    for (unsigned i = 0; i < groups.size(); ++i) {
        auto entry = AT1_VK_DESCRIPTOR_SET_ENTRY_INIT;
        entry.buffer = uniform;
        entry.offset = i * 4 * stride;
        entry.size = sizeof(palette[0]);
        auto desc = AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
        desc.layout = bindings;
        desc.entryCount = 1;
        desc.entries = &entry;
        groups[i] = at1VkDeviceCreateDescriptorSet(device, &desc);
        assert(groups[i]);
    }
    at1VkBufferRelease(uniform);
    at1VkDescriptorSetLayoutRelease(bindings);
    auto target = texture(At1VkTextureFormat_RGBA8Unorm,
                         At1VkTextureUsage_ColorAttachment | At1VkTextureUsage_CopySrc);
    auto view = at1VkTextureAddRef(target);
    assert(view);
    auto encoder = at1VkBeginEncoding(device);
    auto color = AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view = view;
    color.loadOp = At1VkLoadOp_Clear;
    color.storeOp = At1VkStoreOp_Store;
    auto pass_desc = AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    pass_desc.colorAttachmentCount = 1;
    pass_desc.colorAttachments = &color;
    auto pass = at1VkEncoderBeginRenderPass(encoder, &pass_desc);
    assert(pass);
    // Repeated bindings, offset-only changes and pipeline changes with an
    // identical binding all have to preserve the intended column color.
    constexpr std::array<unsigned, width> choices{0, 0, 1, 1, 4, 5, 3, 0};
    constexpr std::array<unsigned, width> pipeline_choices{0, 0, 0, 1, 0, 1, 0, 0};
    for (unsigned x = 0; x < width; ++x) {
        At1VkRenderDrawState draw{};
        draw.setPipeline = draw.setScissor = true;
        draw.pipeline = pipelines[pipeline_choices[x]];
        draw.setMask = 1;
        draw.sets[0].set = groups[choices[x] / 4];
        draw.sets[0].offsetCount = 1;
        draw.sets[0].offsets[0] = (choices[x] % 4) * stride;
        draw.scissor[0] = x;
        draw.scissor[2] = 1;
        draw.scissor[3] = height;
        at1VkRenderPassDrawWithState(pass, &draw, 3, 1, 0, 0);
    }
    at1VkRenderPassEnd(pass);
    for (auto render : pipelines) at1VkRenderPipelineRelease(render);
    for (auto group : groups) at1VkDescriptorSetRelease(group);
    at1VkTextureRelease(view);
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
    auto module=at1VkLoadShaderProgram(device,At1VkShaderProgram_FixtureUnusedBinding);
    assert(module);

    std::array<At1VkDescriptorSetLayoutEntry, 2> slots{
        AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT, AT1_VK_DESCRIPTOR_SET_LAYOUT_ENTRY_INIT};
    for (unsigned i = 0; i < slots.size(); ++i) {
        slots[i].binding = i;
        slots[i].visibility = At1VkShaderStage_Fragment;
        slots[i].type = At1VkDescriptor_SampledImage;
    }
    auto bindings_desc = AT1_VK_DESCRIPTOR_SET_LAYOUT_DESCRIPTOR_INIT;
    bindings_desc.entryCount = slots.size();
    bindings_desc.entries = slots.data();
    auto bindings = at1VkDeviceCreateDescriptorSetLayout(device, &bindings_desc);
    assert(bindings);
    auto layout_desc = AT1_VK_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
    layout_desc.descriptorSetLayoutCount = 1;
    layout_desc.descriptorSetLayouts = &bindings;
    auto layout = at1VkDeviceCreatePipelineLayout(device, &layout_desc);
    assert(layout);

    auto color_target = AT1_VK_COLOR_TARGET_STATE_INIT;
    color_target.format = At1VkTextureFormat_RGBA8Unorm;
    auto fragment = AT1_VK_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = text("used");
    fragment.targetCount = 1;
    fragment.targets = &color_target;
    auto pipeline_desc = AT1_VK_RENDER_PIPELINE_DESCRIPTOR_INIT;
    pipeline_desc.layout = layout;
    pipeline_desc.vertex.module = module;
    pipeline_desc.vertex.entryPoint = text("vs");
    pipeline_desc.fragment = &fragment;
    auto render = at1VkDeviceCreateRenderPipeline(device, &pipeline_desc);
    assert(render);

    constexpr auto usage = At1VkTextureUsage_ColorAttachment | At1VkTextureUsage_TextureBinding;
    auto input = texture(At1VkTextureFormat_RGBA8Unorm, usage);
    auto second_input = texture(At1VkTextureFormat_RGBA8Unorm, usage);
    auto target = texture(At1VkTextureFormat_RGBA8Unorm, usage | At1VkTextureUsage_CopySrc);
    auto input_view = at1VkTextureAddRef(input);
    auto second_view = at1VkTextureAddRef(second_input);
    auto target_view = at1VkTextureAddRef(target);
    assert(input_view && second_view && target_view);
    std::array<At1VkDescriptorSetEntry, 2> entries{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT, AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
    entries[0].binding = 0;
    entries[0].textureView = input_view;
    entries[1].binding = 1;
    entries[1].textureView = target_view;
    auto group_desc = AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
    group_desc.layout = bindings;
    group_desc.entryCount = entries.size();
    group_desc.entries = entries.data();
    auto group = at1VkDeviceCreateDescriptorSet(device, &group_desc);
    entries[0].textureView = second_view;
    auto second_group = at1VkDeviceCreateDescriptorSet(device, &group_desc);
    assert(group && second_group);
    at1VkShaderModuleRelease(module);
    at1VkPipelineLayoutRelease(layout);
    at1VkDescriptorSetLayoutRelease(bindings);

    auto encoder = at1VkBeginEncoding(device);
    color_pass(encoder, input_view, At1VkLoadOp_Clear, At1VkStoreOp_Store, {0, 1, 0, 1});
    color_pass(encoder, second_view, At1VkLoadOp_Clear, At1VkStoreOp_Store, {0, 0, 1, 1});
    auto color = AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view = target_view;
    color.loadOp = At1VkLoadOp_Clear;
    color.storeOp = At1VkStoreOp_Store;
    color.clearValue = {1, 0, 0, 1};
    auto pass_desc = AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    pass_desc.colorAttachmentCount = 1;
    pass_desc.colorAttachments = &color;
    auto pass = at1VkEncoderBeginRenderPass(encoder, &pass_desc);
    assert(pass);
    At1VkRenderDrawState draw{};
    draw.setPipeline = draw.setScissor = true;
    draw.pipeline = render;
    draw.setMask = 1;
    draw.sets[0].set = group;
    draw.scissor[2] = width / 2;
    draw.scissor[3] = height;
    at1VkRenderPassDrawWithState(pass, &draw, 3, 1, 0, 0);
    draw.setPipeline = false;
    draw.sets[0].set = second_group;
    draw.scissor[0] = width / 2;
    at1VkRenderPassDrawWithState(pass, &draw, 3, 1, 0, 0);
    at1VkRenderPassEnd(pass);
    at1VkRenderPipelineRelease(render);
    at1VkDescriptorSetRelease(group);
    at1VkDescriptorSetRelease(second_group);
    at1VkTextureRelease(input_view);
    at1VkTextureRelease(second_view);
    at1VkTextureRelease(target_view);
    at1VkTextureRelease(input);
    at1VkTextureRelease(second_input);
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
    const bool cache_probe = (argc == 2 || argc == 3) && std::strcmp(argv[1], "vulkan-cache") == 0;
    assert(argc == 1 || cache_probe);
    auto instance=at1VkCreateInstance(nullptr);assert(instance);
    auto desc=AT1_VK_DEVICE_DESCRIPTOR_INIT;
    desc.preference = cache_probe ? At1VkDevicePreference_Software : At1VkDevicePreference_HighPerformance;
    desc.uncapturedErrorCallbackInfo.callback=[](At1VkDevice ,At1VkErrorType,At1VkStringView message,void*){++errors;std::fprintf(stderr,"Vulkan error: %.*s\n",int(message.length),message.data);};
    device = at1VkCreateDevice(instance,&desc);assert(device);
    tint_layout.reset(new vulkan_test::NativePipelineLayout(device,{{
        vulkan_test::binding(3,At1VkDescriptor_UniformBuffer,At1VkShaderStage_Fragment)}}));
    auto info = AT1_VK_DEVICE_INFO_INIT;
    assert(at1VkDeviceGetInfo(device, &info) == At1VkStatus_Success);
    ordered_color_attachment(false);ordered_color_attachment(true);
    if (cache_probe) assert(info.deviceType == At1VkDeviceType_CPU);
    std::printf("Device: %.*s (%.*s) on Vulkan\n", int(info.device.length), info.device.data,
                int(info.description.length), info.description.data);
    const bool dual=at1VkDeviceHasFeature(device,At1VkFeatureName_DualSourceBlending);
    namespace cache = ps2::renderer::gpu::vulkan_pipeline_cache;
    const std::string target = argc == 3 ? argv[2] : cache::filename;
    const bool save_cache = cache_probe && cache::enable(device, target);
    if (cache_probe) {
        const auto module=at1VkLoadShaderProgram(device,At1VkShaderProgram_FixtureNoop);
        assert(module);
        auto pipeline = AT1_VK_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
        pipeline.compute.module = module;
        pipeline.compute.entryPoint = {"run", 3};
        const vulkan_test::NativePipelineLayout layout(device,{});pipeline.layout=layout.value;
        const auto compute = at1VkDeviceCreateComputePipeline(device, &pipeline);
        assert(compute);
        at1VkComputePipelineRelease(compute);
        at1VkShaderModuleRelease(module);
    }
    const auto previous_errors=errors;
    assert(!at1VkLoadShaderProgram(device,static_cast<At1VkShaderProgram>(0xffffffffu)));
    assert(errors > previous_errors);
    errors = previous_errors;
    color_output(false);color_output(false,1);if(dual)color_output(true);else std::puts("SKIP dual-source blend: adapter lacks feature");
    stencil_output();blend_default();stencil_output(true);prepared_pair_output();stage_reuse_output(false);stage_reuse_output(true);
    integer_mask_after_depth(false);integer_mask_after_depth(true);
    partial_depth_clear(false);partial_depth_clear(true);
    sampled_readonly_depth(false);sampled_readonly_depth(true);
    attachmentless_ordered_color(false);attachmentless_ordered_color(true);
    integer_clear_output(At1VkTextureFormat_RG32Uint,2);integer_clear_output(At1VkTextureFormat_RGBA32Uint,4);
    discard_output(false);discard_output(true);aliased_attachments();dynamic_binding_lifetime();unused_attachment_binding();whole_mip_chain();
    at1VkDevicePoll(device,true,nullptr);assert(!errors);
    if (save_cache) cache::save(device, target);
    tint_layout.reset();
    at1VkDeviceRelease(device);at1VkInstanceRelease(instance);
}
