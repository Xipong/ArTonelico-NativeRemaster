#pragma once
#include <array>
#include <cstddef>

namespace at1::input {
// Main-thread-owned bounded value history, separate from the render-thread ACK exchange.
// It does not infer frame freshness, source lifetime, geometry or input ownership.
// Callers supply the original exact lookup predicate and validate the result.
template<class Record,std::size_t Capacity>
class PresentedHistory {
    static_assert(Capacity>0);
public:
    void remember(const Record &record) {
        records_[next_]=record;
        next_=(next_+1)%Capacity;
    }
    void clear() { records_={};next_=0; }
    // Physical slot order is intentional: match the old std::find_if contract,
    // not newest-first and not a latest-image fallback.
    template<class Predicate>
    const Record *find(Predicate predicate) const {
        for(const auto &record:records_)if(predicate(record))return &record;
        return nullptr;
    }
private:
    std::array<Record,Capacity> records_{};
    std::size_t next_{};
};
} // namespace at1::input
