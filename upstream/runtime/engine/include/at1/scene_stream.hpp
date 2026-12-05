#pragma once

#include "scene_transport.hpp"

namespace at1::scene_transport {

// Required, ordered scene work has one author and one render consumer. The
// render queue orders the tickets. This stream owns their nontrivial payloads. Unlike an
// optional WorkPool, the next slot is always the next credit to retire.
template<std::size_t Capacity, class Group>
class WorkStream {
    using Item = OwnedWork<Group>;
    static_assert(Capacity > 0);
    static_assert(std::is_nothrow_move_constructible_v<Item>);
    static_assert(std::is_nothrow_move_assignable_v<Group>);
    static_assert(std::atomic<std::uint32_t>::is_always_lock_free);

    enum : std::uint32_t { free, occupied, waiting };
    struct Slot {
        std::atomic<std::uint32_t> state{free};
        std::uint64_t serial{};
        std::optional<Item> work;
    };
    using Notify = void (*)(std::atomic<std::uint32_t> &);
    std::array<Slot, Capacity> slots_;
    Notify notify_;
    alignas(64) std::size_t write_{}; // author only
    std::uint64_t next_serial_{1};
    alignas(64) std::size_t read_{}; // render owner only
    std::size_t offset_{}; // next member of the current ordered ticket

    void release(Slot &slot) noexcept {
        slot.work.reset();
        // Publish destruction before the author reuses this exact slot. The
        // exchange also closes the waiter-arm race; normal retirement makes
        // no syscall and never writes a shared completion counter.
        if (slot.state.exchange(free, std::memory_order_acq_rel) == waiting)
            notify_(slot.state);
    }

public:
    explicit WorkStream(Notify notify) noexcept : notify_(notify) {}

    // Producer only. Callback/refusal semantics are the same as WorkPool:
    // false must leave no marker, and every refusal preserves the input.
    // The producer may only access a returned slot while its bus marker
    // remains unpublished. Observing that boundary is the caller's duty.
    template<class Post>
    [[nodiscard]] Publish try_publish(Stamp stamp, Group &&group, Post &&post,
                                      Group **unpublished=nullptr) noexcept {
        static_assert(std::is_nothrow_invocable_r_v<bool, Post, const Ticket &>);
        if (!stamp) return Publish::invalid_stamp;
        if (!next_serial_) return Publish::exhausted;
        auto &slot = slots_[write_];
        if (slot.state.load(std::memory_order_acquire) != free) return Publish::full;
        const Ticket ticket{next_serial_++, write_};
        slot.work.emplace(Item{stamp, std::move(group)});
        auto *const queued=unpublished ? &slot.work->group : nullptr;
        slot.serial = ticket.serial;
        slot.state.store(occupied, std::memory_order_release);
        if (std::invoke(std::forward<Post>(post), ticket)) {
            if (unpublished) *unpublished=queued;
            write_ = (write_ + 1) % Capacity;
            return Publish::queued;
        }
        group = std::move(slot.work->group);
        release(slot);
        return Publish::bus_refused;
    }

    // Flush the owning bus before waiting, so the consumer can reach this
    // slot. Only a genuinely blocked producer arms a wake, on its own credit.
    template<class Wait>
    void wait_for_space(Wait &&wait) {
        auto &slot = slots_[write_];
        std::uint32_t expected = occupied;
        if (!slot.state.compare_exchange_strong(expected, waiting,
                std::memory_order_acq_rel, std::memory_order_acquire)) return;
        while (slot.state.load(std::memory_order_acquire) == waiting)
            std::invoke(wait, slot.state, std::uint32_t(waiting));
    }

    template<class Visit>
    [[nodiscard]] Delivery consume(Ticket ticket, Stamp current, Visit &&visit,
                                   StampScope scope=StampScope::target)
        noexcept(std::is_nothrow_invocable_v<Visit, const Item &>) {
        return resume(ticket, current, [&](const Item &item, std::size_t &) {
            std::invoke(std::forward<Visit>(visit), item);
            return Delivery::delivered;
        }, scope);
    }

    // A partially consumed head retains both its credit and its payload.
    // Recheck the stamp on each visit, including after a resize or reset.
    template<class Visit>
    [[nodiscard]] Delivery resume(Ticket ticket, Stamp current, Visit &&visit,
                                  StampScope scope=StampScope::target) {
        if (!ticket.serial || ticket.slot != read_) return Delivery::unknown_ticket;
        auto &slot = slots_[read_];
        if (slot.state.load(std::memory_order_acquire) == free || slot.serial != ticket.serial)
            return Delivery::unknown_ticket;
        struct Retire {
            WorkStream &stream;
            Slot &slot;
            bool complete=true;
            ~Retire() {
                if (!complete) return;
                stream.offset_ = 0;
                stream.read_ = (stream.read_ + 1) % Capacity;
                stream.release(slot);
            }
        } retire{*this, slot};
        if (!current || slot.work->stamp.scene != current.scene ||
            (scope==StampScope::target && slot.work->stamp.layout != current.layout)) return Delivery::stale;
        const auto result = std::invoke(std::forward<Visit>(visit), std::as_const(*slot.work), offset_);
        retire.complete = result != Delivery::partial && result != Delivery::waiting;
        return result;
    }

    // Only after both owners stop. Live reset/layout changes still
    // use ordered stamps, preserving the material side effects of old draws.
    void reset_quiescent() noexcept {
        for (auto &slot : slots_) release(slot);
        read_ = write_;
        offset_ = 0;
    }
};

} // namespace at1::scene_transport
