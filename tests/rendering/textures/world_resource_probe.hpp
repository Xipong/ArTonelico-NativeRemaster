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
inline void uploaded(std::size_t bytes) {
    if(active) {
        ++active->uploads;
        active->bytes+=bytes;
    }
}
}
