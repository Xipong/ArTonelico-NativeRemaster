#include "at1_event_vm.hpp"
#include "at1_event_state.hpp"
#include "at1/event.hpp"
#include "at1_screen_material_source.hpp"
#include "ps2/generated.hpp"
#include "ps2/state.hpp"
#include <algorithm>
#include <list>
#include <map>
#include <stdexcept>
#include <utility>

namespace ps2::kernel { int current_thread(); }

namespace ps2::at1_event_vm {
namespace {
namespace event = ::at1::event;
using event::CommandKind;

constexpr std::uint32_t primary_entry = 0x195104;
constexpr std::uint32_t secondary_entry = 0x1953a4;
constexpr std::uint32_t resume_entry = 0x1951a0;
constexpr std::uint32_t event_system = 0x00ade9c0;
constexpr std::uint32_t event_flags = 0x00adea30;
constexpr std::uint32_t dialogue_available = 0x00863dd0;
constexpr std::uint32_t cue_state = 981;
constexpr std::uint32_t skip_state = 1114;
constexpr std::uint32_t text_status = 1118;
constexpr std::uint32_t context_minimum_bytes = 23276;
constexpr std::uint32_t absent_label = 0xffffffffu;

enum class Phase : std::uint8_t {
    begin_frame, input_ready, text_ready, command, effect_return, actor_ready,
    wait_return, choice_return, dialogue_return, after_command, skip, frame_return,
    wait_cue_release, wait_cue_confirm, wait_actors, wait_actor,
    wait_actor_flag, wait_actor_move, wait_scene_actor, wait_voice,
};

enum class WaitKind : std::uint32_t {
    frames, audio, overlays, signal, cue, actors, actor_move, actor_flag, camera,
    scene_actor = 11, scene_handle, task = 15, voice, mode,
};
enum class Wake : std::uint8_t { none, frames, overlays, mode };

struct Execution {
    std::uint32_t context{};
    std::uint32_t source{};
    std::uint32_t caller{};
    std::uint32_t cursor{};
    Phase phase{};
    bool secondary{};
    bool campaign{};
    bool dispatch_more{};
    Wake wake{};
    std::optional<event::Program> embedded;
    const event::Program *program{};

    void bind() {
        if (campaign) {
            program = &campaign_execution(context, source, secondary);
        } else {
            embedded.emplace();
            if (!embedded_execution(source, *embedded)) throw std::runtime_error("invalid embedded event execution");
            program = &*embedded;
        }
        if (cursor >= program->instructions.size())
            throw std::runtime_error("invalid event execution cursor");
    }

    const event::Command &current() const { return program->instructions[cursor]; }

    void clear_wake() noexcept {
        wake = Wake::none;
    }

