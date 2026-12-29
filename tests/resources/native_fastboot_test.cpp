// Console-only adapter/API + transformed AOT slices. No runtime/guest is run.
// Private bodies are selected by test_fastboot_instrumentation.py at test time.
#include "at1_fastboot.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <vector>

#include "../fixtures/ee_ram_only.hpp"
namespace ps2 {
bool preempt(Cpu &) { throw std::runtime_error("unexpected preemption"); }
bool movie_intent = false;
bool take_native_movie_skip() { const auto value=movie_intent;movie_intent=false;return value; }
}
using namespace ps2;
using namespace ps2::at1_fastboot;
void native_title(Cpu &, std::uint32_t);
void native_title_wait(Cpu &, std::uint32_t);
void native_title_movie_call(Cpu &, std::uint32_t);
void native_loop_entry(Cpu &, std::uint32_t);
void native_poll(Cpu &, std::uint32_t);
void native_scenario_poll(Cpu &, std::uint32_t);
void native_scenario_movie_tick(Cpu &, std::uint32_t);
void native_scenario_movie_update(Cpu &, std::uint32_t);
void native_scenario_movie_cleanup(Cpu &, std::uint32_t);
void plain_poll(Cpu &, std::uint32_t);
void native_cleanup_return(Cpu &, std::uint32_t);
void plain_cleanup_return(Cpu &, std::uint32_t);
void native_poll_result(Cpu &, std::uint32_t);
void native_decoder_cleanup(Cpu &, std::uint32_t);
void native_decoder_video_mode(Cpu &, std::uint32_t);
void native_decoder_mode(Cpu &, std::uint32_t);

