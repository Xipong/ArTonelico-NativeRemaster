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
namespace ps2::gs::at1_new_game_transition {
struct ReadbackSlice;
void render_capture_setup(const std::uint8_t *data, std::uint32_t qwc, const ReadbackSlice &);
}

namespace ps2::gs::at1_title_backdrop { struct CompactBandDma; }
namespace ps2::gs::at1_fmv { struct MovieColumnDma; }

namespace ps2::gif {

void state(ps2::state::Stream &s);

void reset();
void stats();
void transfer(int path, const std::uint8_t *data, std::uint32_t qwc);
[[nodiscard]] bool transfer_wrapped_path1(const std::uint8_t *head, std::uint32_t head_qwc,
                                          const std::uint8_t *tail, std::uint32_t tail_qwc);
void transfer_native_capture(const std::uint8_t *data, std::uint32_t qwc, const gs::at1_new_game_transition::ReadbackSlice &);
void transfer_hse(const std::uint8_t *data, std::uint32_t qwc, std::span<const at1_scene_capture::hse_gif::Claim>);
void transfer_q38(const std::uint8_t *data, std::uint32_t qwc, const q38_source::Receipt &);
void transfer_queued(int path, const std::uint8_t *data, std::uint32_t qwc, std::uint32_t bytes);
void render_queued(int path, const std::uint8_t *data, std::uint32_t qwc, std::uint32_t bytes);
// Title/FMV see only the original bytes. If either stages this item, HSE metadata is retired.
std::uint32_t stream_bytes(int path, std::uint32_t qwc, std::uint32_t bytes);
// An XGKICK packet that did not end within VU1's data memory (kicked at `address`): end it, so the next kick starts a new packet
void end_runaway_kick(std::uint32_t address);
void render(int path, const std::uint8_t *data, std::uint32_t qwc);
// Exact PACKED FST sprite envelope shared by the authored image producers.
inline constexpr unsigned packed_image_sprite_qwc = 7;
inline constexpr std::uint64_t packed_image_sprite_tag = 0x60ab400000008001ull;
inline constexpr std::uint64_t packed_image_sprite_regs = 0xffffffffff535361ull;
void complete_packed_image_sprite();
// Settle the ordered GIF state of one authenticated New Game scratch band.
void complete_rgb24_upload(unsigned tile_count);
void complete_movie_scratch_upload(unsigned qwc);
// Two events at the SDK's original normal DMA completions. The first leaves
// PATH3 active until the matching IMAGE payload or an ordinary fragment.
void render_tim2_image_begin(std::uint64_t buf,std::uint64_t rect,unsigned qwc);
void render_tim2_image_data(const std::uint8_t *pixels,unsigned qwc);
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
// incomplete GIF stream must finish through compatibility before native writes.
bool native_ui_transfer_ready(); // GIF transfer owner (EE or VU)
bool native_ui_render_ready();   // render owner only
bool try_title_upload(const gs::at1_title_backdrop::CompactBandDma &);
bool try_movie_upload(const void *source,std::span<const std::uint8_t> pixels);
bool try_tim2_upload(unsigned address,const std::uint8_t *data,unsigned qwc);
void transfer_title_upload_queued(const std::uint8_t *payload,std::uint32_t bytes,unsigned source=0);
void transfer_fade(const std::uint8_t *,std::uint32_t,gs::scene_fade::Receipt);
bool authored_path3_boundary();  // EE before a directly submitted Path3 packet

}

