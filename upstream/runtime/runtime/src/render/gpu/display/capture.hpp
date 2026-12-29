#pragma once
#include "state.hpp"
#include "checkpoint_planes.hpp"
#include <utility>

namespace ps2::renderer::gpu::detail {
template<class Export>
bool read_surface_planes(std::span<SurfacePlaneReadback> planes,Export export_depth) {
    return capture_planes(g_device,planes,[] {
        if(!g_commands.empty() || hw::scene_pending())submit();
        post::drain();
        g_live_submissions.admit();
    },std::move(export_depth),[](At1VkEncoder encoder) {
        using Commands=std::unique_ptr<std::remove_pointer_t<At1VkCommandBuffer>,decltype(&at1VkCommandBufferRelease)>;
        Commands commands(at1VkEncoderFinish(encoder),at1VkCommandBufferRelease);
        if(!commands)return false;
        require_live_device();
        const auto producing=g_live_submissions.submit(commands.get());
        wait_for_readback(producing);
        return true;
    });
}

bool read_native_surface_pixels(At1VkTexture,unsigned,unsigned,At1VkImageAspect,std::vector<std::uint32_t> &);
}