    void set_destination(std::uint32_t word) {
        if (word == current().word) return;
        if (cursor + 1 < program->instructions.size() && program->instructions[cursor + 1].word == word) {
            ++cursor;
            return;
        }
        cursor = static_cast<std::uint32_t>(program->command_index(word));
    }

};

using Invocation = std::pair<int, std::uint32_t>;
// An EE thread owns its nested continuations. The most recent frame is the
// usual resume target; list nodes stay stable across reentrant game services.
using ThreadFrames = std::list<std::pair<std::uint32_t, Execution>>;
using Frames = std::array<ThreadFrames, 256>;
Frames executions;
auto frame_at(ThreadFrames& stack, std::uint32_t sp) {
    return std::ranges::find(stack, sp, &ThreadFrames::value_type::first);
}
std::map<std::uint32_t, EventContext> contexts;
bool field_mode_busy{};

EventContext& context_state(std::uint32_t address) {
    auto [entry, added] = contexts.try_emplace(address);
    if (added) entry->second.thread = kernel::current_thread();
    return entry->second;
}

int color_conversion_cycles(std::uint32_t bits) noexcept {
    // The source unsigned SDK conversion examines integer-valued float color.
    // Retain its device scheduling charge without calling its bit decoder.
    if (!(bits & 0x7f800000u)) return 28;
    if (bits & fp::kSign) return 36;
    return bits >= 0x4f000000u ? 51 : 52;
}

bool valid_invocation(Invocation id, const Execution &execution) {
    const auto [thread, stack] = id;
    const auto stack_size = execution.secondary ? 64u : 96u;
    return thread >= 0 && thread < 256 && stack >= 0x100000 && stack <= kRamSize - stack_size &&
           execution.context >= 0x100000 && execution.context <= kRamSize - context_minimum_bytes &&
           !((stack | execution.context) & 3) && !(execution.caller & 3) &&
           execution.phase <= Phase::wait_voice && execution.wake <= Wake::mode;
}

bool invoke(Cpu &c, Execution &execution, Phase next, std::uint32_t target, std::uint32_t depth) {
    execution.phase = next;
    set32(c.r[31], resume_entry);
    call(c, target, depth);
    return c.pc == resume_entry;
}

bool pause(Cpu &c) {
    if (c.budget >= 0 || !preempt(c)) return false;
    c.pc = resume_entry | kUnwind;
    return true;
}

void complete(Cpu &c, Execution &execution, bool advance, bool dispatch_more) {
    if (advance) {
        ++execution.cursor;
        execution.clear_wake();
    }
    c.budget -= execution.secondary ? 11 : 12;
    set32(c.r[2], execution.current().word);
    execution.dispatch_more = dispatch_more;
    execution.phase = Phase::after_command;
}

void wait_result(Cpu& c, Execution& execution, bool ready, bool clear = true, int charge = 5) {
    if (ready && clear) context_state(execution.context).wait.clear();
    c.budget -= charge;
    set32(c.r[2], ready);
    execution.phase = Phase::wait_return;
}

void overlay_result(Cpu& c, Execution& execution, std::uint8_t moving) {
    // The three branches used different return tails in the source.
    const int charge = (moving & 2) ? 10 : (moving & 1) ? 13 : (moving & 4) ? 16 : 22;
    wait_result(c, execution, !moving, true, charge);
}

void frame_result(Cpu& c, Execution& execution, WaitSlot& wait) {
    const bool ready = wait.frame();
    wait_result(c, execution, ready, true, ready ? 16 : 12);
}

void admit_wait(Cpu& c, Execution& execution) {
    const auto address = execution.context;
    st8(address + cue_state, 0);
    // Input, text and cancellation ran before the original per-attempt
    // dispatch. A suspended command re-enters at that same boundary.
    c.budget -= 9 + 19 + 33 + 15 + 6;
    auto& scene = context_state(address);
    auto& wait = scene.wait;
    c.budget -= wait.begin(execution.current().operands[1]) ? 19 : 16;
    switch (execution.wake) {
    case Wake::frames:
        frame_result(c, execution, wait);
        break;
    case Wake::overlays:
        wait.leave_frame();
        overlay_result(c, execution, scene.progressing);
        break;
    case Wake::mode:
        wait.leave_frame();
        wait_result(c, execution, !field_mode_busy, true, field_mode_busy ? 13 : 16);
        break;
    default:
        throw std::runtime_error("EVD command has no wake condition");
    }
}

bool wait_service(Cpu& c, Execution& execution, unsigned argument, std::uint32_t depth) {
    const auto selector = execution.current().operands[0];
    const auto kind = static_cast<WaitKind>(selector);
    const auto address = execution.context;
    auto& scene = context_state(address);
    auto& wait = scene.wait;
    c.budget -= wait.begin(argument) ? 12 : 9;
    if (kind != WaitKind::frames) wait.leave_frame();
    if (selector >= 18) {
        wait_result(c, execution, false, false);
        return true;
    }
    c.budget -= 7;
    switch (kind) {
    case WaitKind::frames:
        if (!execution.secondary) execution.wake = Wake::frames;
        frame_result(c, execution, wait);
        return true;
    case WaitKind::audio: {
        // The three audio channels have independent activity and owner handles.
        // Their order and the inactive sentinel come from the wait switch.
        constexpr unsigned channels = 0x573ee0;
        bool busy = false;
        for (auto index : {1u, 2u, 0u}) {
            const auto channel = channels + index * 256u;
            c.budget -= index == 1 ? 5 : index == 2 ? 4 : 3;
            if (!ld8(channel + 4)) continue;
            c.budget -= 3;
            if (!ld32(channel + 28)) continue;
            c.budget -= 4;
            if (ld32(channel) == UINT32_MAX) { --c.budget; continue; }
            busy = true;
            break;
        }
        wait_result(c, execution, !busy, true, busy ? 5 : 9);
        return true;
    }
    case WaitKind::overlays:
        if (scene.progressing && !execution.secondary) {
            execution.wake = Wake::overlays;
        }
        overlay_result(c, execution, scene.progressing);
        return true;
    case WaitKind::signal: {
        const bool ready = !ld32(0xc3ee2cu);
        wait_result(c, execution, ready, true, ready ? 14 : 10);
        return true;
    }
    case WaitKind::cue:
        st8(address + cue_state, 1);
        c.budget -= wait.remaining ? 12 : 5;
        if (wait.timed_out()) {
            wait_result(c, execution, true, true, 8);
            return true;
        }
        c.budget -= 4;
        if (!(ld32(event_flags) & 0x6000u)) {
            wait_result(c, execution, false);
            return true;
        }
        c.budget -= 2;
        set32(c.r[4], 21);
        return invoke(c, execution, Phase::wait_cue_release, 0x146a08, depth + 2);
    case WaitKind::actors:
        c.budget -= wait.remaining ? 10 : 3;
        if (wait.timed_out()) {
            wait_result(c, execution, true, true, 7);
            return true;
        }
        c.budget -= 2;
        return invoke(c, execution, Phase::wait_actors, 0x1afae0, depth + 2);
    case WaitKind::actor_move:
    case WaitKind::actor_flag:
        c.budget -= 2;
        set32(c.r[4], argument);
        return invoke(c, execution, kind == WaitKind::actor_move ? Phase::wait_actor : Phase::wait_actor_flag,
                      0x1af104, depth + 2);
    case WaitKind::camera: {
        const bool first = fp::key(ld32(0xd0e274u)) != fp::key(0);
        const bool moving = first || fp::key(ld32(0xd0e284u)) != fp::key(0);
        wait_result(c, execution, !moving, false, first ? 19 : (moving ? 23 : 22));
        return true;
    }
    case WaitKind::scene_actor:
        c.budget -= 5;
        set32(c.r[4], address + 1648u + 1776u * argument);
        return invoke(c, execution, Phase::wait_scene_actor, 0x198550, depth + 2);
    case WaitKind::scene_handle: {
        const auto id = std::int16_t(ld16(address + 19408u + 2u * argument));
        const auto item = ld32(0xa7a7c4u) + 176u * std::uint32_t(id);
        const bool ready = !ld32(item);
        wait_result(c, execution, ready, false, ready ? 16 : 18);
        return true;
    }
    case WaitKind::task: {
        if (!ld8(address + 21380u)) {
            wait_result(c, execution, true, true, 10);
            return true;
        }
        const bool ready = !ld16(address + 21382u);
        wait_result(c, execution, ready, true, ready ? 16 : 12);
        return true;
    }
    case WaitKind::voice:
        c.budget -= 2;
        return invoke(c, execution, Phase::wait_voice, 0x153750, depth + 2);
    case WaitKind::mode:
        if (field_mode_busy && !execution.secondary) {
            execution.wake = Wake::mode;
        }
        wait_result(c, execution, !field_mode_busy, true, field_mode_busy ? 13 : 16);
        return true;
    default:
        wait_result(c, execution, false, false, 6);
        return true;
    }
}
}

// Retail 001B447C is a non-yielding actor predicate. The EVD invokes the
// same owner as other recompiled callers; retain its scratch registers,
// delay-slot load, and data-dependent scheduler charge at the source entry.
void actor_motion_pending(Cpu& c) {
    const auto actor = c.r[4].w[0];
    c.r[15].d[0] = ld64(actor + 272) & 256u;
    set32(c.r[2], 1);
    c.budget -= 4;
    if (c.r[15].d[0]) { c.budget -= 2; return; }
    c.r[14].sd[0] = std::int8_t(ld8(actor + 225));
    c.budget -= 4;
    if (c.r[14].sd[0] == 6) {
        c.r[14].sd[0] = std::int8_t(ld8(actor + 236));
        set32(c.r[15], 8);
        c.budget -= 4;
        if (c.r[14].sd[0] == 1) { c.budget -= 2; return; }
        c.budget -= 2;
        if (c.r[14].sd[0] == 8) { c.budget -= 2; return; }
    }
    c.r[15].d[0] = ld64(actor + 416);
    const auto mode = unsigned(c.r[15].d[0] >> 1) & 7u;
    set32(c.r[15], mode - 1);
    set32(c.r[2], mode == 1 || mode == 2);
    c.budget -= 7;
}

void begin_context(std::uint32_t address) {
    EventContext initial;
    initial.thread = kernel::current_thread();
    contexts.insert_or_assign(address, initial);
}

void end_context(std::uint32_t address) {
    contexts.erase(address);
}

void publish_labels(std::uint32_t address, const event::LabelIndex &index) {
    auto &scene = context_state(address);
    scene.labels = index.entries;
    scene.label_words = index.words;
}

std::uint32_t label_target(std::uint32_t address, std::uint32_t label, std::uint32_t offset) {
    const auto scene = contexts.find(address);
    if (scene == contexts.end() || !scene->second.label_words)
        throw std::runtime_error("event context has no linked labels");
    const auto &labels = scene->second.labels;
    label += offset;
    return label < labels.size() ? labels[label] : absent_label;
}

void set_branch_selector(std::uint32_t address, std::uint32_t value) {
    context_state(address).branch_selector = value;
}

std::uint32_t branch_selector(std::uint32_t address) {
    return context_state(address).branch_selector;
}

void snap_overlay(std::uint32_t address, OverlayLayer layer, std::uint32_t value) {
    auto& scene = context_state(address);
    scene.overlay(layer).snap(value);
    scene.refresh(layer);
}

void start_overlay(Cpu& c, std::uint32_t address, OverlayLayer layer, bool colored) {
    auto& scene = context_state(address);
    auto& overlay = scene.overlay(layer);
    overlay.colored = colored;
    if (colored) {
        for (unsigned i = 0; i < overlay.color.size(); ++i) {
            overlay.color[i] = fp::cvt_s_w(c.r[5 + i].w[0]);
        }
    }
    const auto normal_rate = overlay.animate(c.fcr31, c.r[colored ? 8 : 5].w[0],
        static_cast<std::int32_t>(c.r[colored ? 9 : 6].w[0]));
    scene.refresh(layer);
    c.budget -= 23 + (colored ? 19 : 0) + (normal_rate ? 0 : 6);
}

unsigned start_source_overlay(Cpu &c, OverlayLayer layer, bool colored) {
    const auto args = c.r[19].w[0] + 4u * c.r[20].w[0];
    if (colored) {
        for (unsigned i = 0; i < 5; ++i) set32(c.r[5 + i], ld32(args + 4 + 4 * i));
        start_overlay(c, c.r[18].w[0], layer, true);
        set32(c.r[14], ld32(args));
        c.budget -= 12;
        return 0x194f88;
    }
    const auto value = ld32(args + 4), duration = ld32(args + 8);
    if (static_cast<std::int32_t>(duration) > 0) {
        set32(c.r[5], value);
        set32(c.r[6], duration);
        start_overlay(c, c.r[18].w[0], layer, false);
        c.budget -= 13;
    } else {
        snap_overlay(c.r[18].w[0], layer, value);
        c.budget -= 14;
    }
    return 0x194ee0;
}

void apply_overlay(Cpu& c, std::uint32_t address, OverlayLayer layer) {
    auto& scene = context_state(address);
    auto& overlay = scene.overlay(layer);
    c.budget -= 16 + overlay.tick(c.fcr31);
    scene.refresh(layer);
    // Keep a held overlay visible while its current authored amount is nonzero.
    if (fp::key(overlay.current) == fp::key(0)) {
        c.budget -= 20;
        return;
    }
    const bool positive = fp::key(overlay.current) > fp::key(0);
    const auto rounded = fp::cvt_w_s(overlay.current);
    const auto extent = static_cast<std::int32_t>(positive ? rounded : 0u - rounded);
    const auto alpha = (std::uint32_t((std::min(extent, 255) + 1) >> 1) & 255u) << 24;
    std::uint32_t rgb{};
    int publication_cycles = positive ? (overlay.colored ? 228 : 218) : (overlay.colored ? 221 : 220);
    if (positive) {
        if (overlay.colored) {
            for (unsigned i = 0; i < overlay.color.size(); ++i) {
                publication_cycles += color_conversion_cycles(overlay.color[i]);
                const double color = std::bit_cast<float>(overlay.color[i]);
                if (color > 0.0) {
                    rgb |= (static_cast<std::uint32_t>(std::min(color, double(UINT32_MAX))) & 255u) << (8 * i);
                }
            }
        } else {
            rgb = 0xffffffu;
        }
    }
    // Both scripted overlay authors use source modes 0 or 2. Each selects
    // the same blend preset regardless of which sign supplies the color.
    screen_material_source::publish_blend(c, 0, 1, 128);
    screen_source::Draw draw;
    draw.count = 2;
    draw.blend = true;
    draw.fixed_uv = false;
    draw.vertices[0] = {27648, 29184, 0, rgb | alpha};
    draw.vertices[1] = {37888, 36352, 0, rgb | alpha};
    draw.material.second_context=draw.context!=0;
    const auto submit = screen_source::submit.load(std::memory_order_acquire);
    if (!submit || !submit(c, draw)) throw std::runtime_error("EVD overlay publication failed");
    screen_material_source::publish_blend(c, 0, 1, 128);
    c.budget -= publication_cycles;
}

void set_field_mode(bool busy) {
    field_mode_busy = busy;
}

void run(Cpu &c, std::uint32_t entry, std::uint32_t depth) {
    if (entry != primary_entry && entry != secondary_entry && entry != resume_entry)
        throw std::runtime_error("invalid event execution entry");
    const bool secondary = entry == secondary_entry;
    if (secondary && !c.r[5].w[0]) {
        c.budget -= 17;
        c.r[2].d[0] = 0;
        c.pc = c.r[31].w[0];
        return;
    }
    const auto thread = kernel::current_thread();
    const auto stack = c.r[29].w[0];
    if (thread < 0 || unsigned(thread) >= executions.size()) throw std::runtime_error("invalid event thread");
    auto& frames = executions[thread];
    Invocation id{thread, stack};
    auto active = frames.end();
    if (entry != resume_entry) {
        const auto source = c.r[5].w[0];
        c.budget -= secondary ? 10 : 18;
        const auto caller = c.r[31].w[0];
        id.second -= secondary ? 64u : 96u;
        if (frame_at(frames, id.second) != frames.end()) throw std::runtime_error("duplicate active event invocation");
        active = frames.emplace(frames.begin());
        active->first = id.second;
        auto &execution = active->second;
        execution.context = c.r[4].w[0];
        execution.source = source;
        execution.caller = caller;
        execution.phase = secondary ? Phase::command : Phase::begin_frame;
        execution.secondary = secondary;
        execution.dispatch_more = true;
        execution.campaign = secondary ? caller == 0x1961b4 :
            caller == 0x195338 && stack <= kRamSize - 24 && ld32(stack + 16) == 0x196190;
        try {
            if (!valid_invocation(id, execution)) throw std::runtime_error("invalid event execution frame");
            execution.bind();
        } catch (...) {
            frames.erase(active);
            throw;
        }

        if (secondary) {
            c.budget -= execution.current().kind == CommandKind::end ? 5 : 8;
            if (execution.current().ends_execution()) {
                c.budget -= 7;
                frames.erase(active);
                c.r[2].d[0] = 0;
                c.pc = caller;
                return;
            }
            c.budget -= 3;
            st32(id.second, 1);
        }
        set32(c.r[29], id.second);
    } else active = frame_at(frames, id.second);

    if (active == frames.end()) throw std::runtime_error("orphaned event execution continuation");
    auto &execution = active->second;
    const auto context = execution.context;
    const auto finish = [&] {
        const auto caller = execution.caller;
        c.budget -= execution.secondary ? 6 : 12;
        set32(c.r[29], id.second + (execution.secondary ? 64u : 96u));
        set32(c.r[31], caller);
        c.pc = caller;
        frames.erase(active);
    };

    for (;;) {
        switch (execution.phase) {
        case Phase::begin_frame:
            c.budget -= 2;
            if (!invoke(c, execution, Phase::input_ready, 0x107e4c, depth + 1)) return;
            continue;
        case Phase::input_ready:
            c.budget -= 2;
            if (!invoke(c, execution, Phase::text_ready, 0x13eaa8, depth + 1)) return;
            continue;
        case Phase::text_ready:
            st8(context + text_status, static_cast<std::uint8_t>(c.r[2].w[0]));
            c.budget -= 5;
            if (ld32(event_flags) & 4u) {
                finish();
                return;
            }
            c.budget -= 12;
            execution.dispatch_more = true;
            if (execution.wake != Wake::none) admit_wait(c, execution);
            else execution.phase = Phase::command;
            continue;
        case Phase::command: {
            const auto &command = execution.current();
            const bool extended = !execution.secondary && command.opcode > 0x103;
            c.budget -= execution.secondary ? 4 : 9;
            if (command.kind == CommandKind::effect) {
                // Retail handlers still perform the underlying game effects.
                // Their source ABI takes a guest word cursor and a mutable
                // continue flag, including when a handler runs nested events.
                st32(id.second, execution.dispatch_more ? 1u : 0u);
                set32(c.r[4], context);
                set32(c.r[5], execution.source);
                set32(c.r[6], command.word);
                set32(c.r[7], id.second);
                if (!invoke(c, execution, Phase::effect_return, extended ? 0x18d078 : 0x191538, depth + 1))
                    return;
                continue;
            }

            st8(context + cue_state, 0);
            // The unported scheduler still accounts for elapsed time before
            // calling a game service that can yield to another guest task.
            c.budget -= 19;
            if (command.kind != CommandKind::wait)
                c.budget -= 15 + (command.opcode >= 0x97 ? 26 : 19);
            switch (command.kind) {
            case CommandKind::end:
            case CommandKind::stop:
                c.budget -= 3;
                complete(c, execution, false, false);
                break;
            case CommandKind::clear_skip:
                st8(context + skip_state, 0);
                c.budget -= 2;
                [[fallthrough]];
            case CommandKind::marker:
                c.budget -= 11;
                complete(c, execution, true, execution.dispatch_more);
                break;
            case CommandKind::branch: {
                const auto word = label_target(context, command.operands[0] + branch_selector(context));
                c.budget -= word == absent_label ? 13 : 12;
                if (word != absent_label) execution.set_destination(word);
                complete(c, execution, false, execution.dispatch_more);
                break;
            }
            case CommandKind::choice:
            case CommandKind::choice_alternate: {
                const bool alternate = command.kind == CommandKind::choice_alternate;
                c.budget -= alternate ? 7 : 8;
                set32(c.r[4], context);
                set32(c.r[5], command.operands[1]);
                set32(c.r[6], alternate ? 1u : 0u);
                if (!invoke(c, execution, Phase::choice_return, 0x18bdd0, depth + 2)) return;
                break;
            }
            case CommandKind::dialogue:
            case CommandKind::dialogue_alternate: {
                const bool alternate = command.kind == CommandKind::dialogue_alternate;
                if (alternate && !ld32(dialogue_available)) {
                    c.budget -= 14;
                    complete(c, execution, true, execution.dispatch_more);
                    break;
                }
                c.budget -= alternate ? 11 : 9;
                set32(c.r[4], context);
                set32(c.r[5], alternate ? 1u : 0u);
                set32(c.r[6], command.operands[0]);
                set32(c.r[7], command.operands[1]);
                if (!invoke(c, execution, Phase::dialogue_return, 0x18cdf0, depth + 2)) return;
                break;
            }
            case CommandKind::wait: {
                const auto kind = command.operands[0];
                auto argument = command.operands[1];
                if (kind == 6 || kind == 7) {
                    if (argument == 2 || argument == 8) {
                        c.budget -= argument == 2 ? 33 : 35;
                        set32(c.r[4], 2);
                        if (!invoke(c, execution, Phase::actor_ready, 0x185d18, depth + 3)) return;
                        break;
                    }
                    c.budget -= 10;
                    argument = static_cast<std::uint32_t>(static_cast<std::int16_t>(argument));
                }
                c.budget -= 33 + 15 + 6;
                if (!wait_service(c, execution, argument, depth)) return;
                break;
            }
            case CommandKind::effect:
                throw std::runtime_error("unclassified native event effect");
            }
            continue;
        }
        case Phase::effect_return: {
            if (!execution.secondary) c.budget -= execution.current().opcode > 0x103 ? 2 : 1;
            execution.set_destination(c.r[2].w[0]);
            execution.dispatch_more = ld32(id.second) != 0;
            execution.phase = Phase::after_command;
            continue;
        }
        case Phase::actor_ready:
            c.budget -= 13 + 15 + 6;
            if (!wait_service(c, execution, ld8(c.r[2].w[0]) ? 8u : 2u, depth)) return;
            continue;
        case Phase::wait_cue_release:
            c.budget -= 2;
            set32(c.r[4], 21);
            if (!invoke(c, execution, Phase::wait_cue_confirm, 0x146a30, depth + 2)) return;
            continue;
        case Phase::wait_cue_confirm:
            wait_result(c, execution, true, true, 9);
            continue;
        case Phase::wait_actors:
            wait_result(c, execution, !c.r[2].d[0], true, c.r[2].d[0] ? 8 : 13);
            continue;
        case Phase::wait_actor:
            if (!c.r[2].d[0]) {
                wait_result(c, execution, true, true, 9);
                continue;
            }
            c.budget -= 4;
            set32(c.r[4], c.r[2].w[0]);
            actor_motion_pending(c);
            [[fallthrough]];
        case Phase::wait_actor_move:
            wait_result(c, execution, !c.r[2].d[0], true, c.r[2].d[0] ? 7 : 12);
            continue;
        case Phase::wait_actor_flag: {
            const auto actor = c.r[2].w[0];
            const bool ready = !actor || (ld64(actor + 208) & (1ull << 32)) != 0;
            wait_result(c, execution, ready, true, actor ? (ready ? 17 : 13) : 9);
            continue;
        }
        case Phase::wait_scene_actor:
            wait_result(c, execution, c.r[2].d[0] != 0, false, c.r[2].d[0] ? 7 : 9);
            continue;
        case Phase::wait_voice: {
            if (!c.r[2].d[0]) {
                wait_result(c, execution, true, true, 9);
                continue;
            }
            const bool ready = !ld8(context + 1151u);
            wait_result(c, execution, ready, true, ready ? 14 : 10);
            continue;
        }
        case Phase::wait_return: {
            const bool ready = c.r[2].d[0] != 0;
            c.budget -= ready ? 11 : 3;
            complete(c, execution, ready, ready && execution.dispatch_more);
            continue;
        }
        case Phase::choice_return: {
            const auto option = c.r[2].w[0];
            c.budget -= 4;
            if (option != absent_label) {
                const auto word = label_target(context, execution.current().operands[0] + option);
                c.budget -= 10;
                if (word != absent_label) execution.set_destination(word);
            }
            complete(c, execution, false, false);
            continue;
        }
        case Phase::dialogue_return: {
            const bool ready = c.r[2].d[0] != 0;
            c.budget -= ready ? 12 : 2;
            complete(c, execution, ready, false);
            continue;
        }
        case Phase::after_command: {
            if (execution.secondary) {
                c.budget -= execution.current().kind == CommandKind::end ? 5 : 7;
                if (execution.current().ends_execution()) {
                    if (execution.current().kind == CommandKind::stop) --c.budget;
                    finish();
                    return;
                }
                execution.phase = Phase::command;
                if (pause(c)) return;
                continue;
            }
            c.budget -= 3;
            const auto skip = ld8(context + skip_state);
            if (skip) {
                c.budget -= 5;
                if (execution.current().kind != CommandKind::clear_skip) c.budget -= 2;
                if (execution.current().kind != CommandKind::clear_skip &&
                    execution.current().kind != CommandKind::end) c.budget -= 2;
                if (!execution.current().stops_skip()) {
                    c.budget -= 11;
                    execution.phase = Phase::skip;
                    continue;
                }
            }
            if (!skip || execution.current().kind == CommandKind::stop) --c.budget;
            break;
        }
        case Phase::skip:
            execution.clear_wake();
            ++execution.cursor;
            c.budget -= 12;
            if (execution.current().kind != CommandKind::clear_skip) c.budget -= 2;
            if (execution.current().kind != CommandKind::clear_skip &&
                execution.current().kind != CommandKind::end) c.budget -= 2;
            if (!execution.current().stops_skip()) {
                if (pause(c)) return;
                continue;
            }
            if (execution.current().kind == CommandKind::stop) --c.budget;
            break;
        case Phase::frame_return:
            c.budget -= 2;
            execution.phase = Phase::begin_frame;
            if (pause(c)) return;
            continue;
        }

        c.budget -= 2;
        if (execution.dispatch_more) {
            execution.phase = Phase::command;
            if (pause(c)) return;
            continue;
        }
        c.budget -= 6;
        if (execution.current().kind == CommandKind::end) {
            finish();
            return;
        }
        c.budget -= 3;
        if (execution.current().kind == CommandKind::stop) {
            finish();
            return;
        }
        c.budget -= 2;
        set32(c.r[4], event_system);
        set32(c.r[5], context);
        if (!invoke(c, execution, Phase::frame_return, 0x18b828, depth + 1)) return;
    }
}

void discard_thread(int id) {
    if (id >= 0 && unsigned(id) < executions.size()) executions[id].clear();
    std::erase_if(contexts, [id](const auto& entry) { return entry.second.thread == id; });
}

void reset() {
    for (auto& stack : executions) stack.clear();
    contexts.clear();
    field_mode_busy = false;
}

void state(ps2::state::Stream &s) {
    s.tag("event-vm");
    std::size_t active_count{};
    if (s.saving()) for (const auto& frames : executions) active_count += frames.size();
    const auto count = s.count(active_count);
    Frames restored_frames;
    const auto transfer = [&](Invocation &id, Execution &execution) {
        s.pod(id.first);
        s.pod(id.second);
        s.pod(execution.context);
        s.pod(execution.source);
        s.pod(execution.caller);
        s.pod(execution.cursor);
        s.pod(execution.phase);
        s.pod(execution.secondary);
        s.pod(execution.campaign);
        s.pod(execution.dispatch_more);
        s.pod(execution.wake);
        // Preserve the checkpoint layout without retaining a second live
        // copy of overlay/mode state in every suspended invocation.
        std::uint8_t observed{};
        if (s.saving()) {
            if (execution.wake == Wake::mode) observed = field_mode_busy;
            else if (execution.wake == Wake::overlays) {
                if (auto it = contexts.find(execution.context); it != contexts.end()) observed = it->second.progressing;
            }
        }
        s.pod(observed);
        if (observed > (execution.wake == Wake::overlays ? 7u : 1u))
            throw std::runtime_error("invalid event wake state");
    };
    if (s.saving()) {
        for (unsigned thread = 0; thread < executions.size(); ++thread)
            for (auto& [sp, execution] : executions[thread]) {
                Invocation id{int(thread), sp};
                transfer(id, execution);
            }
    } else {
        for (std::uint32_t index = 0; index < count; ++index) {
            Invocation id{};
            Execution restored;
            transfer(id, restored);
            if (!valid_invocation(id, restored)) throw std::runtime_error("invalid event execution state");
            auto& frames = restored_frames[id.first];
            if (frame_at(frames, id.second) != frames.end()) throw std::runtime_error("duplicate event execution state");
            auto& execution = frames.emplace_back(id.second, std::move(restored)).second;
            execution.bind();
            if (execution.wake != Wake::none && execution.current().kind != CommandKind::wait) {
                throw std::runtime_error("event wake condition has no active wait command");
            }
        }
    }

    s.tag("eventwait");
    auto busy = field_mode_busy;
    s.pod(busy);
    const auto scene_count = s.count(contexts.size());
    const auto transfer_scene = [&](EventContext& scene) {
        s.pod(scene.thread);
        s.pod(scene.branch_selector);
        s.pod(scene.label_words);
        if (scene.label_words) s.pod(scene.labels);
        auto& wait = scene.wait;
        s.pod(wait.clock);
        s.pod(wait.deadline);
        s.pod(wait.remaining);
        s.pod(wait.active);
        s.pod(wait.frame_pending);
        for (auto& overlay : scene.overlays) {
            s.pod(overlay.current);
            s.pod(overlay.target);
            s.pod(overlay.velocity);
            s.pod(overlay.color);
            s.pod(overlay.colored);
            s.pod(overlay.queued);
        }
    };
    if (s.saving()) {
        for (auto& [address, scene] : contexts) {
            auto stored = address;
            s.pod(stored);
            transfer_scene(scene);
        }
    } else {
        std::map<std::uint32_t, EventContext> restored_scenes;
        for (std::uint32_t i = 0; i < scene_count; ++i) {
            std::uint32_t address{};
            EventContext scene;
            s.pod(address);
            transfer_scene(scene);
            const auto& wait = scene.wait;
            if (address < 0x100000 || address > kRamSize - context_minimum_bytes || (address & 3) ||
                scene.thread < 0 || scene.thread >= 256 || wait.clock > UINT64_MAX - 0x8000u ||
                scene.label_words > kRamSize / 4 ||
                (scene.label_words && std::ranges::any_of(scene.labels, [&](auto target) {
                    return target != absent_label && target >= scene.label_words;
                })) ||
                (wait.frame_pending && (!wait.active || wait.deadline <= wait.clock ||
                                        wait.deadline - wait.clock > 0x7fffu))) {
                throw std::runtime_error("invalid event wait context");
            }
            for (unsigned layer = 0; layer < scene.overlays.size(); ++layer) {
                scene.refresh(static_cast<OverlayLayer>(layer));
            }
            if (!restored_scenes.emplace(address, scene).second) {
                throw std::runtime_error("duplicate event wait context");
            }
        }
        executions.swap(restored_frames);
        contexts.swap(restored_scenes);
        field_mode_busy = busy;
    }
}
}
