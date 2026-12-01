#pragma once

// Native diagnostics only: copy the acquired drawable after the last render
// pass, then publish only if this very image was accepted by SurfacePresent.
#include <at1/hal.h>
#include "ps2/os.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <string_view>
#include <vector>

namespace ps2::renderer::gpu::present_capture {

struct Request {
    std::string directory;
    std::vector<std::uint64_t> frames;

    bool parse(std::string_view list) {
        constexpr std::size_t max_frames = 64;
        std::vector<std::uint64_t> parsed;
        while (true) {
            const auto sep = list.find(',');
            const auto field = list.substr(0, sep);
            if (field.empty() || parsed.size() == max_frames) return false;
            std::uint64_t frame = 0;
            const auto [end, error] = std::from_chars(field.data(), field.data() + field.size(), frame);
            if (error != std::errc{} || end != field.data() + field.size() || !frame) return false;
            parsed.push_back(frame);
            if (sep == std::string_view::npos) break;
            list.remove_prefix(sep + 1);
        }
        std::sort(parsed.begin(), parsed.end());
        parsed.erase(std::unique(parsed.begin(), parsed.end()), parsed.end());
        frames = std::move(parsed);
        return true;
    }
};

class Capture {
public:
    // Surface setup, after the prior presentation worker has drained.
    void configure(At1HalTextureUsage usages, At1HalTextureFormat format) {
        copy_src_ = false;
        scene_name_ = nullptr;
        request_ = {};
        last_source_ = 0;
        const auto frames = os::env("PS2_PRESENT_CAPTURE_FRAMES");
        request_.directory = os::env("PS2_PRESENT_CAPTURE_DIR");
        if (frames.empty() && request_.directory.empty()) return;
        std::error_code error;
        if (request_.directory.empty() || !std::filesystem::is_directory(os::path(request_.directory), error) || !request_.parse(frames)) {
            std::fprintf(stderr, "[present-capture] disabled: need an existing PS2_PRESENT_CAPTURE_DIR and 1..64 comma-separated positive PS2_PRESENT_CAPTURE_FRAMES\n");
            return;
        }
        if (!(usages & At1HalTextureUsage_CopySrc) || !rgba8(format)) {
            std::fprintf(stderr, "[present-capture] disabled: this native surface lacks CopySrc or an 8-bit RGBA/BGRA format; no raw substitute\n");
            return;
        }
        copy_src_ = true;
        std::fprintf(stderr, "[present-capture] armed for %zu exact source frame(s)\n", request_.frames.size());
    }

    // Separate retained-scene owners do not arm the swapchain capture.
    void select_scene_texture(const std::string &directory, std::uint64_t token, const char *fixed_name) {
        request_.directory=directory;
        request_.frames.assign(1,token);
        scene_name_=fixed_name;
        copy_src_=true;
    }

    At1HalTextureUsage extra_usage() const { return copy_src_ ? At1HalTextureUsage_CopySrc : At1HalTextureUsage_None; }
    bool armed() const { return copy_src_ && !request_.frames.empty(); }
    bool pending() const { return buffer_ != nullptr; }
    bool requested(std::uint64_t frame) const {
        return copy_src_ && std::binary_search(request_.frames.begin(), request_.frames.end(), frame);
    }
    // Render owner, after its presentation worker has drained. Retire missing
    // requests as well as successful ones: an absent source must not keep the
    // diagnostic submission budget active for the rest of the session.
    void discard(std::uint64_t frame, const char *reason) {
        if (!requested(frame)) return;
        std::fprintf(stderr, "[present-capture] frame %llu: not saved (%s)\n",
                     static_cast<unsigned long long>(frame), reason);
        retire(frame);
    }
    void discard_before(std::uint64_t frame) {
        while (armed() && request_.frames.front() < frame)
            discard(request_.frames.front(), "source was not retained");
    }
    void discard_all(const char *reason) {
        while (armed()) discard(request_.frames.front(), reason);
    }
    void observe_source(std::uint64_t frame) {
        if (!armed() || !frame) return;
        if (last_source_ && frame < last_source_) discard_all("source clock rewound");
        last_source_ = frame;
        discard_before(frame);
    }

    // Called after the scene and overlay pass. The producer and present owner
    // are serialized by the same post::drain() that guards the acquired image.
    void encode(At1HalDevice device, At1HalEncoder encoder, At1HalTexture texture,
                std::uint64_t source_frame, const std::uint32_t (&blit)[8], std::uint64_t max_buffer_size) {
        if (!texture || !requested(source_frame) || pending()) return;
        const auto width = at1HalTextureGetWidth(texture), height = at1HalTextureGetHeight(texture);
        constexpr std::uint64_t max_bytes = 128ull << 20;
        const auto stride = (std::uint64_t{width} * 4 + 255) & ~std::uint64_t{255};
        const auto format = at1HalTextureGetFormat(texture);
        if (!width || !height || !rgba8(format) || !(at1HalTextureGetUsage(texture) & At1HalTextureUsage_CopySrc) ||
            blit[5] > width || blit[6] > height || stride > std::min(max_bytes, max_buffer_size) / height) {
            if (!scene_name_) std::fprintf(stderr, "[present-capture] frame %llu: unsupported acquired drawable extent, usage, format or buffer limit\n",
                         static_cast<unsigned long long>(source_frame));
            retire(source_frame);
            return;
        }
        frame_ = source_frame;
        width_ = width;
        height_ = height;
        stride_ = static_cast<std::uint32_t>(stride);
        format_ = format;
        std::copy_n(blit, 8, blit_.begin());
        auto bd = AT1_HAL_BUFFER_DESCRIPTOR_INIT;
        bd.size = size();
        bd.usage = At1HalBufferUsage_CopyDst | At1HalBufferUsage_MapRead;
        buffer_ = at1HalDeviceCreateBuffer(device, &bd);
        if (!buffer_) {
            if (!scene_name_) std::fprintf(stderr, "[present-capture] frame %llu: cannot allocate readback buffer\n", static_cast<unsigned long long>(frame_));
            retire(frame_);
            return;
        }
        auto from = AT1_HAL_TEXEL_COPY_TEXTURE_INFO_INIT;
        from.texture = texture;
        auto to = AT1_HAL_TEXEL_COPY_BUFFER_INFO_INIT;
        to.buffer = buffer_;
        to.layout.bytesPerRow = stride_;
        to.layout.rowsPerImage = height_;
        const At1HalExtent3D extent{width_, height_, 1};
        at1HalEncoderCopyTextureToBuffer(encoder, &from, &to, &extent);
    }

