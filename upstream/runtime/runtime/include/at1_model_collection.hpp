#pragma once

#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include <algorithm>
#include <cstdint>
#include <deque>
#include <set>
#include <utility>
#include <vector>

namespace ps2::at1_model_collection {

inline constexpr unsigned depth_count = 4096;
inline constexpr unsigned frame_bytes = 16;

struct ModelRecord {
    static constexpr unsigned bytes = 608;
    unsigned address;

    unsigned type() const { return ld32(address+88); }
    bool visible() const { return !ld32(address+108); }
    bool enabled() const { return ld32(address+512)!=0; }
    bool loaded() const { return ld32(address+596)!=0; }
    bool order_triangles() const { return ld32(address+96)!=0; }
    unsigned material() const { return ld32(address+308); }
    std::uint32_t projected_depth() const { return ld32(address+124); }
    void set_visible(bool visible) const { st32(address+108,unsigned(!visible)); }
    void set_projected_depth(std::uint32_t depth) const { st32(address+124,depth); }
    void select_material(unsigned value) const { st32(address+44,value); }
};

struct ModelRange {
    unsigned first{}, count{};

    bool valid() const {
        const auto start=ram_address::offset(first);
        return !count || (start<kRamSize && count<=(kRamSize-start)/ModelRecord::bytes);
    }

    ModelRecord at(unsigned ordinal) const {
        return {first+ModelRecord::bytes*ordinal};
    }
};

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
    std::uint32_t frame{}, return_pc{};
    bool active{};
    ModelRange models{};
    unsigned clock_remaining{}, ordinal{};
    unsigned material{~0u};
    std::uint32_t background_factor{};
    bool drew{}, has_sorted{}, have_depth{};
    std::uint32_t near_depth{}, far_depth{}, depth_scale{};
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

inline Pass &begin(int thread,std::uint32_t frame,std::uint32_t return_pc,ModelRange models,
                  unsigned clock_remaining) {
    if(find(thread,frame))throw std::runtime_error("native model collection already active");
    const auto free=std::find_if(passes.begin(),passes.end(),[](const auto &pass){return !pass.active;});
    auto *slot=free==passes.end() ? &passes.emplace_back() : &*free;
    slot->thread=thread;
    slot->frame=frame;
    slot->return_pc=return_pc;
    slot->active=true;
    slot->models=models;
    slot->clock_remaining=clock_remaining;
    slot->ordinal=0;
    slot->material=~0u;
    slot->background_factor=0;
    slot->drew=slot->has_sorted=slot->have_depth=false;
    slot->near_depth=slot->far_depth=slot->depth_scale=0;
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
    s.tag("modelcol");
    const auto record=[&](Pass &pass) {
        s.pod(pass.thread);
        s.pod(pass.frame);
        s.pod(pass.return_pc);
        s.pod(pass.models.first);
        s.pod(pass.models.count);
        s.pod(pass.clock_remaining);
        s.pod(pass.ordinal);
        s.pod(pass.material);
        s.pod(pass.background_factor);
        s.pod(pass.drew);
        s.pod(pass.has_sorted);
        s.pod(pass.have_depth);
        s.pod(pass.near_depth);
        s.pod(pass.far_depth);
        s.pod(pass.depth_scale);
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
           !pass.models.valid() || pass.clock_remaining>kRamSize/ModelRecord::bytes ||
           pass.ordinal>pass.models.count || pass.entries.size()>pass.models.count ||
           pass.cursor>pass.entries.size() || pass.next_depth>depth_count ||
           std::any_of(pass.entries.begin(),pass.entries.end(),[&](const auto &entry) {
               return entry.depth>=depth_count || entry.ordinal>=pass.models.count;
           }))
            throw std::runtime_error("invalid native model collection continuation");
        pass.active=true;
    }
    passes.swap(restored);
}

} // namespace ps2::at1_model_collection
