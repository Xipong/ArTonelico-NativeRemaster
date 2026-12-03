#include "at1_event_vm.hpp"
#include "at1/event.hpp"
#include "ps2/generated.hpp"
#include "ps2/state.hpp"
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
constexpr std::uint32_t wait_active = 1111;
constexpr std::uint32_t wait_remaining = 1112;
constexpr std::uint32_t skip_state = 1114;
constexpr std::uint32_t text_status = 1118;
constexpr std::uint32_t label_table = 1184;
constexpr std::uint32_t branch_value = 23272;
constexpr std::uint32_t absent_label = 0xffffffffu;

enum class Phase : std::uint8_t {
    begin_frame, input_ready, text_ready, command, effect_return, actor_ready,
    wait_return, choice_return, dialogue_return, after_command, skip, frame_return,
};

struct Execution {
    std::uint32_t context{};
    std::uint32_t source{};
    std::uint32_t caller{};
    std::uint32_t cursor{};
    Phase phase{};
    bool secondary{};
    bool campaign{};
    bool dispatch_more{};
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

    void set_destination(std::uint32_t word) {
        if (word == current().word) return;
        if (cursor + 1 < program->instructions.size() && program->instructions[cursor + 1].word == word) {
            ++cursor;
            return;
        }
        cursor = static_cast<std::uint32_t>(program->command_index(word));
    }

    std::uint32_t destination(std::uint32_t label) const {
        // Stack programs can reference the parent's label table. Campaign
        // labels come from the mounted program that defined them.
        if (campaign && !secondary && label < event::label_slots)
            return program->labels.entries[label];
        const auto address = context + label_table + label * 4;
        if (address < 0x100000 || address > kRamSize - 4)
            throw std::runtime_error("invalid event label address");
        return ld32(address);
    }
};

using Invocation = std::pair<int, std::uint32_t>;
std::map<Invocation, Execution> executions;

bool valid_invocation(Invocation id, const Execution &execution) {
    const auto [thread, stack] = id;
    const auto stack_size = execution.secondary ? 64u : 96u;
    return thread >= 0 && thread < 256 && stack >= 0x100000 && stack <= kRamSize - stack_size &&
           execution.context >= 0x100000 && execution.context <= kRamSize - branch_value - 4 &&
           !((stack | execution.context) & 3) && !(execution.caller & 3) &&
           execution.phase <= Phase::frame_return;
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
    if (advance) ++execution.cursor;
    c.budget -= execution.secondary ? 11 : 12;
    set32(c.r[2], execution.current().word);
    execution.dispatch_more = dispatch_more;
    execution.phase = Phase::after_command;
}

bool wait_service(Cpu &c, Execution &execution, unsigned argument, std::uint32_t depth) {
    set32(c.r[4], execution.context);
    set32(c.r[5], execution.current().operands[0]);
    set32(c.r[6], argument);
    return invoke(c, execution, Phase::wait_return, 0x18c110, depth + 2);
}

bool tick_frame_wait(Cpu &c, std::uint32_t context, unsigned duration) {
    const bool active = ld8(context + wait_active) != 0;
    // Other wait types still use this state, including nested scene effects.
    const auto count = active ? ld16(context + wait_remaining) : static_cast<std::uint16_t>(duration);
    const auto remaining = static_cast<std::uint16_t>(count - 1);
    st16(context + wait_remaining, remaining);
    const bool ready = static_cast<std::int16_t>(remaining) <= 0;
    if (ready || !active) st8(context + wait_active, ready ? 0u : 1u);
    c.budget -= 28 + (active ? 0 : 3) + (ready ? 4 : 0);
    return ready;
}
}

void run(Cpu &c, std::uint32_t entry, std::uint32_t depth) {
    if (entry != primary_entry && entry != secondary_entry && entry != resume_entry)
        throw std::runtime_error("invalid event execution entry");
    const bool secondary = entry == secondary_entry;
    const auto thread = kernel::current_thread();
    const auto stack = c.r[29].w[0];
    Invocation id{thread, stack};
    if (entry != resume_entry) {
        const auto source = c.r[5].w[0];
        c.budget -= secondary ? 10 : 18;
        if (secondary && !source) {
            c.budget -= 7;
            c.r[2].d[0] = 0;
            c.pc = c.r[31].w[0];
            return;
        }
        const auto caller = c.r[31].w[0];
        id.second -= secondary ? 64u : 96u;
        auto [it, inserted] = executions.try_emplace(id);
        if (!inserted) throw std::runtime_error("duplicate active event invocation");
        auto &execution = it->second;
        execution.context = c.r[4].w[0];
        execution.source = source;
        execution.caller = caller;
        execution.phase = secondary ? Phase::command : Phase::begin_frame;
        execution.secondary = secondary;
        execution.dispatch_more = true;
        execution.campaign = secondary ? caller == 0x1961b4 :
            caller == 0x195338 && stack <= kRamSize - 24 && ld32(stack + 16) == 0x196190;
        if (!valid_invocation(id, execution)) throw std::runtime_error("invalid event execution frame");
        execution.bind();

        if (secondary) {
            c.budget -= execution.current().kind == CommandKind::end ? 5 : 8;
            if (execution.current().ends_execution()) {
                c.budget -= 7;
                executions.erase(it);
                c.r[2].d[0] = 0;
                c.pc = caller;
                return;
            }
            c.budget -= 3;
            st32(id.second, 1);
        }
        set32(c.r[29], id.second);
    }

    auto active = executions.find(id);
    if (active == executions.end()) throw std::runtime_error("orphaned event execution continuation");
    auto &execution = active->second;
    const auto context = execution.context;
    const auto finish = [&] {
        const auto caller = execution.caller;
        c.budget -= execution.secondary ? 6 : 12;
        set32(c.r[29], id.second + (execution.secondary ? 64u : 96u));
        set32(c.r[31], caller);
        c.pc = caller;
        executions.erase(active);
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
            execution.phase = Phase::command;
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
                const auto word = execution.destination(command.operands[0] + ld32(context + branch_value));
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
                if (!kind) {
                    set32(c.r[2], tick_frame_wait(c, context, argument) ? 1u : 0u);
                    execution.phase = Phase::wait_return;
                    break;
                }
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
                const auto word = execution.destination(execution.current().operands[0] + option);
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
    const auto first = executions.lower_bound({id, 0});
    const auto end = executions.upper_bound({id, UINT32_MAX});
    executions.erase(first, end);
}

void reset() { executions.clear(); }

void state(ps2::state::Stream &s) {
    s.tag("event-vm");
    const auto count = s.count(executions.size());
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
    };
    if (s.saving()) {
        for (auto &[id, execution] : executions) {
            auto stored = id;
            transfer(stored, execution);
        }
    } else {
        std::map<Invocation, Execution> restored_invocations;
        for (std::uint32_t index = 0; index < count; ++index) {
            Invocation id{};
            Execution restored;
            transfer(id, restored);
            if (!valid_invocation(id, restored)) throw std::runtime_error("invalid event execution state");
            auto [entry, inserted] = restored_invocations.emplace(id, std::move(restored));
            if (!inserted) throw std::runtime_error("duplicate event execution state");
            entry->second.bind();
        }
        executions.swap(restored_invocations);
    }
}
}
