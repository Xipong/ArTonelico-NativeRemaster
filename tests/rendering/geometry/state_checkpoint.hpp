#pragma once

#include "ps2/state.hpp"

namespace geometry_fixture {
// Use the same owner for both directions. The caller controls exactly what
// changes between serialization, a possible short read, and restoration.
class Checkpoint {
    using Transfer = void (*)(ps2::state::Stream &);
    Transfer transfer;
    ps2::state::Writer saved;
public:
    explicit Checkpoint(Transfer owner) : transfer(owner) { transfer(saved); }

    void restore() const {
        ps2::state::Reader input(saved.out.data(),saved.out.size());
        transfer(input);
        input.require_end();
    }

    bool rejects_truncation() const {
        if(saved.out.empty())throw std::logic_error("cannot truncate empty state");
        ps2::state::Reader input(saved.out.data(),saved.out.size()-1);
        try { transfer(input); }
        catch(const std::runtime_error &) { return true; }
        return false;
    }
};
}
