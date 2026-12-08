#pragma once

#include "at1/hse_source.hpp"
#include "ps2/fpu.hpp"
#include "ps2/memory.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace ps2::at1_hse_timeline {

// HSE commands with zero duration are control points. They can be selected
// explicitly, but timed playback crosses consecutive zero-duration cels.
struct Cel {
    std::uint16_t duration{};
    std::int16_t next{}, previous{-1};
    std::uint16_t group{};
    std::int16_t x{},y{};
};

using Group = std::vector<::at1::hse_source::Part>;

class Timeline {
public:
    Timeline(unsigned commands,unsigned count,unsigned counts=0,unsigned parts=0,unsigned groups=0) {
        if (!commands || commands > kRamSize || 10 * count > kRamSize - commands) return;
        cels_.resize(count);
        std::int16_t previous = -1;
        for (unsigned index = 0; index < count; ++index) {
            auto &cel = cels_[index];
            const auto source=commands+10*index;
            cel.duration=ld16(source+2);
            cel.group=ld16(source);
            cel.x=static_cast<std::int16_t>(ld16(source+6));
            cel.y=static_cast<std::int16_t>(ld16(source+8));
            cel.previous = previous;
            if (cel.duration) previous = static_cast<std::int16_t>(index);
        }
        auto next = static_cast<std::int16_t>(count);
        for (unsigned index = count; index > 0; --index) {
            auto &cel = cels_[index - 1];
            cel.next = next;
            if (cel.duration) next = static_cast<std::int16_t>(index - 1);
        }
        if(!counts || !parts || groups>127 || counts>kRamSize-groups || parts>kRamSize-4*groups)return;
        groups_.resize(groups);
        for(const auto &cel : cels_) {
            if(cel.group>=groups || groups_[cel.group])continue;
            const auto first=ld32(parts+4*cel.group);
            const auto size=static_cast<std::int8_t>(ld8(counts+cel.group));
            if(size<0 || (size && (!first || (first&3u) || first>kRamSize-28u*unsigned(size))))continue;
            auto group=std::make_shared<Group>();
            group->reserve(unsigned(size));
            if (size) {
                constexpr unsigned part_bytes = 28;
                const auto *source = ram_access_range(first, part_bytes * unsigned(size));
                for (unsigned index = 0; index < unsigned(size); ++index) {
                    const auto offset = part_bytes * index;
                    group->push_back(::at1::hse_source::decode_part(
                        std::span<const std::uint8_t, part_bytes>(source + offset, part_bytes),
                        first + offset));
                }
            }
            groups_[cel.group]=std::move(group);
        }
    }

    int size() const { return static_cast<int>(cels_.size()); }
    const Cel &operator[](int index) const { return cels_[index]; }

    std::shared_ptr<const Group> group(const Cel &cel) const {
        return cel.group<groups_.size() ? groups_[cel.group] : nullptr;
    }

private:
    std::vector<Cel> cels_;
    std::vector<std::shared_ptr<const Group>> groups_;
};

