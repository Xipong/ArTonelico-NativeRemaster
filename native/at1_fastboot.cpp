#include "at1_fastboot.hpp"
#include "at1_text_overlay.hpp"

namespace ps2::at1_fastboot {
namespace {
constexpr std::uint32_t kRamBytes = 32u << 20;
constexpr std::uint32_t kGp = 0x00a7ea70;
constexpr std::uint32_t kMovieId = 0x00592ac0;
constexpr std::uint32_t kMovieTableItem = 0x0059255c; // table + 35 * 20
constexpr std::uint32_t kMovieName = 0x00990910;
constexpr std::uint32_t kSkipLock = 0x00a77a6c; // gp - 28676
constexpr std::uint32_t kPadEdges = 0x00adea30; // same accepted edge word as native Start
constexpr std::uint32_t kCircle = 0x2000;
constexpr char kOpening[] = "movie/AT_OP01.sfd";
struct Word { std::uint32_t at, value; };
constexpr Word kWords[] = {
    {0x002d37d4, 0x0c05322f}, // jal 0014c8bc, title entry only
    {0x002d37d8, 0x24040023}, // delay slot: a0 = 35
    {0x0014ceec, 0x15e0000b}, // frames < 31 -> not skippable yet
    {0x0014cefc, 0x31ef0008}, // andi t7,t7,8
    {0x0014cf00, 0x11e00007}, // beq t7,zero,epilogue
    {0x0014cf08, 0x838f8ffc}, // lb t7,-28676(gp)
    {0x0014cf10, 0x24020002}, // permitted Start -> result 2
    {0x0014d02c, 0x0c053381}, // poll 0014ce04
    {0x0014d034, 0x14400007}, // nonzero -> cleanup
    {0x0014d054, 0x0c0533cc}, // original cleanup 0014cf30
};
bool span_ok(std::span<const std::uint8_t> ram, std::uint32_t at, std::size_t n) {
    return at <= ram.size() && n <= ram.size() - at;
}
std::uint32_t word(std::span<const std::uint8_t> ram, std::uint32_t at) {
    return std::uint32_t(ram[at]) | (std::uint32_t(ram[at+1]) << 8) |
           (std::uint32_t(ram[at+2]) << 16) | (std::uint32_t(ram[at+3]) << 24);
}
bool source_in_place(std::span<const std::uint8_t> ram) {
    if (ram.size() != kRamBytes) return false;
    for (const auto &w : kWords) if (word(ram, w.at) != w.value) return false;
    if (word(ram, kMovieTableItem) != kMovieName) return false;
    for (std::size_t i = 0; i < sizeof kOpening; ++i)
        if (ram[kMovieName+i] != std::uint8_t(kOpening[i])) return false;
    return true;
}
}

bool SkipOpening::bind_cold_boot(std::span<const std::uint8_t> elf,
                                 std::span<const std::uint8_t> ram, std::string &error, bool automatic) {
    error.clear();
    if (bound_once_) { error = "opening skip requires a fresh cold process; no rearm"; return false; }
    if (elf.size() != 9974324 || !at1_text::supports_elf(elf)) {
        error = "opening skip requires exact JP SLPS_256.04 retail ELF SHA-256"; return false;
    }
    if (!source_in_place(ram)) {
        error = "opening skip ELF/RAM witnesses differ; bind after load_elf before boot"; return false;
    }
    bound_once_ = true;
    ever_bound_ = true;
    automatic_ = automatic;
    automatic_pending_ = automatic;
    phase_ = Phase::waiting_title;
    return true;
}

void SkipOpening::cancel() noexcept {
    phase_ = Phase::cancelled;
    context_ = 0;
    bound_once_ = true;
}

bool SkipOpening::before_instruction(Cpu &c, std::uint32_t pc,
                                     std::span<const std::uint8_t> ram) noexcept {
    if (phase_ == Phase::disabled || phase_ == Phase::cancelled) return false;
    if (pc != kTitleMovieEntry && pc != kMovieLoopEntry && pc != kStartBranch && pc != kAfterMovieCleanup) return false;
    if (!source_in_place(ram)) { cancel(); return false; }
    if (pc == kTitleMovieEntry) {
        const bool waiting = phase_ == Phase::waiting_title || phase_ == Phase::finished;
        if (waiting && c.r[31].w[0] == 0x002d37dc && c.r[4].d[0] == 35) {
            phase_ = Phase::armed;
        } else if (!waiting) cancel();
        return false;
    }
    if (pc == kMovieLoopEntry) {
        if (phase_ != Phase::armed) return false;
        // The wrapper has resolved the selected language variant and filename.
        // Only the observed JP opening is authorized, not alternate IDs 41/102.
        const auto sp = c.r[29].w[0];
        if (c.r[31].w[0] != 0x0014ca60 || c.r[4].w[0] != kMovieName ||
            word(ram, kMovieId) != 35 || sp < 464 || (sp & 15) ||
            !span_ok(ram, sp - 464, 464)) { cancel(); return false; }
        context_ = sp - 464; // 0014cfe4 creates this exact stack-owned object
        phase_ = Phase::playing;
        return false;
    }
    if (pc == kStartBranch) {
        if (phase_ != Phase::playing) return false;
        const auto sp = c.r[29].w[0];
        if (c.r[16].w[0] != context_ || context_ < 32 || sp != context_ - 32 ||
            !span_ok(ram, sp, 32) || word(ram, sp + 16) != 0x0014d034 ||
            word(ram, sp + 20) != 0 || c.r[28].w[0] != kGp || word(ram, kMovieId) != 35) {
            cancel(); return false;
        }
        // Never bypass first-picture readiness, 31-picture minimum, the game's
        // skip permission, or an already-delivered real Start. All are original
        // gates in 0014ce04; no assumed wall-time delay is introduced.
        if (!word(ram, context_ + 56) || word(ram, context_ + 200) < 31 ||
            ram[kSkipLock] != 0 || c.r[15].d[0] != 0) return false;
        if (!automatic_pending_ && !(word(ram, kPadEdges) & kCircle)) return false;
        c.r[15].d[0] = 8;
        ++skip_requests_;
        phase_ = Phase::requested;
        return true;
    }
    if ((phase_ == Phase::playing || phase_ == Phase::requested) &&
        c.r[17].w[0] == context_ && c.r[29].w[0] == context_) {
        ++cleanups_seen_;
        automatic_pending_ = false; // opt-in auto-skip applies only to the first opening
        phase_ = Phase::finished;
        context_ = 0;
    }
    return false;
}
SkipOpening &session() noexcept {
    static SkipOpening instance;
    return instance;
}
} // namespace ps2::at1_fastboot
