#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <exception>
#include <future>
#include <optional>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace ps2::at1 {

// All leaves are independent and the caller owns the source until return.
// Complete admission before publishing the ordered roster. A later failure
// stops further dispatch but never supersedes an earlier ordinal's failure.
template<class Load>
auto ordered_admission(std::size_t count, std::size_t lanes, Load &&load) {
    using Value = std::invoke_result_t<Load &, std::size_t>;
    std::vector<Value> values;
    values.reserve(count);
    lanes = std::min({count, lanes, std::size_t{8}});
    if (lanes < 2) {
        for (std::size_t i = 0; i < count; ++i) values.push_back(load(i));
        return values;
    }

    struct Slot {
        std::optional<Value> value;
        std::exception_ptr failure;
    };
    std::vector<Slot> slots(count);
    std::atomic<std::size_t> next{0};
    const auto drain = [&] {
        for (;;) {
            const auto i = next.fetch_add(1, std::memory_order_relaxed);
            if (i >= count) return;
            try {
                slots[i].value.emplace(load(i));
            } catch (...) {
                slots[i].failure = std::current_exception();
                // Every earlier ordinal has already been dispatched.
                next.store(count, std::memory_order_relaxed);
                return;
            }
        }
    };
    std::vector<std::future<void>> workers;
    workers.reserve(lanes - 1);
    for (std::size_t i = 1; i < lanes; ++i) {
        try {
            workers.emplace_back(std::async(std::launch::async, drain));
        } catch (const std::system_error &) {
            break; // caller and started workers drain all remaining leaves
        }
    }
    drain();
    for (auto &worker : workers) worker.get();
    for (auto &slot : slots) {
        if (slot.failure) std::rethrow_exception(slot.failure);
        values.push_back(std::move(slot.value.value()));
    }
    return values;
}

} // namespace ps2::at1