void check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
unsigned init_calls = 0, cleanup_calls = 0;
unsigned title_sound_calls = 0, title_idle_fade_calls = 0;
unsigned decoder_status = 0;
// Original decoder cleanup executes; only codec/deallocator leaf calls are
// bounded stubs. This proves native control flow, not actual decoder playback.
void unit_0010(Cpu &c, std::uint32_t, std::uint32_t) { c.pc = 0xdead0000; }
void unit_0013(Cpu &c, std::uint32_t entry, std::uint32_t depth) {
    if (entry == 58) { native_title(c, depth); return; }
    if (entry == 81) { native_decoder_video_mode(c, depth); return; }
    if (entry == 82) { native_decoder_mode(c, depth); return; }
    if (entry == 86) { ++init_calls; c.pc = 0xdead0000; return; }
    if (entry == 100) { native_scenario_poll(c, depth); return; }
    if (entry == 111) { ++cleanup_calls; native_decoder_cleanup(c, depth); return; }
    if (entry == 166) { c.pc = c.r[31].w[0]; return; } // decoded-picture draw
    throw std::runtime_error("unselected external call");
}
void unit_0081(Cpu &c, std::uint32_t entry, std::uint32_t depth) {
    if (entry == 179) { native_scenario_movie_update(c, depth); return; }
    if (entry == 184) { native_scenario_movie_cleanup(c, depth); return; }
    throw std::runtime_error("unselected scenario movie call");
}
void unit_0003(Cpu &c, std::uint32_t entry, std::uint32_t) {
    check(entry == 225, "unexpected movie scene renderer"); c.pc = c.r[31].w[0];
}
void unit_0004(Cpu &c, std::uint32_t entry, std::uint32_t) {
    check(entry == 264, "unexpected movie scene prep"); c.pc = c.r[31].w[0];
}
void unit_008F(Cpu &c, std::uint32_t entry, std::uint32_t) {
    check(entry == 132, "unexpected movie sync"); c.pc = c.r[31].w[0];
}
void unit_0099(Cpu &c, std::uint32_t entry, std::uint32_t) {
    check(entry == 288, "unexpected movie status"); c.r[2].d[0] = decoder_status; c.pc = c.r[31].w[0];
}
void unit_009A(Cpu &, std::uint32_t, std::uint32_t) { throw std::runtime_error("unexpected movie texture edge"); }
void unit_0000(Cpu &c, std::uint32_t entry, std::uint32_t) {
    check(entry == 73, "unexpected deallocator"); c.pc = c.r[31].w[0];
}
void unit_0001(Cpu &, std::uint32_t, std::uint32_t) { throw std::runtime_error("unexpected movie-wait edge"); }
void unit_0011(Cpu &c, std::uint32_t entry, std::uint32_t) {
    check(entry == 309 && c.r[4].w[0] == 16, "unexpected title sound"); ++title_sound_calls; c.pc = c.r[31].w[0];
}
void unit_0073(Cpu &c, std::uint32_t entry, std::uint32_t) {
    check(entry == 230 && c.r[4].w[0] == 30, "unexpected title fade"); ++title_idle_fade_calls; c.pc = c.r[31].w[0];
}
void unit_0083(Cpu &c, std::uint32_t entry, std::uint32_t) {
    check(entry == 139, "unexpected title card check"); c.pc = c.r[31].w[0];
}
void unit_0098(Cpu &c, std::uint32_t entry, std::uint32_t) {
    check(entry == 47 || entry == 377 || entry == 251, "unexpected codec cleanup"); c.pc = c.r[31].w[0];
}
void unit_00A8(Cpu &c, std::uint32_t entry, std::uint32_t) {
    check(entry == 34 || entry == 93, "unexpected decoder wait/stop"); c.pc = c.r[31].w[0];
}
std::span<const std::uint8_t> ram() { return {g_ram, kRamSize}; }
constexpr unsigned SP = 0x1e00000, CTX = SP - 464, GP = 0xa7ea70;
void check_title_wait(std::uint32_t edge, unsigned idle, unsigned expected_stage) {
    constexpr unsigned object = 0x1d00000;
    std::fill_n(g_ram + object, 2464, 0);
    st16(object, 1);
    st32(object + 2416, idle);
    st32(object + 1040, 120);
    st32(object + 1044, 8);
    st32(0xadea30, edge);
    Cpu c{}; c.r[4].w[0] = object; c.r[29].w[0] = SP; c.r[31].w[0] = 0x13cd18; c.budget = 9000;
    title_sound_calls = title_idle_fade_calls = 0;
    native_title_wait(c, 0);
    check(title_sound_calls == unsigned(expected_stage == 2) && title_idle_fade_calls == unsigned(expected_stage == 0),
          "Press Start confirmation and idle fade must not run on the same tick");
    check(ld16(object) == expected_stage && bool(ld32(object+4) & 1) == (expected_stage != 1),
          "Press Start/idle route chose wrong title stage");
    check(ld32(object + 1040) == 124 && ld32(object + 1044) == 4, "title motion did not advance on the transition tick");
    check(c.pc == 0x13cd18 && c.r[29].w[0] == SP && c.r[2].sd[0] == -1 && ld32(0xadea30) == edge &&
          ld32(object + 2416) == idle, "title wait return/pad/timer drift");
}
Cpu title(unsigned ra = 0x2d37dc) {
    Cpu c{}; c.r[29].w[0] = SP; c.r[31].w[0] = ra; c.r[4].d[0] = 35; c.budget = 9000;
    return c;
}
Cpu loop() {
    Cpu c{}; c.r[28].w[0] = GP; c.r[29].w[0] = SP; c.r[31].w[0] = 0x14ca60; c.r[4].w[0] = 0x990910; c.budget = 9000;
    return c;
}
Cpu poll() {
    Cpu c{}; c.r[16].w[0] = CTX; c.r[29].w[0] = CTX - 32; c.r[28].w[0] = GP;
    c.pc = 0x14ced8; c.budget = 9000;
    st64(CTX - 32, 0x12345678); st64(CTX - 24, 0x87654321); st64(CTX - 16, 0x14d034);
    return c;
}
void arm(SkipOpening &s) {
    auto t = title(); s.before_instruction(t, kTitleMovieEntry, ram());
    auto l = loop(); s.before_instruction(l, kMovieLoopEntry, ram());
    check(s.phase() == Phase::playing, "local identity/context setup");
}
void same_cpu(const Cpu &a, const Cpu &b) { check(std::memcmp(&a, &b, sizeof a) == 0, "CPU/PC/budget/slot drift"); }
void check_scenario_movie() {
    constexpr unsigned decoder = 0xd17710, caller_ra = 0x1cf0a8;
    auto tick = [&](unsigned edge, bool space, unsigned prior_pictures, unsigned lock,
                    unsigned end_status, unsigned mode, unsigned expected, bool consume_space) {
        std::fill_n(g_ram + decoder, 464, 0);
        st32(decoder + 56, 1); st32(decoder + 200, prior_pictures);
        st32(decoder + 216, 2); st32(decoder + 424, mode);
        st32(GP - 28692, 1); st32(GP - 28688, 320);
        st8(GP - 28676, lock); st32(0xadea30, edge);
        movie_intent = space; decoder_status = end_status; cleanup_calls = 0;
        Cpu c{}; c.r[28].w[0] = GP; c.r[29].w[0] = SP; c.r[31].w[0] = caller_ra; c.budget = 9000;
        native_scenario_movie_tick(c, 0);
        check(c.r[2].d[0] == expected && cleanup_calls == unsigned(expected != 0),
              "scenario Start/Space did not select the original decoder result and cleanup");
        check(c.pc == caller_ra && c.r[29].w[0] == SP && ld32(0xadea30) == edge,
              "scenario movie changed pad or missed return to scenario tick");
        check(ld32(decoder + 424) == (expected ? 0xffffffffu : mode) &&
              ld32(GP - 28692) == unsigned(!expected), "scenario decoder cleanup/liveness drift");
        check(movie_intent == (space && !consume_space), "wrong scenario semantic edge lifetime");
        return c;
    };
    const auto start = tick(8, false, 30, 0, 0, 0, 2, false);
    const auto space = tick(0x2000, true, 30, 0, 0, 0, 2, true);
    same_cpu(start, space);
    tick(0x2000, false, 30, 0, 0, 0, 0, false); // Circle, or no new Space edge
    tick(0x2000, true, 29, 0, 0, 0, 0, false);  // next decoded picture is only #30
    tick(8, false, 30, 1, 0, 0, 0, false);
    tick(0x2000, true, 30, 1, 0, 0, 0, false);
    tick(0x2000, true, 30, 0, 3, 0, 1, false); // natural end wins at the decoder
    tick(0x2000, true, 30, 0, 0, 0xffffffffu, 0, false); // inactive scenario owner
    movie_intent = false; decoder_status = 0; cleanup_calls = 0;
}
void compare_original() {
    auto a = poll(), b = a;
    std::vector<std::uint8_t> before(g_ram, g_ram + kRamSize);
    plain_poll(a, 0); native_poll(b, 0); same_cpu(a, b);
    check(std::equal(before.begin(), before.end(), g_ram), "poll/hook wrote guest RAM");
}

