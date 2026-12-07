#include "at1_ordered_admission.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>

using ps2::at1::ordered_admission;

void require(bool ok) {
    if (!ok) throw std::runtime_error("ordered admission contract");
}

int main() {
    // Successful work returns move-only values in source order, independent
    // of completion order. Two leaves must be able to make progress together.
    std::promise<void> later;
    auto ready = later.get_future();
    std::array<std::atomic<unsigned>, 64> seen{};
    auto values = ordered_admission(seen.size(), 4, [&](std::size_t i) {
        ++seen[i];
        if (i == 0) require(ready.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        if (i == 1) later.set_value();
        return std::make_unique<std::size_t>(i);
    });
    require(values.size() == seen.size());
    for (std::size_t i = 0; i < seen.size(); ++i)
        require(*values[i] == i && seen[i].load() == 1);

    // A later ordinal fails first; the already dispatched earlier one still
    // owns the observable failure. Every started call has left before return.
    std::promise<void> later_failure;
    auto failure_ready = later_failure.get_future();
    std::atomic<unsigned> active{0};
    bool refused = false;
    try {
        (void)ordered_admission(32, 4, [&](std::size_t i) -> std::size_t {
            struct Guard {
                std::atomic<unsigned> &n;
                ~Guard() { --n; }
            } guard{active};
            ++active;
            if (i == 0) {
                require(failure_ready.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
                throw std::runtime_error("ordinal zero");
            }
            if (i == 1) {
                later_failure.set_value();
                throw std::runtime_error("ordinal one");
            }
            return i;
        });
    } catch (const std::runtime_error &error) {
        refused = true;
        require(std::string(error.what()) == "ordinal zero");
    }
    require(refused && active.load() == 0);
    require(ordered_admission(0, 8, [](std::size_t i) { return i; }).empty());
    require(ordered_admission(3, 1, [](std::size_t i) { return i; }) ==
            std::vector<std::size_t>{0, 1, 2});
}
