#pragma once

#include "at1/vulkan_effect.hpp"
#include "../../vulkan_offscreen.hpp"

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

using Readback = vulkan_test::AttachmentPixels<Pixel>;

struct Mismatches { unsigned color{}, depth{}; };
Mismatches mismatches(const Readback &expected, const Readback &actual);
bool check_pixels(std::string_view family, unsigned index, bool wide, const Readback &background,
                  const Readback &expected, const Readback &actual);

class EffectDevice : private vulkan_test::DiagnosticDevice {
protected:
    using vulkan_test::DiagnosticDevice::errors;
    const At1VkDevice device = vulkan_test::DiagnosticDevice::device.get();
    gpu::EffectRenderer renderer;
    gpu::Painter clear;

    explicit EffectDevice(std::string_view label);
    At1VkEncoder begin(const Attachment &target);
    Readback read(At1VkEncoder encoder, const Attachment &target);
    static model::Group marker(const model::ClipTransform &clip, int center, int depth);
    void check_refusal(const model::Group &group, const gpu::EffectTarget &destination,
                       bool fail_texture, bool fail_vertex);
};
}