void check_movie_skip_decisions() {
    st32(CTX + 56, 1);
    for (unsigned elapsed : {0u, 1u, 29u, 30u, 31u, 32u, 0xffffffffu}) {
        for (unsigned edge : {0u, 1u, 8u, 9u, 0x2000u, 0x4000u, 0xffffu, 0xfffffff7u}) {
            for (unsigned lock : {0u, 1u, 127u, 255u}) {
                st32(CTX + 200, elapsed);
                st32(0xadea30, edge);
                st8(GP - 28676, lock);
                for (unsigned previous : {0u, 1u, 2u, 0xffffffffu}) {
                    auto original = poll();
                    original.r[2].d[0] = previous;
                    auto native = original;
                    plain_poll(original, 0);
                    native_poll(native, 0);
                    const unsigned expected = elapsed >= 31 && (edge & 8) && lock == 0 ? 2 : 0;
                    check(original.r[2].d[0] == expected && original.pc == 0x14d034, "movie skip result or continuation");
                    check(original.r[29].w[0] == CTX && original.r[16].d[0] == 0x12345678 &&
                          original.r[17].d[0] == 0x87654321, "movie skip caller registers");
                    same_cpu(original, native);
                    check(ld32(CTX + 200) == elapsed && ld32(0xadea30) == edge &&
                          ld8(GP - 28676) == lock, "movie skip changed guest input");
                }
            }
        }
    }
}

