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
    // Each marker carries a stable, type-erased cell. Pools are selected
    // by the producer; the consumer never reads the pool registry or cursor.
    template<class U> inline static constexpr char type_key=0;
    struct Storage;
    struct CellBase { Storage *owner{}; };
    template<class U> struct Cell : CellBase { std::optional<U> item; };
    struct Storage {
        const void *const type;
        explicit Storage(const void *key):type(key) {}
        virtual ~Storage()=default;
        virtual void retire(CellBase *) noexcept=0;
        virtual void cancel(CellBase *) noexcept=0;
        virtual bool rewind() noexcept=0;
    };
    template<class U> struct Operands final : Storage {
        explicit Operands(std::size_t size):Storage(&type_key<U>),remaining(size) {}
        struct Block {
            std::unique_ptr<Cell<U>[]> cells;
            std::size_t count;
        };
        std::vector<Block> blocks;
        std::size_t remaining,block{},used{};
        CellBase *append() {
            if(blocks.empty() || used==blocks[block].count) {
                if(!blocks.empty() && block+1<blocks.size()) {
                    // A canceled reservation may have crossed a typed block
                    // boundary. Keep that empty block available for reuse.
                    ++block;
                } else {
                    const auto first=std::max(std::size_t{1},std::size_t{512}/sizeof(Cell<U>));
                    const auto count=std::min(remaining,blocks.empty() ? first : 2*blocks.back().count);
                    assert(count);
                    blocks.push_back({std::make_unique<Cell<U>[]>(count),count});
                    remaining-=count;
                    block=blocks.size()-1;
                }
                used=0;
            }
            auto *cell=&blocks[block].cells[used];
            cell->owner=this;
            cell->item.emplace();
            ++used;
            return cell;
        }
        void retire(CellBase *cell) noexcept override {static_cast<Cell<U> *>(cell)->item.reset();}
        bool rewind() noexcept override {
            // pop() retired the typed objects individually. Keep the blocks
            // and their unallocated capacity, never an old operand cursor.
            if(!block && !used)return false;
            block=used=0;
            return true;
        }
        void cancel(CellBase *cell) noexcept override {
            // The producer may cancel both its following prepared value and
            // the newest unpublished marker, across a typed block boundary.
            // Neither cell has been visible to the consumer.
            while(!used && block) {
                --block;
                used=blocks[block].count;
            }
            assert(used && cell==&blocks[block].cells[used-1]);
            retire(cell);
            --used;
        }
    };
public:
    class Operand {
        friend class OrderedPages;
        CellBase *cell_{};
        explicit Operand(CellBase *cell):cell_(cell) {}
    public:
        Operand()=default;
        explicit operator bool() const noexcept {return cell_!=nullptr;}
        template<class U> U *get() noexcept {
            if(!cell_ || cell_->owner->type!=&type_key<U>)return nullptr;
            auto &item=static_cast<Cell<U> *>(cell_)->item;
            return item ? std::addressof(*item) : nullptr;
        }
        template<class U> const U *get() const noexcept {
            if(!cell_ || cell_->owner->type!=&type_key<U>)return nullptr;
            const auto &item=static_cast<const Cell<U> *>(cell_)->item;
            return item ? std::addressof(*item) : nullptr;
        }
        void retire() noexcept {
            if(cell_)cell_->owner->retire(cell_);
            cell_=nullptr;
        }
        void cancel() noexcept {
            if(cell_)cell_->owner->cancel(cell_);
            cell_=nullptr;
        }
    };
    static_assert(sizeof(Operand)==sizeof(void *));
private:
    struct Page {
        explicit Page(std::uint64_t first, std::size_t count)
            : first(first), items(std::make_unique_for_overwrite<T[]>(count)) {}
        std::uint64_t first;
        std::unique_ptr<T[]> items;
        std::vector<std::unique_ptr<Storage>> operands;
        std::unique_ptr<Storage> extended_payloads;
        std::atomic<Page *> next{nullptr};
    };
    std::size_t size_{};
    alignas(64) Page *write_{};
    // A prepared operand is not a command. Keep its page private until put()
    // acquires the next slot, so a failed/refused put cannot orphan the
    // preceding still-extensible marker.
    std::unique_ptr<Page> reserved_;
    // A single fully drained page can return to the producer. Keep the
    // spare independent of the unread suffix, even during long backlogs.
    std::atomic<Page *> spare_{nullptr};
    alignas(64) Page *read_{};

    std::unique_ptr<Page> acquire_page(std::uint64_t first) {
        std::unique_ptr<Page> page(spare_.exchange(nullptr,std::memory_order_acquire));
        if(!page)return std::make_unique<Page>(first,size_);
        page->first=first;
        page->next.store(nullptr,std::memory_order_relaxed);
        // Discard pools absent from the last use of this page. A temporary
        // change to the command mix must not pin all historic types.
        std::erase_if(page->operands,[](auto &pool){return !pool->rewind();});
        if(page->extended_payloads && !page->extended_payloads->rewind())
            page->extended_payloads.reset();
        return page;
    }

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
        delete spare_.load(std::memory_order_relaxed);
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
            auto page = reserved_ ? std::move(reserved_) : acquire_page(sequence);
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
            // Only this consumer installs a spare. The producer may remove
            // one concurrently, but cannot fill a slot we saw empty.
            if(spare_.load(std::memory_order_relaxed))delete previous;
            else spare_.store(previous,std::memory_order_release);
        }
        return read_->items[sequence - read_->first];
    }

    // Preparing across a boundary can fail or precede a refused post; it
    // does not transfer the producer's current page or publish the marker.
    template<class U,bool ExtendedPayload=false>
    Operand append_operand(std::uint64_t sequence) {
        assert(write_ && sequence >= write_->first);
        auto *page = write_;
        if (sequence - write_->first >= size_) {
            assert(sequence - write_->first == size_);
            if (!reserved_) reserved_ = acquire_page(sequence);
            page = reserved_.get();
        }
        if constexpr(ExtendedPayload) {
            auto &pool=page->extended_payloads;
            if(!pool)pool=std::make_unique<Operands<U>>(size_);
            assert(pool->type==&type_key<U>);
            return Operand(static_cast<Operands<U> *>(pool.get())->append());
        } else {
            for(const auto &pool:page->operands)
                if(pool->type==&type_key<U>)return Operand(static_cast<Operands<U> *>(pool.get())->append());
            auto pool=std::make_unique<Operands<U>>(size_);
            auto *typed=pool.get();
            page->operands.push_back(std::move(pool));
            return Operand(typed->append());
        }
    }
};

} // namespace ps2::renderer::queue
