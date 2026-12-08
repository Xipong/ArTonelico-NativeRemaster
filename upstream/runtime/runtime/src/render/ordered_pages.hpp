#pragma once

#include <atomic>
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace ps2::renderer::queue {

// Single producer and single consumer; the owning journal publishes its
// sequence frontier with release/acquire. Pages are storage, not work credits.
// Neither owner accesses an element owned by the other. The consumer may only
// advance to an index already published by the producer.
template<class T>
class OrderedPages {
    // Allocate only the typed cells that this page actually carries. Their
    // addresses stay stable while the single producer grows the next block.
    // Each published command points directly at its own cell. The consumer
    // never reads the producer's allocation cursor or block vector.
    struct OperandStorage {
        virtual ~OperandStorage()=default;
        virtual void retire(void *cell) noexcept=0;
    };
    template<class U> struct Operands final : OperandStorage {
        using Cell=std::optional<U>;
        explicit Operands(std::size_t size):remaining(size) {}
        std::vector<std::unique_ptr<Cell[]>> blocks;
        std::size_t remaining,capacity{},used{};
        Cell *append() {
            if(used==capacity) {
                // Small allocations start with one cache-friendly block.
                // Dense pages grow geometrically up to the exact page bound.
                const auto first=std::max(std::size_t{1},std::size_t{512}/sizeof(Cell));
                const auto count=std::min(remaining,capacity ? 2*capacity : first);
                assert(count);
                blocks.push_back(std::make_unique<Cell[]>(count));
                remaining-=count;
                capacity=count;
                used=0;
            }
            auto *cell=&blocks.back()[used];
            cell->emplace();
            ++used;
            return cell;
        }
        void retire(void *cell) noexcept override {static_cast<Cell *>(cell)->reset();}
    };
    struct Page {
        explicit Page(std::uint64_t first, std::size_t count)
            : first(first), items(std::make_unique_for_overwrite<T[]>(count)) {}
        const std::uint64_t first;
        std::unique_ptr<T[]> items;
        std::unique_ptr<OperandStorage> operands,extended_payloads;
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
    // Valid only while the owning journal keeps the first entry unpublished.
    struct Cursor { Page *page; };
    Cursor producer_cursor() const noexcept { return {write_}; }
    template<class Visit>
    bool all(Cursor cursor,std::uint64_t first,std::uint64_t end,Visit visit) const {
        for(auto sequence=first;sequence!=end;++sequence) {
            if(sequence-cursor.page->first==size_)cursor.page=cursor.page->next.load(std::memory_order_relaxed);
            assert(cursor.page && sequence>=cursor.page->first && sequence-cursor.page->first<size_);
            if(!visit(cursor.page->items[sequence-cursor.page->first]))return false;
        }
        return true;
    }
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

    // Preparing across a boundary can fail or precede a refused post; it
    // does not transfer the producer's current page or publish the marker.
    template<class U,bool ExtendedPayload=false>
    std::optional<U> *append_operand(std::uint64_t sequence) {
        assert(write_ && sequence >= write_->first);
        auto *page = write_;
        if (sequence - write_->first >= size_) {
            assert(sequence - write_->first == size_);
            if (!reserved_) reserved_ = std::make_unique<Page>(sequence, size_);
            page = reserved_.get();
        }
        auto &pool=ExtendedPayload ? page->extended_payloads : page->operands;
        if (!pool)pool=std::make_unique<Operands<U>>(size_);
        return static_cast<Operands<U> *>(pool.get())->append();
    }
    void retire_operand(void *cell) noexcept {
        assert(read_ && read_->operands && cell);
        read_->operands->retire(cell);
    }
};

} // namespace ps2::renderer::queue
