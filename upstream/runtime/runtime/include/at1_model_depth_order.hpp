#pragma once

#include "ps2/state.hpp"
#include <algorithm>
#include <cstdint>
#include <deque>
#include <set>
#include <utility>
#include <vector>

namespace ps2::at1_model_depth_order {

inline constexpr unsigned depth_count = 4096;

struct Entry {
    std::uint32_t ordinal;
    std::uint32_t depth;

    // The source walks ascending keys and inserts each ordinal at
    // the front of its bucket.
    bool operator<(const Entry &other) const {
        return depth == other.depth ? ordinal > other.ordinal : depth < other.depth;
    }
};

struct Pass {
    int thread{};
    std::uint32_t frame{};
    bool active{};
    std::uint32_t cursor{}, next_depth{};
    std::vector<Entry> entries;

    void rewind() { cursor=next_depth=0; }
    void release() {
        active=false;
        entries.clear();
    }
    bool more() const { return cursor<entries.size() || next_depth<depth_count; }
};

// A callback can start a nested collection, and the EE scheduler can switch
// threads before its parent returns. Deque slots keep the active owner's
// address stable and retain vector capacity for the next collection.
inline std::deque<Pass> passes;

inline Pass *find(int thread,std::uint32_t frame) {
    for(auto &pass:passes)
        if(pass.active && pass.thread==thread && pass.frame==frame) return &pass;
    return nullptr;
}

inline Pass &begin(int thread,std::uint32_t frame) {
    auto *slot=find(thread,frame);
    if(!slot) {
        const auto free=std::find_if(passes.begin(),passes.end(),[](const auto &pass){return !pass.active;});
        if(free==passes.end()) slot=&passes.emplace_back();
        else slot=&*free;
    }
    slot->thread=thread;
    slot->frame=frame;
    slot->active=true;
    slot->entries.clear();
    slot->rewind();
    return *slot;
}

inline void discard_thread(int thread) {
    for(auto &pass:passes)
        if(pass.active && pass.thread==thread) pass.release();
}

inline void reset() { passes.clear(); }

inline void source_state(state::Stream &s) {
    s.tag("modeldep");
    const auto record=[&](Pass &pass) {
        s.pod(pass.thread);
        s.pod(pass.frame);
        s.pod(pass.cursor);
        s.pod(pass.next_depth);
        s.vec(pass.entries);
    };
    if(s.saving()) {
        s.count(std::count_if(passes.begin(),passes.end(),[](const auto &pass){return pass.active;}));
        for(auto &pass:passes) if(pass.active) record(pass);
        return;
    }
    const auto count=s.count(0);
    std::deque<Pass> restored;
    std::set<std::pair<int,std::uint32_t>> owners;
    for(std::uint32_t i=0;i<count;++i) {
        auto &pass=restored.emplace_back();
        record(pass);
        if(pass.thread<0 || !owners.emplace(pass.thread,pass.frame).second ||
           pass.cursor>pass.entries.size() || pass.next_depth>depth_count ||
           std::any_of(pass.entries.begin(),pass.entries.end(),[](const auto &entry){return entry.depth>=depth_count;}))
            throw std::runtime_error("invalid native model depth continuation");
        pass.active=true;
    }
    passes.swap(restored);
}

} // namespace ps2::at1_model_depth_order
