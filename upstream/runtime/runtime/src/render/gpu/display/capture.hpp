#pragma once
#include "state.hpp"

namespace ps2::renderer::gpu::detail {
struct SurfacePlaneReadback {
    At1VkTexture texture{};
    unsigned width{},height{};
    At1VkTextureAspect aspect{};
    using Buffer=std::shared_ptr<std::remove_pointer_t<At1VkBuffer>>;
    Buffer staging;
    std::span<std::uint32_t> pixels;

    std::uint64_t bytes() const {return std::uint64_t(width)*height*sizeof(std::uint32_t);}

    bool prepare() {
        if(!texture || !width || !height || width>16384 || height>16384)
            throw std::runtime_error("invalid native surface read extent");
        auto descriptor=AT1_VK_BUFFER_DESCRIPTOR_INIT;
        descriptor.size=bytes();descriptor.usage=At1VkBufferUsage_CopyDst;
        descriptor.memory=At1VkMemory_Readback;
        auto buffer=at1VkDeviceCreateBuffer(g_device,&descriptor);
        if(!buffer)return false;
        staging=Buffer(buffer,at1VkBufferRelease);
        return true;
    }
    void encode(At1VkEncoder encoder) const {
        auto source=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
        source.texture=texture;source.aspect=aspect;
        auto destination=AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;
        destination.buffer=staging.get();
        // Native Vulkan accepts tightly packed rows for all three 32-bit planes.
        destination.layout={0,width*4u,height};
        const At1VkExtent3D extent{width,height,1};
        at1VkEncoderCopyTextureToBuffer(encoder,&source,&destination,&extent);
    }
    bool map() {
        if(!at1VkBufferInvalidate(staging.get(),0,bytes()))return false;
        auto *data=static_cast<std::uint32_t *>(at1VkBufferHostPointer(staging.get()));
        if(!data)return false;
        pixels={data,std::size_t(width)*height};
        return true;
    }
};

template<class Export>
bool read_surface_planes(std::span<SurfacePlaneReadback> planes,Export export_depth) {
    if(planes.empty())return true;
    for(auto &plane:planes)if(!plane.prepare())return false;
    if(!g_commands.empty() || hw::scene_pending())submit();
    post::drain();
    g_live_submissions.admit();
    using Encoder=std::unique_ptr<std::remove_pointer_t<At1VkEncoder>,decltype(&at1VkEncoderRelease)>;
    using Commands=std::unique_ptr<std::remove_pointer_t<At1VkCommandBuffer>,decltype(&at1VkCommandBufferRelease)>;
    Encoder encoder(at1VkBeginEncoding(g_device),at1VkEncoderRelease);
    if(!encoder)return false;
    export_depth(encoder.get());
    for(const auto &plane:planes)plane.encode(encoder.get());
    Commands commands(at1VkEncoderFinish(encoder.get()),at1VkCommandBufferRelease);
    if(!commands)return false;
    require_live_device();
    const auto producing=g_live_submissions.submit(commands.get());
    wait_for_readback(producing);
    return std::ranges::all_of(planes,[](auto &plane){return plane.map();});
}

bool read_native_surface_pixels(At1VkTexture,unsigned,unsigned,At1VkTextureAspect,std::vector<std::uint32_t> &);
}