// The remaining HSE loaders still hand around the normalized descriptor.
// Invalidate at loader publication and retirement. A checkpoint can recreate
// the same timeline on first use from its restored resource.
struct LoadedTimeline {
    unsigned commands{}, count{},counts{},parts{},groups{};
    Timeline timeline;
};
inline std::unordered_map<unsigned, LoadedTimeline> loaded;
inline void retire(unsigned descriptor) { loaded.erase(descriptor); }
inline void reset() { loaded.clear(); }
inline void retire_table(unsigned resource) {
    if (!resource || resource > kRamSize - 20 || static_cast<std::int16_t>(ld16(resource + 2)) > 0) return;
    const auto table = ld32(resource + 4);
    const auto count = static_cast<std::int16_t>(ld16(resource + 16));
    if (!table || table > kRamSize || count <= 0 ||
        20u * static_cast<unsigned>(count) > kRamSize - table) return;
    for (unsigned index = 0; index < static_cast<unsigned>(count); ++index)
        retire(table + 20u * index);
}
inline const Timeline &resolve(unsigned table, std::uint16_t animation) {
    const auto descriptor = std::uint64_t(table) + 20u * animation;
    static const Timeline empty(0, 0);
    if (!table || descriptor > kRamSize - 20) return empty;
    const unsigned address = static_cast<unsigned>(descriptor);
    const auto commands = ld32(address + 4);
    const auto count = ld8(address);
    const auto groups=ld8(address+8);
    const auto counts=ld32(address+12),parts=ld32(address+16);
    auto found = loaded.find(address);
    if(found!=loaded.end() && found->second.commands==commands && found->second.count==count &&
       found->second.counts==counts && found->second.parts==parts && found->second.groups==groups)
        return found->second.timeline;
    return loaded.insert_or_assign(address, LoadedTimeline{commands,count,counts,parts,groups,
        Timeline(commands,count,counts,parts,groups)})
        .first->second.timeline;
}
inline void publish(unsigned descriptor) {
    retire(descriptor);
    resolve(descriptor, 0);
}

constexpr unsigned finished = 1u, paused = 8u, repeat = 64u, reverse = 128u;

struct Playback {
    std::int16_t animation{}, cel{}, time{};
    std::uint32_t speed{}, flags{};
};

enum class Action { tick, reverse_tick, rewind, select_animation, select_cel };

// The game interprets time as a signed halfword. Keep that domain at the
// actor boundary, plus the original HSE rounding for fractional speed.
struct Transition {
    Playback playback;
    int clock_charge{};

    void rewind(const Timeline &timeline, std::uint32_t &fcr) {
        clock_charge += 5;
        if (!timeline.size()) return;
        playback.cel = static_cast<std::int16_t>(timeline.size() - 1);
        playback.time = reverse_start(timeline[playback.cel].duration, fcr);
        playback.flags &= ~finished;
        clock_charge += 27;
    }

    void select_cel(const Timeline &timeline, std::int64_t requested, std::uint32_t &fcr) {
        clock_charge += 12;
        if (playback.animation < 0) return;
        clock_charge += requested < 0 ? 3 : requested < timeline.size() ? 10 : 12;
        const auto choice = static_cast<std::int16_t>(
            requested < 0 ? 0 : std::min<std::int64_t>(requested, timeline.size() - 1));
        playback.time = 0;
        playback.cel = choice;
        clock_charge += 14;
        if (playback.flags & reverse) {
            clock_charge += 5;
            rewind(timeline, fcr);
            playback.cel = static_cast<std::int16_t>(playback.cel - choice);
        }
        playback.flags &= ~finished;
    }

    void step_back(const Timeline &timeline, std::uint32_t &fcr) {
        clock_charge += 5;
        if (playback.animation < 0) return;
        clock_charge += 7;
        if (!(playback.flags & paused)) {
            playback.time = static_cast<std::int16_t>(playback.time - 1);
            clock_charge += 4;
        }
        if (playback.time >= 0) return;
        const int from = playback.cel;
        const int previous = from >= 0 && from < timeline.size() ? timeline[from].previous : -1;
        clock_charge += 9;
        if (from > 0 && from <= timeline.size()) {
            clock_charge += 13;
            const int skipped = from - previous - 1;
            if (skipped) clock_charge += 4 + 11 * skipped - (previous < 0 ? 6 : 0);
        }
        if (previous < 0) {
            playback.cel = playback.time = 0;
            playback.flags |= finished;
            clock_charge += 6;
            return;
        }
        playback.cel = static_cast<std::int16_t>(previous);
        playback.time = reverse_start(timeline[previous].duration, fcr);
        clock_charge += 18;
    }

