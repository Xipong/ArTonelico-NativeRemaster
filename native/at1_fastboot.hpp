#pragma once
#include "at1_guest_source_ram.hpp"
#include "ps2/cpu.hpp"
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

// Source-bound JP title-opening input alias / opt-in skip, never a global FMV
// switch. Both modes use the same four certified AOT sites and native cleanup.
namespace ps2 { class RetailElf; }
namespace ps2::at1_fastboot {
inline constexpr std::uint32_t kTitleMovieEntry = 0x0014c8bc;
inline constexpr std::uint32_t kMovieLoopEntry = 0x0014cfe4;
inline constexpr std::uint32_t kStartBranch = 0x0014cf00;
inline constexpr std::uint32_t kAfterMovieCleanup = 0x0014d05c;
inline constexpr std::string_view kAutomaticOpening = "at1-skip-title-opening";

enum class Phase { disabled, waiting_title, armed, playing, requested, finished, cancelled };

class SkipOpening {
public:
    // EE owner, after actual ELF load and before power-on (including replay).
    // Exact full-ELF SHA-256 binding; absent call = inert. Both modes alias the
    // accepted Circle edge only in a certified title opening. automatic=true
    // additionally allows the first opening to skip without input.
    // Cancel BEFORE any later state load, reset or ELF reload.
    bool bind_cold_boot(std::span<const std::uint8_t> actual_boot_elf,
                        ::at1::source_ui::SourceRamView ram, std::string &error,
                        bool automatic = true);
    bool bind_cold_boot(const RetailElf &elf, ::at1::source_ui::SourceRamView ram,
                        std::string &error, bool automatic = true);
    // Restore only the initial policy on an already authenticated cold boot.
    bool restore_boot_mode(std::string_view mode) noexcept;
    void cancel() noexcept;
    Phase phase() const noexcept { return phase_; }
    // Only automatic skip retains the historical permanent warm-state
    // prohibition. Passive binding is cancelled at lifecycle seams, not a new
    // global state prohibition; a new certified title entry rearms after cleanup.
    bool state_requires_cold_boot() const noexcept { return ever_bound_ && automatic_; }
    std::uint32_t skip_requests() const noexcept { return skip_requests_; }
    std::uint32_t cleanups_seen() const noexcept { return cleanups_seen_; }

    // Four direct AOT insertion points, BEFORE the indicated guest instruction.
    // ram is read-only EE physical RAM (32 MiB). Call at the actual label/site,
    // not just dispatch(): native direct calls and intra-unit gotos bypass it.
    // True only at kStartBranch: r15 low 64 bits changed from 0 to 8, exactly
    // the existing masked Start operand. Execute ALL original guest code after
    // the hook, including branch delay slot, permission check and cleanup.
    // Never changes PC/RA/SP, guest RAM, pad state, frame pacing or story state.
    bool before_instruction(Cpu &cpu, std::uint32_t pc,
                            ::at1::source_ui::SourceRamView ram);
private:
    bool bound_once_{};
    bool ever_bound_{};
    bool automatic_{true};
    bool automatic_pending_{};
    Phase phase_{Phase::disabled};
    std::uint32_t context_{};
    std::uint32_t skip_requests_{}, cleanups_seen_{};
};

// One process-lifetime EE-owner instance shared by direct AOT hooks and host
// lifecycle gates. Merely retrieving it never binds, cancels or rearms it.
SkipOpening &session() noexcept;
} // namespace ps2::at1_fastboot
