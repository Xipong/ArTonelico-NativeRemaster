#include "at1_fastboot.hpp"
#include "at1_retail_elf.hpp"
#include "ps2/system.hpp"

namespace ps2::at1_fastboot {
namespace {
constexpr std::uint32_t kRamBytes = 32u << 20;
constexpr std::uint32_t kGp = 0x00a7ea70;
constexpr std::uint32_t kMovieId = 0x00592ac0;
constexpr std::uint32_t kMovieTableItem = 0x0059255c; // table + 35 * 20
constexpr std::uint32_t kMovieName = 0x00990910;
constexpr std::uint32_t kSkipLock = 0x00a77a6c; // gp - 28676
constexpr std::uint32_t kPadEdges = 0x00adea30; // same accepted edge word as native Start
constexpr std::uint32_t kScenarioDecoder = 0x00d17710;
constexpr std::uint32_t kScenarioDecoderMode = 424;
constexpr std::uint32_t kCircle = 0x2000;
constexpr char kOpening[] = "movie/AT_OP01.sfd";
struct Word { std::uint32_t at, value; };
constexpr Word kTitleWords[] = {
    {0x002d37d4, 0x0c05322f}, // jal 0014c8bc, title entry only
    {0x002d37d8, 0x24040023}, // delay slot: a0 = 35
};
constexpr Word kMovieWords[] = {
    {0x0014ceec, 0x15e0000b}, // frames < 31 -> not skippable yet
    {0x0014cefc, 0x31ef0008}, // andi t7,t7,8
    {0x0014cf00, 0x11e00007}, // beq t7,zero,epilogue
    {0x0014cf08, 0x838f8ffc}, // lb t7,-28676(gp)
    {0x0014cf10, 0x24020002}, // permitted Start -> result 2
    {0x0014d02c, 0x0c053381}, // poll 0014ce04
    {0x0014d034, 0x14400007}, // nonzero -> cleanup
    {0x0014d054, 0x0c0533cc}, // original cleanup 0014cf30
};
constexpr Word kScenarioMovieWords[] = {
    {0x00305ca8, 0x3c1000d1}, // caller s0 = 0x00d10000, saved by poll
    {0x00305cac, 0x0c053381}, // poll 0014ce04
    {0x00305cb0, 0x26047710}, // delay slot: a0 = scenario decoder
    {0x00305cb4, 0x50400004}, // nonzero return falls through to cleanup
    {0x00305cbc, 0x0c0c1735}, // cleanup 00305cd4
    {0x00305cc0, 0x26047710}, // delay slot: same decoder
    {0x00305cfc, 0x0c0533cc}, // original cleanup 0014cf30
    {0x00305d04, 0xae1101a8}, // retire active mode (decoder + 424)
};
bool span_ok(std::span<const std::uint8_t> ram, std::uint32_t at, std::size_t n) {
    return at <= ram.size() && n <= ram.size() - at;
}
std::uint32_t word(std::span<const std::uint8_t> ram, std::uint32_t at) {
    return std::uint32_t(ram[at]) | (std::uint32_t(ram[at+1]) << 8) |
           (std::uint32_t(ram[at+2]) << 16) | (std::uint32_t(ram[at+3]) << 24);
}
bool words_match(std::span<const std::uint8_t> ram,std::span<const Word> words) {
    if (ram.size() != kRamBytes) return false;
    for (const auto &w : words) if (word(ram, w.at) != w.value) return false;
    return true;
}
bool title_source_in_place(std::span<const std::uint8_t> ram) {
    if (!words_match(ram,kTitleWords)) return false;
    if (word(ram, kMovieTableItem) != kMovieName) return false;
    for (std::size_t i = 0; i < sizeof kOpening; ++i)
        if (ram[kMovieName+i] != std::uint8_t(kOpening[i])) return false;
    return true;
}
enum class MoviePoll { none, blocking, scenario };
// The original poll serves both a stack-owned blocking player and an async
// scenario decoder. Admit only continuations that honor the Start result (2).
MoviePoll movie_poll_context(const Cpu &c,std::span<const std::uint8_t> ram) {
    const auto sp=c.r[29].w[0], context=c.r[16].w[0];
    if(c.r[28].w[0]!=kGp || (sp&15) || !span_ok(ram,sp,32) || word(ram,sp+20))
        return MoviePoll::none;
    switch(word(ram,sp+16)) {
    case 0x0014d034:
        if(std::uint64_t(sp)+32==context && span_ok(ram,context,464)) return MoviePoll::blocking;
        break;
    case 0x00305cb4:
        if(context==kScenarioDecoder && word(ram,sp)==0x00d10000 && !word(ram,sp+4) &&
           words_match(ram,kScenarioMovieWords) && word(ram,context+kScenarioDecoderMode)<=1)
            return MoviePoll::scenario;
        break;
    }
    return MoviePoll::none;
}
}

bool SkipOpening::bind_cold_boot(std::span<const std::uint8_t> elf,
                                 std::span<const std::uint8_t> ram, std::string &error, bool automatic) {
    return bind_cold_boot(RetailElf(elf), ram, error, automatic);
}

bool SkipOpening::bind_cold_boot(const RetailElf &elf, std::span<const std::uint8_t> ram,
                                 std::string &error, bool automatic) {
    error.clear();
    if (bound_once_) { error = "opening skip requires a fresh cold process; no rearm"; return false; }
    if (elf.bytes().empty()) {
        error = "opening skip requires exact JP SLPS_256.04 retail ELF SHA-256"; return false;
    }
    if (!title_source_in_place(ram) || !words_match(ram,kMovieWords)) {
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
    if (pc == kStartBranch) {
        // Both title compatibility and a fresh keyboard intent use the same
        // native operand and guards. Keyboard has no cold-start lifetime.
        const auto consumer=words_match(ram,kMovieWords)?movie_poll_context(c,ram):MoviePoll::none;
        const auto context=c.r[16].w[0];
        const bool title_poll=phase_==Phase::playing && consumer==MoviePoll::blocking && context==context_ &&
            title_source_in_place(ram) && word(ram,kMovieId)==35;
        if(phase_==Phase::playing && !title_poll)cancel();
        if(consumer==MoviePoll::none || c.r[15].d[0] || !word(ram,context+56) ||
           word(ram,context+200)<31 || ram[kSkipLock]!=0)return false;
        if(!take_native_movie_skip() &&
           !(title_poll && (automatic_pending_ || (word(ram,kPadEdges)&kCircle))))return false;
        c.r[15].d[0]=8;
        if(title_poll) {
            ++skip_requests_;
            phase_=Phase::requested;
        }
        return true;
    }
    if (phase_ == Phase::disabled || phase_ == Phase::cancelled) return false;
    if (pc != kTitleMovieEntry && pc != kMovieLoopEntry && pc != kAfterMovieCleanup) return false;
    if (!title_source_in_place(ram) || !words_match(ram,kMovieWords)) { cancel(); return false; }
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