    bool complete(At1HalDevice device, bool presented) {
        if (!buffer_) return false;
        bool saved = false;
        if (presented) {
            auto result = At1HalMapAsyncStatus_Force32;
            auto cb = AT1_HAL_BUFFER_MAP_CALLBACK_INFO_INIT;
            cb.userdata1 = &result;
            cb.callback = [](At1HalMapAsyncStatus status, At1HalStringView, void *state) {
                *static_cast<At1HalMapAsyncStatus *>(state) = status;
            };
            at1HalBufferMapAsync(buffer_, At1HalMapMode_Read, 0, size(), cb);
            // Poll until this map callback has run, so its stack state cannot
            // outlive the frame. This wait exists only on selected captures.
            while (result == At1HalMapAsyncStatus_Force32) at1HalDevicePoll(device, true, nullptr);
            if (result == At1HalMapAsyncStatus_Success) {
                const auto *pixels = static_cast<const std::uint8_t *>(at1HalBufferGetConstMappedRange(buffer_, 0, size()));
                if (pixels) saved = write(pixels);
                at1HalBufferUnmap(buffer_);
            }
            if (!scene_name_) std::fprintf(stderr, "[present-capture] frame %llu: %s (%ux%u drawable, %ux%u source)\n",
                         static_cast<unsigned long long>(frame_), saved ? "saved" : "readback/write failed (check directory and existing file)",
                         width_, height_, blit_[0], blit_[1]);
            retire(frame_);
        } else if (!scene_name_) {
            std::fprintf(stderr, "[present-capture] frame %llu: native present rejected; nothing saved\n", static_cast<unsigned long long>(frame_));
        }
        at1HalBufferRelease(buffer_);
        buffer_ = nullptr;
        return saved;
    }

private:
    static bool bgra8(At1HalTextureFormat format) {
        return format == At1HalTextureFormat_BGRA8Unorm || format == At1HalTextureFormat_BGRA8UnormSrgb;
    }
    static bool rgba8(At1HalTextureFormat format) {
        return bgra8(format) || format == At1HalTextureFormat_RGBA8Unorm || format == At1HalTextureFormat_RGBA8UnormSrgb;
    }
    std::size_t size() const { return static_cast<std::size_t>(stride_) * height_; }
    void retire(std::uint64_t frame) {
        const auto it = std::lower_bound(request_.frames.begin(), request_.frames.end(), frame);
        if (it != request_.frames.end() && *it == frame) request_.frames.erase(it);
    }
    bool write(const std::uint8_t *pixels) const {
        // Drop alpha and remove only copy-row padding. No resize, crop, rotation
        // or color arithmetic. The file's dimensions are the texture's own.
        char name[54];
        std::snprintf(name, sizeof name, "present_%05llu.ppm", static_cast<unsigned long long>(frame_));
        const auto path = os::utf8(os::path(request_.directory) / (scene_name_ ? scene_name_ : name));
        std::vector<std::uint8_t> row(static_cast<std::size_t>(width_) * 3);
        auto *file = os::open(path, "wbx");
        if (!file) return false;
        bool ok = scene_name_ ? std::fprintf(file, "P6\n# native-wgpu-scene-before-window-hud\n%u %u\n255\n",width_,height_) > 0 :
            std::fprintf(file, "P6\n# native-wgpu-drawable source_frame=%llu source=%ux%u viewport=%u,%u,%u,%u blit_flags=0x%x\n%u %u\n255\n",
                               static_cast<unsigned long long>(frame_), blit_[0], blit_[1], (width_ - blit_[5]) / 2,
                               (height_ - blit_[6]) / 2, blit_[5], blit_[6], blit_[7], width_, height_) > 0;
        const auto red = bgra8(format_) ? 2 : 0, blue = 2 - red;
        for (std::size_t y = 0; ok && y < height_; ++y) {
            const auto *source = pixels + y * stride_;
            for (std::size_t x = 0; x < width_; ++x) {
                row[3 * x] = source[4 * x + red];
                row[3 * x + 1] = source[4 * x + 1];
                row[3 * x + 2] = source[4 * x + blue];
            }
            ok = std::fwrite(row.data(), 1, row.size(), file) == row.size();
        }
        return std::fclose(file) == 0 && ok;
    }

    Request request_;
    const char *scene_name_{}; // fixed lifetime name for an exact retained texture
    bool copy_src_ = false;
    At1HalBuffer buffer_ = nullptr;
    std::uint64_t frame_ = 0;
    std::uint64_t last_source_ = 0;
    std::uint32_t width_ = 0, height_ = 0, stride_ = 0;
    At1HalTextureFormat format_ = At1HalTextureFormat_Undefined;
    std::array<std::uint32_t, 8> blit_{};
};

} // namespace ps2::renderer::gpu::present_capture
