#pragma once
#include <array>
#include <cstdint>

namespace ps2::at1_native_music {
// Independent read-only diagnostics. All configure/export calls require stopped EE.
// Scalar array offsets are embedded in exported JSON. Physical record order
// is not chronological after sample eviction; JSON export sorts by sequence.
struct LoopCapture {
 std::uint64_t sequence{},generation{},saved_history_hash{},current_history_hash{},header_hash{};
 std::uint32_t header_bytes{},header_version{};
 std::uint32_t mapping_state{},mapping_frame{},mapping_frames{};
 std::uint32_t pc{},reason{},archive{},member{},h{},t{},d{},j{};
 std::array<std::uint32_t,7> h_values{};
 std::array<std::uint32_t,8> t_values{};
 std::array<std::uint32_t,21> d_values{};
 std::array<std::uint32_t,6> j_values{};
};
// Read-only mapper of the exact publication-aligned, block-aligned loop path.
// A candidate alone never authorizes PCM: the separate opt-in consumer must also
// enforce fresh identity, exact source metadata and transactional memory bounds.
enum class LoopMapPhase : std::uint32_t { Empty, Intro, Body, IntroTransition, RepeatTransition, Restored, Rejected };
struct LoopMapping { bool candidate{};std::uint32_t source_frame{},frames{}; };
struct LoopMapper {
 LoopMapPhase phase{};
 std::uint64_t generation{},saved_history{},publication_pairs{},wraps{};
 std::array<std::uint32_t,4> owners{};
 std::uint32_t archive{},member{},total{},start{},end{},start_byte{},end_byte{},baseline{};
 std::uint32_t published{},cursor{},segment{},loop_count{},pending_frames{},pending_bytes{},before_bytes{},before_source_bytes{};
 bool pending{};
 LoopMapping consume(const LoopCapture &);
};
}