int main(int argc, char **argv) { try {
    check(argc == 3, "actual ELF and mode required");
    const bool passive = std::string(argv[2]) == "passive";
    std::ifstream stream(argv[1], std::ios::binary);
    std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(stream)), {});
    check(elf.size() == 9974324, "actual ELF size");
    std::memcpy(g_ram + 0x100000, elf.data() + 0x1000, 9938616);
    check_movie_skip_decisions();
    st32(0xadea30, 0); st8(GP - 28676, 0);
    st32(0x592ac0, 35); st32(CTX + 56, 1); st32(CTX + 200, 31);
    auto &s = session();
    check(&s == &session() && s.phase() == Phase::disabled && !s.state_requires_cold_boot(), "default singleton");
    check_scenario_movie();
    compare_original();
    // Scenario uses the same real poll even without a title/auto binding.
    // Compare the host intent against stock Start; the actual pad stays Circle.
    st32(0x592ac0,41);st32(0xadea30,8);
    auto scenario_start=poll();plain_poll(scenario_start,0);
    st32(0xadea30,0x2000);movie_intent=true;
    auto scenario_space=poll();native_poll(scenario_space,0);same_cpu(scenario_space,scenario_start);
    check(!movie_intent && ld32(0xadea30)==0x2000 && scenario_space.r[2].d[0]==2 && s.phase()==Phase::disabled,
          "scenario Space not equivalent to real Start, or modified global pad/auto lifetime");
    compare_original(); // controller Circle, held Space or an already used edge are not Start
    movie_intent=true;g_ram[0xa77a6c]=1;compare_original();g_ram[0xa77a6c]=0;
    st32(CTX+200,30);compare_original();st32(CTX+200,31);
    auto foreign=poll();foreign.r[28].w[0]=0;
    check(!s.before_instruction(foreign,kStartBranch,ram()),"foreign movie context");
    check(!s.before_instruction(foreign,0x1430a4,ram()),"prompt borrowed movie intent");
    g_ram[0x14cf00]^=1;compare_original();g_ram[0x14cf00]^=1;
    check(movie_intent,"a source guard consumed the intent");
    movie_intent=false;st32(0x592ac0,35);st32(0xadea30,0);
    auto inactive = title(); native_title(inactive, 0);
    check(s.phase() == Phase::disabled && inactive.r[29].w[0] == SP - 16, "default direct title/prologue");
    SkipOpening cancelled;
    cancelled.cancel();
    check(!cancelled.state_requires_cold_boot(), "unbound cancel is not ever-bound");
    std::string error;
    check(!cancelled.bind_cold_boot(elf, ram(), error), "cancel/rearm refusal");
    auto wrong = elf; wrong.back() ^= 1;
    SkipOpening rejected;
    check(!rejected.bind_cold_boot(wrong, ram(), error) && !error.empty(), "full ELF hash gate");
    check(!rejected.state_requires_cold_boot(), "failed ELF bind marked ever-bound");
    g_ram[0x14cf00] ^= 1;
    check(!rejected.bind_cold_boot(elf, ram(), error), "RAM source gate");
    g_ram[0x14cf00] ^= 1;
    check(!rejected.state_requires_cold_boot(), "failed RAM bind marked ever-bound");
    check(!rejected.restore_boot_mode(kAutomaticOpening) && !cancelled.restore_boot_mode(kAutomaticOpening),
          "recording armed an unauthenticated or cancelled opening");
    if (passive) {
        check(!rejected.bind_cold_boot(wrong, ram(), error, false), "passive full ELF hash gate");
        check(s.bind_cold_boot(elf, ram(), error, false), "passive actual loaded ELF bind");
        check(!s.restore_boot_mode("unknown"), "unknown replay mode");
        check(!s.state_requires_cold_boot(), "passive alias added a global warm-state prohibition");
        st32(0xadea30, 0x2000);
        for (auto caller : {0x1929c0u, 0x192a04u, 0x2d6ff4u}) {
            auto event = title(caller); native_title(event, 0);
            auto story = loop(); native_loop_entry(story, 0);
            compare_original();
            check(s.phase() == Phase::waiting_title, "story/event movie gained title alias");
        }
        auto unknown = poll(); const auto unchanged = unknown;
        check(!s.before_instruction(unknown, 0x2b9df4, ram()), "battle PC accepted"); same_cpu(unknown, unchanged);
        auto t = title(); native_title(t, 0);
        auto l = loop(); native_loop_entry(l, 0);
        st32(0xadea30, 0); compare_original();
        check(s.phase() == Phase::playing && s.skip_requests() == 0, "passive no-input auto-skip");
        check(!s.restore_boot_mode(kAutomaticOpening), "recording armed a running movie");
        st32(0xadea30, 0x4000); compare_original(); // Cross / Esc stays cancel, not Start
        st32(0xadea30, 0x2000); st32(CTX + 200, 30); compare_original();
        st32(CTX + 200, 31); g_ram[0xa77a6c] = 1; compare_original();
        g_ram[0xa77a6c] = 0; st32(CTX + 56, 0);
        auto no_picture = poll();
        check(!s.before_instruction(no_picture, kStartBranch, ram()), "passive first-picture gate");
        st32(CTX + 56, 1);
        st32(0xadea30, 8); compare_original();
        check(s.skip_requests() == 0, "passive replaced real Start");
        auto natural = poll(); plain_poll(natural, 0);
        st32(0xadea30, 0x2000);
        auto confirm = poll();
        std::vector<std::uint8_t> before(g_ram, g_ram + kRamSize);
        native_poll(confirm, 0); same_cpu(natural, confirm);
        check(confirm.r[2].d[0] == 2 && confirm.pc == 0x14d034 && s.skip_requests() == 1,
              "passive confirm did not take exact original Start result");
        check(std::equal(before.begin(), before.end(), g_ram), "passive changed RAM/global pad");
        compare_original(); // one-shot until cleanup and a new certified title entry
        st32(GP - 28692, 1); st32(GP - 28688, 0);
        auto cleanup = l; cleanup.r[2] = confirm.r[2];
        native_poll_result(cleanup, 0);
        check(s.cleanups_seen() == 1 && s.phase() == Phase::finished && ld32(GP - 28692) == 0 &&
              cleanup.pc == 0x14ca60 && cleanup.r[29].w[0] == SP, "original nonzero/decoder cleanup continuation");
        compare_original();
        auto event = title(0x1929c0); native_title(event, 0);
        check(s.phase() == Phase::finished, "event rearmed passive alias");
        t = title(); native_title(t, 0); l = loop(); native_loop_entry(l, 0);
        check(s.phase() == Phase::playing, "new certified title did not rearm");
        st32(0xadea30, 0); compare_original(); // natural playback still allowed
        st32(0xadea30, 0x2000); auto second = poll(); native_poll(second, 0);
        check(second.r[2].d[0] == 2 && s.skip_requests() == 2, "second title confirm");
        // Lifecycle seams use cancel(), but passive cancellation never forbids state globally.
        s.cancel(); check(!s.state_requires_cold_boot(), "passive cancel enabled cold-only gate");
        t = title(); native_title(t, 0); compare_original();
        check(s.phase() == Phase::cancelled && !s.bind_cold_boot(elf, ram(), error, false), "cancel/replay/state rearmed passive alias");
        SkipOpening variant; check(variant.bind_cold_boot(elf, ram(), error, false), "variant bind");
        t = title(); variant.before_instruction(t, kTitleMovieEntry, ram()); st32(0x592ac0, 41);
        l = loop(); variant.before_instruction(l, kMovieLoopEntry, ram());
        check(variant.phase() == Phase::cancelled, "alternate variant authorized"); st32(0x592ac0, 35);
        SkipOpening cross; check(cross.bind_cold_boot(elf, ram(), error, false), "passive cross bind"); arm(cross);
        auto bad = poll(); bad.r[16].w[0] += 16;
        check(!cross.before_instruction(bad, kStartBranch, ram()) && cross.phase() == Phase::cancelled, "passive cross context");
        SkipOpening drift; check(drift.bind_cold_boot(elf, ram(), error, false), "passive drift bind"); arm(drift);
        g_ram[0x14cefc] ^= 1; bad = poll();
        check(!drift.before_instruction(bad, kStartBranch, ram()) && drift.phase() == Phase::cancelled, "passive code drift");
        std::cout << "PASS passive exact original Start CPU/slot/budget, original nonzero/cleanup body, no-input/cancel/story/battle guards, repeated certified title, lifecycle cancel without cold gate; codec/free leaves stubbed\n";
        return 0;
    }
    if (std::string_view(argv[2]) == "replay") {
        check(s.bind_cold_boot(elf, ram(), error, false), "replay authenticated cold bind");
        check(s.restore_boot_mode(kAutomaticOpening) && !s.restore_boot_mode(kAutomaticOpening),
              "recorded mode must arm exactly once before the title");
    } else check(s.bind_cold_boot(elf, ram(), error) && error.empty(), "real ELF bind");
    check(s.state_requires_cold_boot() && &s == &session(), "bound singleton lifetime");
    auto event = title(0x1929c0); native_title(event, 0);
    check(s.phase() == Phase::waiting_title, "non-title caller armed");
    auto t = title(); native_title(t, 0);
    check(s.phase() == Phase::armed && t.r[31].w[0] == 0x14c8d0 && t.r[29].w[0] == SP - 16,
          "title hook must precede original prologue/RA mutation");
    auto l = loop(); native_loop_entry(l, 0);
    check(s.phase() == Phase::playing && l.r[29].w[0] == CTX && init_calls == 1,
          "loop hook must capture pre-prologue SP and continue to original init call");
    st32(CTX + 200, 30); compare_original();
    check(s.skip_requests() == 0, "31-picture guard bypassed");
    st32(CTX + 200, 31); g_ram[0xa77a6c] = 1; compare_original();
    check(s.skip_requests() == 0, "skip lock bypassed");
    g_ram[0xa77a6c] = 0; st32(0xadea30, 8); compare_original();
    check(s.skip_requests() == 0 && s.phase() == Phase::playing, "real Start replaced");
    st32(CTX + 56, 0);
    auto not_ready = poll();
    check(!s.before_instruction(not_ready, kStartBranch, ram()) && not_ready.r[15].d[0] == 0, "picture gate");
    st32(CTX + 56, 1);
    // Original natural-Start result versus injected local operand: every CPU
    // field (including saved r16 delay-slot load, PC/SP and budget) must agree.
    auto natural = poll(); plain_poll(natural, 0);
    st32(0xadea30, 0);
    auto injected = poll();
    std::vector<std::uint8_t> before(g_ram, g_ram + kRamSize);
    native_poll(injected, 0); same_cpu(natural, injected);
    check(injected.r[2].d[0] == 2 && injected.pc == 0x14d034, "original Start result/return");
    check(s.skip_requests() == 1 && s.phase() == Phase::requested, "inline hook missed actual branch");
    check(std::equal(before.begin(), before.end(), g_ram), "injected skip wrote RAM/pad");
    auto again = poll(); native_poll(again, 0);
    check(again.r[2].d[0] == 0 && s.skip_requests() == 1, "not one-shot");
    check(s.cleanups_seen() == 0, "cleanup observed before return");
    auto cleanup = l;
    st32(GP - 28692, 1); st32(GP - 28688, 0);
    auto original_cleanup = cleanup;
    std::vector<std::uint8_t> before_cleanup(g_ram, g_ram + kRamSize);
    plain_cleanup_return(original_cleanup, 0);
    std::vector<std::uint8_t> after_cleanup(g_ram, g_ram + kRamSize);
    std::copy(before_cleanup.begin(), before_cleanup.end(), g_ram);
    native_cleanup_return(cleanup, 0); same_cpu(cleanup, original_cleanup);
    check(std::equal(after_cleanup.begin(), after_cleanup.end(), g_ram), "cleanup RAM drift");
    check(cleanup_calls == 2 && s.cleanups_seen() == 1 && s.phase() == Phase::finished, "cleanup return continuation");
    check(cleanup.pc == 0x14ca60 && cleanup.r[29].w[0] == SP && ld32(GP - 28692) == 0,
          "cleanup hook changed epilogue/stack/budget/continuation");
    check(s.state_requires_cold_boot() && session().phase() == Phase::finished, "finish must retain bound history");
    // The original title idle timeout loops back to the same opening. After
    // the one-shot automatic skip, only an accepted Circle edge may alias Start.
    st32(0xadea30, 0x2000);
    event = title(0x1929c0); native_title(event, 0);
    auto story = loop(); native_loop_entry(story, 0); compare_original();
    check(s.phase() == Phase::finished, "event rearmed after automatic skip");
    for (auto edge : {0x2000u, 8u}) { // Enter/Space's Circle, P's Start
        check_title_wait(edge, 1799, 2);
        check_title_wait(edge, 1800, 2); // accepted confirm wins over same-tick idle fade
    }
    for (auto edge : {0u, 0x4000u}) { // neutral, Cross/Esc
        check_title_wait(edge, 1799, 1);
        check_title_wait(edge, 1800, 0); // original idle fade and stage-0 replay
    }
    t = title(0); t.r[4].d[0] = 0;
    native_title_movie_call(t, 0); // original 2D37D4 sets a0=35 and RA=2D37DC itself
    check(s.phase() == Phase::armed, "certified title caller did not rearm after one-shot");
    l = loop(); native_loop_entry(l, 0);
    st32(0xadea30, 0); compare_original();
    st32(0xadea30, 0x4000); compare_original();
    st32(0xadea30, 8); compare_original();
    check(s.skip_requests() == 1, "second opening forced or replaced Start");
    st32(0xadea30, 0x2000);
    auto repeat = poll(); native_poll(repeat, 0);
    check(repeat.r[2].d[0] == 2 && s.skip_requests() == 2 && ld32(0xadea30) == 0x2000,
          "second title opening after the one-shot lost its local confirm alias");
    same_cpu(natural, repeat);
    s.cancel();
    check(s.state_requires_cold_boot() && session().phase() == Phase::cancelled, "cancel must retain bound history");
    check(!s.bind_cold_boot(elf, ram(), error), "global rearm after cancel");
    SkipOpening cross;
    check(cross.bind_cold_boot(elf, ram(), error), "local bind"); arm(cross);
    auto bad_context = poll(); bad_context.r[16].w[0] += 16;
    check(!cross.before_instruction(bad_context, kStartBranch, ram()) && cross.phase() == Phase::cancelled &&
          cross.state_requires_cold_boot(), "cross-context did not fail closed");
    SkipOpening drift;
    check(drift.bind_cold_boot(elf, ram(), error), "drift bind"); arm(drift);
    g_ram[0x14cefc] ^= 1;
    auto changed = poll();
    check(!drift.before_instruction(changed, kStartBranch, ram()) && drift.phase() == Phase::cancelled,
          "live RAM code drift did not cancel");
    std::cout << "PASS singleton/ever-bound, real ELF gates, four transformed direct seams, original Start branch/slot/budget, one-shot then passive on repeat, cleanup continuation; external decoder stubbed\n";
    return 0;
} catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; } }
