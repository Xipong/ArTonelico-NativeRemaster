#pragma once

#include "effect_author.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <type_traits>
#include <utility>

namespace at1::scene_transport {

// The author snapshots both IDs when it starts collecting work. The render
// owner supplies its current IDs at delivery; neither ID is a guest address
// or a frame counter that can rewind at load. Zero means no admitted target.
struct Stamp {
    std::uint64_t scene{}, layout{};
    explicit operator bool() const noexcept { return scene != 0 && layout != 0; }
    bool operator==(const Stamp &) const = default;
};

template<class Group>
struct OwnedWork {
    Stamp stamp;
    Group group;
};
using Work = OwnedWork<effect_author::Group>;

// Only this value crosses a byte-copy bus. Its scope is one WorkPool lifetime;
// every accepted marker is forwarded unchanged to the sole render consumer.
struct Ticket {
    std::uint64_t serial{}, slot{};
};
static_assert(std::is_trivially_copyable_v<Ticket>);

enum class Publish { queued, invalid_stamp, full, bus_refused, exhausted };
enum class Delivery { delivered, stale, unknown_ticket, partial, waiting };
enum class StampScope { target, source };

// SPSC storage, not a FIFO or a scheduler: only consumption of a marker from
// the owning bus can deliver work. One slot is charged per authored Group
// through the end of recording, including any relay and unpublished bus batch.
// The bound is on in-flight groups, not on the author's asset/allocation sizes.
template<std::size_t Capacity, class Group = effect_author::Group>
class WorkPool {
    using Item = OwnedWork<Group>;
    static_assert(Capacity > 0);
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    static_assert(std::is_nothrow_move_constructible_v<Item>);
    static_assert(std::is_nothrow_move_assignable_v<Group>);

    struct Slot {
        std::atomic<std::uint64_t> serial{0};
        std::optional<Item> work;
        void release() noexcept {
            work.reset();
            serial.store(0, std::memory_order_release);
        }
    };
    struct Release {
        Slot &slot;
        ~Release() { slot.release(); }
    };

public:
    // Producer only. The bus callback must not throw or retain the argument's
    // address. True means it copied the marker (possibly already observed),
    // false means it left no marker. Use a nonblocking callback to refuse
    // instead of waiting when the byte bus itself runs out of space.
    // Every refusal leaves group intact. queued means transport admission only,
    // not permission to skip the original author or a render-success receipt.
    template<class Post>
    [[nodiscard]] Publish try_publish(Stamp stamp, Group &&group, Post &&post) noexcept {
        static_assert(std::is_nothrow_invocable_r_v<bool, Post, const Ticket &>);
        if (!stamp) return Publish::invalid_stamp;
        if (!next_serial_) return Publish::exhausted; // never reuse a ticket
        for (std::size_t examined = 0; examined < slots_.size(); ++examined) {
            const auto i=(next_slot_+examined)%slots_.size();
            auto &slot = slots_[i];
            if (slot.serial.load(std::memory_order_acquire)) continue;
            const Ticket ticket{next_serial_++, i};
            slot.work.emplace(stamp, std::move(group));
            slot.serial.store(ticket.serial, std::memory_order_release);
            if (std::invoke(std::forward<Post>(post), ticket)) {
                next_slot_=(i+1)%slots_.size();
                return Publish::queued;
            }
            Release release{slot}; // a refused ticket cannot have a consumer
            group = std::move(slot.work->group);
            return Publish::bus_refused;
        }
        return Publish::full;
    }

    // Render owner only, in actual bus order. Do not retain a Work reference
    // or reenter consumption. Empty current (or mismatched generation) retires
    // the group without calling visit. Source-only visits can commit ordered
    // state across layout changes; they must still compare layout to rasterize.
    // A relay refusal must forward the ticket marked for discard.
    template<class Visit>
    [[nodiscard]] Delivery consume(Ticket ticket, Stamp current, Visit &&visit,
                                   StampScope scope=StampScope::target)
        noexcept(std::is_nothrow_invocable_v<Visit, const Item &>) {
        return consume_owned(ticket,current,[&](Item &&work)
                noexcept(std::is_nothrow_invocable_v<Visit, const Item &>) {
            std::invoke(std::forward<Visit>(visit), std::as_const(work));
        },scope);
    }

    // Consume a ticket once and allow the render owner to transfer its
    // allocations into a retained immutable plan without cloning them.
    template<class Visit>
    [[nodiscard]] Delivery consume_owned(Ticket ticket, Stamp current, Visit &&visit,
                                         StampScope scope=StampScope::target)
        noexcept(std::is_nothrow_invocable_v<Visit, Item &&>) {
        if (!ticket.serial || ticket.slot >= slots_.size()) return Delivery::unknown_ticket;
        auto &slot = slots_[ticket.slot];
        if (slot.serial.load(std::memory_order_acquire) != ticket.serial) return Delivery::unknown_ticket;
        Release release{slot};
        if (!current || slot.work->stamp.scene != current.scene ||
            (scope==StampScope::target && slot.work->stamp.layout != current.layout)) return Delivery::stale;
        std::invoke(std::forward<Visit>(visit), std::move(*slot.work));
        return Delivery::delivered;
    }

    // Only once producer, relay and consumer are quiescent. Runtime reset or
    // layout barriers with live peers must change Stamp in bus order instead.
    void reset_quiescent() noexcept {
        for (auto &slot : slots_) slot.release();
    }

private:
    std::array<Slot, Capacity> slots_;
    std::size_t next_slot_{}; // producer only; avoid rescanning each occupied prefix
    std::uint64_t next_serial_ = 1; // producer only, survives reset_quiescent()
};

} // namespace at1::scene_transport
