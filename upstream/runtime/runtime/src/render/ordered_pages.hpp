#pragma once

#include <atomic>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>

namespace ps2::renderer::queue {

// Single producer and single consumer; the owning journal publishes its
// sequence frontier with release/acquire. Pages are storage, not work credits.
// Neither owner accesses an element owned by the other. The consumer may only
// advance to an index already published by the producer.
template<class T>
class OrderedPages {
    // Reserve addressed storage without constructing every operand on
    // mixed command pages. Construction and the bitset are producer-only
    // until the page retires. Consumers use only published, live elements.
    template<class U> struct Operands {
        explicit Operands(std::size_t count)
            : size(count),words(std::make_unique<std::uint64_t[]>((count+63)/64)),
              data(std::allocator<U>{}.allocate(count)) {}
        Operands(const Operands &)=delete;
        ~Operands() {
            for(std::size_t i=0;i<(size+63)/64;++i)
                for(auto bits=words[i];bits;bits&=bits-1)
                    std::destroy_at(data+i*64+std::countr_zero(bits));
            std::allocator<U>{}.deallocate(data,size);
        }
        const std::size_t size;
        std::unique_ptr<std::uint64_t[]> words;
        U *const data;

        U &prepare(std::size_t index) {
            auto &word=words[index/64];
            const auto mask=std::uint64_t{1}<<(index%64);
            if(!(word&mask)) {
                ::new (static_cast<void *>(data+index)) U;
                word|=mask;
            }
            return at(index);
        }
        U &at(std::size_t index) noexcept {return data[index];}
    };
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

    // One operand type per journal. Construct only cells actually used.
    // Preparing storage precedes publication of a marker.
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
            page->operands = std::make_shared<Operands<U>>(size_);
        return static_cast<Operands<U> *>(page->operands.get())->prepare(sequence - page->first);
    }
    template<class U>
    U &producer_operand(std::uint64_t sequence) noexcept {
        assert(write_ && write_->operands && sequence >= write_->first && sequence - write_->first < size_);
        return static_cast<Operands<U> *>(write_->operands.get())->at(sequence - write_->first);
    }
    template<class U>
    U &consumer_operand(std::uint64_t sequence) noexcept {
        assert(read_ && read_->operands && sequence >= read_->first && sequence - read_->first < size_);
        return static_cast<Operands<U> *>(read_->operands.get())->at(sequence - read_->first);
    }
};

} // namespace ps2::renderer::queue
