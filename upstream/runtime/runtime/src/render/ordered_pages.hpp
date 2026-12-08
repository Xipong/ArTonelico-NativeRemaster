#pragma once

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace ps2::renderer::queue {

// Single producer and single consumer; the owning journal publishes its
// sequence frontier with release/acquire. Pages are storage, not work credits.
// Neither owner accesses an element owned by the other. The consumer may only
// advance to an index already published by the producer.
template<class T>
class OrderedPages {
    struct Page {
        explicit Page(std::uint64_t first, std::size_t count)
            : first(first), items(std::make_unique_for_overwrite<T[]>(count)) {}
        const std::uint64_t first;
        std::unique_ptr<T[]> items;
        std::shared_ptr<void> operands;
        std::atomic<Page *> next{nullptr};
    };
    std::size_t size_{};
    alignas(64) Page *write_{};
    // A prepared operand is not a command. Keep its page private until put()
    // acquires the next slot, so a failed/refused put cannot orphan the
    // preceding still-extensible marker.
    std::unique_ptr<Page> reserved_;
    alignas(64) Page *read_{};

public:
    OrderedPages() = default;
    OrderedPages(const OrderedPages &) = delete;
    OrderedPages &operator=(const OrderedPages &) = delete;
    ~OrderedPages() {
        // Only at quiescence. Destroy the unread suffix without recursion.
        while (read_) {
            auto *next = read_->next.load(std::memory_order_relaxed);
            delete read_;
            read_ = next;
        }
    }

    void start(std::size_t count) {
        assert(count && !write_);
        auto page = std::make_unique<Page>(0, count);
        size_ = count;
        read_ = write_ = page.release();
    }

    T &producer_at(std::uint64_t sequence) {
        assert(write_ && sequence >= write_->first);
        if (sequence - write_->first >= size_) {
            assert(sequence - write_->first == size_);
            auto page = reserved_ ? std::move(reserved_) : std::make_unique<Page>(sequence, size_);
            assert(page->first == sequence);
            auto *previous = write_;
            write_ = page.release();
            // The producer never touches the preceding page after this store.
            previous->next.store(write_, std::memory_order_release);
        }
        return producer_existing(sequence);
    }
    T &producer_existing(std::uint64_t sequence) noexcept {
        assert(write_ && sequence >= write_->first && sequence - write_->first < size_);
        return write_->items[sequence - write_->first];
    }
    T &consumer_at(std::uint64_t sequence) noexcept {
        assert(read_ && sequence >= read_->first);
        while (sequence - read_->first >= size_) {
            auto *previous = read_;
            read_ = previous->next.load(std::memory_order_acquire);
            assert(read_);
            delete previous;
        }
        return read_->items[sequence - read_->first];
    }

    // One typed operand array per page, allocated only on pages that actually
    // carry such operands. Preparing storage precedes publication of a marker.
    template<class U>
    U &prepare_operand(std::uint64_t sequence) {
        assert(write_ && sequence >= write_->first);
        auto *page = write_;
        if (sequence - write_->first >= size_) {
            assert(sequence - write_->first == size_);
            if (!reserved_) reserved_ = std::make_unique<Page>(sequence, size_);
            page = reserved_.get();
        }
        if (!page->operands)
            page->operands = std::shared_ptr<void>(new U[size_], std::default_delete<U[]>());
        return static_cast<U *>(page->operands.get())[sequence - page->first];
    }
    template<class U>
    U &producer_operand(std::uint64_t sequence) noexcept {
        assert(write_ && write_->operands && sequence >= write_->first && sequence - write_->first < size_);
        return static_cast<U *>(write_->operands.get())[sequence - write_->first];
    }
    template<class U>
    U &consumer_operand(std::uint64_t sequence) noexcept {
        assert(read_ && read_->operands && sequence >= read_->first && sequence - read_->first < size_);
        return static_cast<U *>(read_->operands.get())[sequence - read_->first];
    }
};

} // namespace ps2::renderer::queue
