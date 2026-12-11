#pragma once
// Observe the production Vulkan boundary. Source admission and prefix selection
// must not disguise an image allocation or upload as a cache lookup.
namespace world_resource_probe {
struct Work {
    std::uint64_t images{},uploads{},bytes{};
    bool operator==(const Work &) const =default;
};
inline Work *active{};
inline bool refuse_upload{};
struct Scope {
    Work work;
    Scope() {active=&work;}
    ~Scope() {active=nullptr;refuse_upload=false;}
};
inline void created(At1VkTexture texture,const At1VkTextureDescriptor *desc) {
    if(texture && desc && active &&
       desc->usage==(At1VkTextureUsage_CopyDst|At1VkTextureUsage_TextureBinding))
        ++active->images;
}
}
extern "C" At1VkBool __real_at1VkUploadTexture(At1VkDevice,const At1VkTexelCopyTextureInfo *,const void *,size_t,
    const At1VkTexelCopyBufferLayout *,const At1VkExtent3D *);
extern "C" At1VkBool __wrap_at1VkUploadTexture(At1VkDevice device,const At1VkTexelCopyTextureInfo *to,
    const void *data,size_t bytes,const At1VkTexelCopyBufferLayout *layout,const At1VkExtent3D *extent) {
    if(std::exchange(world_resource_probe::refuse_upload,false))return false;
    const auto result=__real_at1VkUploadTexture(device,to,data,bytes,layout,extent);
    if(result && world_resource_probe::active) {
        ++world_resource_probe::active->uploads;
        world_resource_probe::active->bytes+=bytes;
    }
    return result;
}
extern "C" At1VkBool __real_at1VkUploadRgba8MipChain(At1VkDevice,At1VkTexture,std::uint32_t,const At1VkRgba8MipData *);
extern "C" At1VkBool __wrap_at1VkUploadRgba8MipChain(At1VkDevice device,At1VkTexture texture,std::uint32_t count,
    const At1VkRgba8MipData *mips) {
    if(std::exchange(world_resource_probe::refuse_upload,false))return false;
    const auto result=__real_at1VkUploadRgba8MipChain(device,texture,count,mips);
    if(result && world_resource_probe::active) {
        ++world_resource_probe::active->uploads;
        for(unsigned i=0;i<count;++i)world_resource_probe::active->bytes+=mips[i].wordCount*sizeof(std::uint32_t);
    }
    return result;
}
