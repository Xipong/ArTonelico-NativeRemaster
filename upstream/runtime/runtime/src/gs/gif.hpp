#pragma once

#include <cstdint>
#include <span>
#include "at1_native_packets.hpp"
#include "at1_scene_provenance.hpp"
#include "at1_atlas_dma.hpp"

namespace ps2::state {
class Stream;
}

namespace ps2::at1_scene_capture::hse_gif { struct Claim; }
namespace ps2::q38_source { struct Receipt; }
namespace ps2::gs::at1_new_game_transition {
struct ReadbackSlice;
void render_capture_setup(const std::uint8_t *data, std::uint32_t qwc, const ReadbackSlice &);
}

namespace ps2::gif {

void state(ps2::state::Stream &s);

void reset();
void stats();
void transfer(int path, const std::uint8_t *data, std::uint32_t qwc);
void transfer_native_capture(const std::uint8_t *data, std::uint32_t qwc, const gs::at1_new_game_transition::ReadbackSlice &);
void transfer_hse(const std::uint8_t *data, std::uint32_t qwc, std::span<const at1_scene_capture::hse_gif::Claim>);
void transfer_q38(const std::uint8_t *data, std::uint32_t qwc, const q38_source::Receipt &);
void transfer_atlas(const atlas_dma::Message &message);
void render_atlas(const atlas_dma::Message &message);
void transfer_atlas_queued(const std::uint8_t *payload,std::uint32_t qwc,std::uint32_t bytes);
void render_atlas_queued(const std::uint8_t *payload,std::uint32_t qwc,std::uint32_t bytes);
// Final source list with no original GIF bytes: ordered metadata only.
bool publish_side_only(std::uint64_t epoch,std::span<const atlas_dma::SideQuad>);
void transfer_side_only_queued(const std::uint8_t *payload,std::uint32_t bytes);
void render_side_only_queued(const std::uint8_t *payload,std::uint32_t bytes);
void transfer_queued(int path, const std::uint8_t *data, std::uint32_t qwc, std::uint32_t bytes);
void render_queued(int path, const std::uint8_t *data, std::uint32_t qwc, std::uint32_t bytes);
// Title/FMV see only the original bytes. If either stages this item, HSE metadata is retired.
std::uint32_t stream_bytes(int path, std::uint32_t qwc, std::uint32_t bytes);
// An XGKICK packet that did not end within VU1's data memory (kicked at `address`): end it, so the next kick starts a new packet
void end_runaway_kick(std::uint32_t address);
void render(int path, const std::uint8_t *data, std::uint32_t qwc);
void render_reset();
void transfer_scene(const at1_scene_provenance::Message &message);
void render_scene(const at1_scene_provenance::Message &message);
void transfer_native(const at1::native_packets::Message &message);
void render_native(const at1::native_packets::Message &message);
void transfer_native_queued(const std::uint8_t *payload,std::uint32_t qwc,std::uint32_t bytes);
void render_native_queued(const std::uint8_t *payload,std::uint32_t qwc,std::uint32_t bytes);
bool native_packet_render_ready(bool sprite);
// EE-side scanner reset for GS CSR.RESET; does not touch GIF mask/FIFO or queue ordering.
void reset_scan();
void scan_signals(int path, const std::uint8_t *data, std::uint32_t qwc);
bool busy(int path);
std::uint32_t read(std::uint32_t a);
void write(std::uint32_t a, std::uint32_t v);
// MSKPATH3 from VIF1, reported back to the EE in GIF_STAT.M3P
void set_path3_masked(bool masked);
// Forgets PATH3 data held back by the mask, on the thread that holds it
void drop_held();
// VIF1 has run out of work (its DMA ended), so an unmasked PATH3 has the GIF to itself
void vif1_idle();
// Native UI admission probes, read-only on the named owner. A masked/held or
// incomplete GIF stream must finish through compatibility before native writes.
bool native_ui_transfer_ready(); // GIF transfer owner (EE or VU)
bool native_ui_render_ready();   // render owner only
bool authored_path3_boundary();  // EE before a directly submitted Path3 packet

}

