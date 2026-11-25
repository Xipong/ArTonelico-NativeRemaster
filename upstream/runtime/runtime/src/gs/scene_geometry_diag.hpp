#pragma once
#include "at1_scene_geometry.hpp"
#include "authored_scene.hpp"

namespace ps2::at1_scene_geometry::diagnostic {
// Dedicated trailer size and magic. The bus carries the exact original GIF
// transfer intact; the observed fan is a tag-aligned range within it.
struct Trailer {
    std::uint32_t magic=0x314f4547, offset{}, bytes{}, bank{};
    transport::Ticket ticket;
    std::uint64_t scene{}, layout{}, image_version{};
    std::uint32_t expected_exec{}, reserved{};
    std::array<std::uint64_t,3> proof{};
};
static_assert(std::is_trivially_copyable_v<Trailer>);
const Hooks *hooks() noexcept;
// Called once at Path3 entry, before the original ordering gate. collect is
// valid only immediately after that entry when the gate accepts the transfer.
bool scratch(const std::uint8_t *, std::uint32_t qwc) noexcept;
std::optional<Trailer> collect(const std::uint8_t *, std::uint32_t qwc) noexcept;
void discard(Trailer) noexcept;
} // namespace ps2::at1_scene_geometry::diagnostic

namespace ps2::gs::gpu::hw {
const char *draw_geometry_diagnostic(const ::at1::effect_author::Group &,
    std::uint64_t source, std::uint64_t layout, std::uint64_t &generation) noexcept;
}
namespace ps2::gs {
std::uint64_t geometry_source() noexcept;
}
