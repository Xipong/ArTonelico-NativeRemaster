#pragma once

#include "at1/vulkan_effect.hpp"

#include <atomic>
#include <string_view>

namespace effect_test {
namespace gpu = at1::vulkan_scene;
namespace model = at1::effect_author;
using Pixel = at1::hse_source::Pixel;

extern unsigned texture_refusals, vertex_refusals;

struct Attachment {
    At1VkTexture color{}, depth{};
    unsigned width, height;

    Attachment(At1VkDevice device, unsigned width, unsigned height, At1VkTextureUsage extra_color_usage = 0);
    Attachment(const Attachment &) = delete;
    Attachment &operator=(const Attachment &) = delete;
    ~Attachment();
};

struct Readback {
    std::vector<Pixel> color;
    std::vector<float> depth;
    bool operator==(const Readback &) const = default;
};

class EffectDevice {
    At1VkInstance instance{};

protected:
    At1VkDevice device{};
    std::atomic_uint errors{};
    gpu::EffectRenderer renderer;
    gpu::Painter clear;

    explicit EffectDevice(std::string_view label);
    ~EffectDevice();
    At1VkEncoder begin(const Attachment &target);
    Readback read(At1VkEncoder encoder, const Attachment &target);
    static model::Group marker(const model::ClipTransform &clip, int center, int depth);
    void check_refusal(const model::Group &group, const gpu::EffectTarget &destination,
                       bool fail_texture, bool fail_vertex);
};
}