    void tick(const Timeline &timeline, std::uint32_t &fcr) {
        if (playback.flags & reverse) {
            clock_charge += 16;
            step_back(timeline, fcr);
            return;
        }
        clock_charge += 16;
        if (playback.animation < 0 || !timeline.size()) return;
        clock_charge += 4;
        if (!(playback.flags & paused)) {
            clock_charge += 8;
            if ((playback.flags & (repeat | finished)) == (repeat | finished)) {
                clock_charge += 3;
                select_cel(timeline, 0, fcr);
            }
            playback.time = static_cast<std::int16_t>(playback.time + 1);
        }
        if (playback.cel < 0 || playback.cel >= timeline.size()) return;
        auto duration = timeline[playback.cel].duration;
        clock_charge += 14;
        if (!duration) {
            const int next = timeline[playback.cel].next;
            clock_charge += 5 + 21 * (next - playback.cel);
            playback.cel = static_cast<std::int16_t>(next);
            if (next == timeline.size()) {
                --playback.cel;
                playback.flags |= finished;
                clock_charge -= 3;
            }
            duration = timeline[playback.cel].duration;
        }
        const auto threshold = fp::ee::mul(fcr, fp::cvt_s_w(duration), playback.speed);
        const auto time = fp::cvt_s_w(static_cast<std::uint32_t>(playback.time));
        const bool reached = fp::key(threshold) <= fp::key(time);
        fcr = (fcr & ~kFpuCondition) | (reached ? kFpuCondition : 0);
        clock_charge += 20;
        if (!reached) return;
        clock_charge += 10;
        playback.time = 0;
        if (playback.cel + 1 < timeline.size()) {
            ++playback.cel;
        } else {
            playback.time = reverse_start(duration, fcr);
            playback.flags |= finished;
            clock_charge += 22;
        }
    }

private:
    std::int16_t reverse_start(std::uint16_t duration, std::uint32_t &fcr) const {
        const auto last_tick = fp::ee::sub(fcr, fp::cvt_s_w(duration), playback.speed);
        return static_cast<std::int16_t>(fp::cvt_w_s(fp::ee::mul(fcr, last_tick, playback.speed)));
    }
};

template<Action action>
inline void run(Cpu &cpu) {
    const auto actor = cpu.r[4].w[0];
    if (actor <= kRamSize - 152) {
        const Playback original{
            static_cast<std::int16_t>(ld16(actor + 124)),
            static_cast<std::int16_t>(ld16(actor + 126)),
            static_cast<std::int16_t>(ld16(actor + 128)),
            ld32(actor + 48), ld32(actor + 148)};
        Transition state{original};
        if constexpr (action == Action::select_animation)
            state.playback.animation = static_cast<std::int16_t>(cpu.r[5].w[0]);
        static const Timeline empty(0, 0);
        const auto &timeline = state.playback.animation < 0 ? empty :
            resolve(ld32(actor + 8), static_cast<std::uint16_t>(state.playback.animation));
        if constexpr (action == Action::tick) state.tick(timeline, cpu.fcr31);
        if constexpr (action == Action::reverse_tick) state.step_back(timeline, cpu.fcr31);
        if constexpr (action == Action::rewind) state.rewind(timeline, cpu.fcr31);
        if constexpr (action == Action::select_animation) {
            state.clock_charge += 8;
            state.select_cel(timeline, 0, cpu.fcr31);
        }
        if constexpr (action == Action::select_cel)
            state.select_cel(timeline, cpu.r[5].sd[0], cpu.fcr31);

        const auto &changed = state.playback;
        if (changed.animation != original.animation) st16(actor + 124, changed.animation);
        if (changed.cel != original.cel) st16(actor + 126, changed.cel);
        if (changed.time != original.time) st16(actor + 128, changed.time);
        if (changed.flags != original.flags) st32(actor + 148, changed.flags);
        // Guest tasks still share this clock. Process the completed logical
        // transition as one operation and charge the original aggregate time.
        cpu.budget -= state.clock_charge;
    }
    cpu.pc = cpu.r[31].w[0];
}

} // namespace ps2::at1_hse_timeline
