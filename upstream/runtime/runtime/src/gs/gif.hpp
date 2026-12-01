#pragma once
#include <variant>

namespace at1::hse_sprite { struct Sprite; }
namespace at1::deferred_enter { struct Draw; struct Operation; using DrawEvent=std::variant<Draw,hse_sprite::Sprite>; }

#include <cstdint>
#include <span>
#include "at1_native_packets.hpp"
#include "at1_scene_provenance.hpp"



namespace ps2::state {
class Stream;
}

namespace ps2::at1_scene_capture::hse_gif { struct Claim; }
namespace ps2::q38_source { struct Receipt; }
namespace ps2::gs::scene_fade { struct Receipt; }

namespace ps2::gif {

void state(ps2::state::Stream &s);

void reset();
void stats();
void transfer(int path, const std::uint8_t *data, std::uint32_t qwc);
void transfer_hse(const std::uint8_t *data, std::uint32_t qwc, std::span<const at1_scene_capture::hse_gif::Claim>);
void transfer_q38(const std::uint8_t *data, std::uint32_t qwc, const q38_source::Receipt &);
void transfer_queued(int path, const std::uint8_t *data, std::uint32_t qwc, std::uint32_t bytes);
void render_queued(int path, const std::uint8_t *data, std::uint32_t qwc, std::uint32_t bytes);
void render(int path, const std::uint8_t *data, std::uint32_t qwc);
void render_reset();
void transfer_scene(const at1_scene_provenance::Message &message);
void render_scene(const at1_scene_provenance::Message &message);
// One ordered DMA bank: typed intervals replace only complete source tags.
[[nodiscard]] bool transfer_deferred(std::span<const std::uint8_t> packet,
                                     std::span<const at1::deferred_enter::Operation> operations);
bool sparse_hse_ready();
void transfer_sparse_hse(const at1::native_packets::Message &message);
void transfer_native(const at1::native_packets::Message &message);
void render_native(const at1::native_packets::Message &message);
void transfer_native_queued(const std::uint8_t *payload,std::uint32_t qwc,std::uint32_t bytes,bool compact=false);
void render_native_queued(const std::uint8_t *payload,std::uint32_t qwc,std::uint32_t bytes,bool compact=false);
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
// incomplete GIF stream must finish before native writes.
bool native_ui_transfer_ready(); // GIF transfer owner (EE or ingress)
bool native_ui_render_ready();   // render owner only
void transfer_fade(const std::uint8_t *,std::uint32_t,gs::scene_fade::Receipt);
bool authored_path3_boundary();  // EE before a directly submitted Path3 packet

}

