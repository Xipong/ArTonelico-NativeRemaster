#pragma once

#include "ps2/visual_order.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace ps2::at1_model_collection {

inline constexpr unsigned depth_count = 4096;
inline constexpr unsigned frame_bytes = 16;
inline constexpr unsigned model_stride = 608;

enum class DrawClass : unsigned {
    foreground, scene_ordered, scene_ordered_with_depth, depth, overlay, background
};
enum class CollectionPhase : unsigned { background, foreground, ordered };
enum class CameraFacing : unsigned { scene, translation, joint };

using BoundPoint = std::array<std::uint32_t,4>;
struct Bounds {
    BoundPoint lower{}, upper{}, center{};
    bool operator==(const Bounds &) const = default;

    BoundPoint corner(unsigned index) const {
        return {index&1 ? upper[0] : lower[0],index&2 ? upper[1] : lower[1],
            index&4 ? upper[2] : lower[2],index==7 ? upper[3] : lower[3]};
    }
};

using MaterialVector = std::array<std::uint32_t,4>;
using CameraMatrix = std::array<std::array<float,4>,4>;
struct ModelCamera {
    CameraMatrix combined{}, view{};
};

struct ModelAppearance {
    std::array<std::uint32_t,2> phase{}, rate{};
    MaterialVector tint{0x3f800000u,0x3f800000u,0x3f800000u,0x3f800000u};
    MaterialVector eye{}, clip{}, color{};
};

struct Model {
    unsigned address{};
    DrawClass type{};
    unsigned program{1};
    bool ready{}, enabled{}, visible{};
    std::uint32_t depth{};
    std::uint64_t lifetime{};
    Bounds bounds;
    unsigned common{};
    CameraFacing facing{};
    unsigned facing_joint{};
    ModelCamera camera;
    ModelAppearance appearance;
};

struct ModelRange {
    unsigned first{}, count{};

    bool valid() const {
        const auto start=ram_address::offset(first);
        return !count || (start<kRamSize && count<=(kRamSize-start)/model_stride);
    }

    unsigned address(unsigned ordinal) const {
        return first+model_stride*ordinal;
    }
};

class Registry {
    static CollectionPhase phase(DrawClass type) {
        if(type==DrawClass::background)return CollectionPhase::background;
        if(type==DrawClass::foreground)return CollectionPhase::foreground;
        return CollectionPhase::ordered;
    }

    std::map<unsigned,Model> models;
    std::map<unsigned,Model *> common_owners;
    std::uint64_t last_lifetime{};

    // The collection visits the same authored range in several phases.
    // Index just this range on demand. A callback can change the range,
    // reclassify a model or reuse its address before a pass resumes.
    ModelRange range{};
    std::vector<Model *> rows;
    std::array<std::vector<unsigned>,3> indices;
    void select(ModelRange requested) {
        requested.first=ram_address::offset(requested.first);
        if(requested.first==range.first && requested.count==range.count)return;
        range={};
        rows.assign(requested.count,nullptr);
        for(auto &list:indices)list.clear();
        const auto end=requested.address(requested.count);
        for(auto it=models.lower_bound(requested.first);it!=models.end() && it->first<end;++it) {
            const auto displacement=it->first-requested.first;
            if(displacement%model_stride)continue;
            const auto ordinal=displacement/model_stride;
            rows[ordinal]=&it->second;
            indices[unsigned(phase(it->second.type))].push_back(ordinal);
        }
        range=requested;
    }

public:
    Registry()=default;
    Registry(Registry &&)=default;
    Registry &operator=(Registry &&)=default;

    Model *find(unsigned address) {
        address=ram_address::offset(address);
        const auto offset=address-range.first;
        if(offset<range.count*model_stride && offset%model_stride==0)return rows[offset/model_stride];
        const auto it=models.find(address);
        return it==models.end() ? nullptr : &it->second;
    }

    void publish(unsigned address, DrawClass type, unsigned program, bool ready=true) {
        address=ram_address::offset(address);
        if(address<16 || (address&15) || !ModelRange{address,1}.valid())
            throw std::runtime_error("invalid native model identity");
        const auto [it,inserted]=models.try_emplace(address,Model{address,type,program,ready,ready,false,0,0,
            {},0,CameraFacing::scene,0,{},{}});
        auto &model=it->second;
        if(inserted || phase(model.type)!=phase(type))range={};
        if(inserted)model.lifetime=++last_lifetime;
        else {
            model.type=type;
            model.program=program;
            if(ready && !model.ready)model.enabled=true;
            model.ready=ready;
        }
    }

    bool retire(unsigned address) {
        const auto it=models.find(ram_address::offset(address));
        if(it==models.end())return false;
        const bool ready=it->second.ready;
        if(it->second.common)common_owners.erase(it->second.common);
        range={};
        models.erase(it);
        return ready;
    }

    Model &bind_common(unsigned address,unsigned common) {
        auto *model=find(address);
        common=ram_address::offset(common);
        if(!model || common<16 || (common&15) || common>kRamSize-832)
            throw std::runtime_error("invalid native model appearance binding");
        const auto [owner,inserted]=common_owners.try_emplace(common,model);
        if(!inserted && owner->second!=model)
            throw std::runtime_error("HiP Common has multiple model owners");
        if(model->common && model->common!=common)common_owners.erase(model->common);
        model->common=common;
        return *model;
    }

    Model *model_for_common(unsigned common) {
        const auto owner=common_owners.find(ram_address::offset(common));
        return owner==common_owners.end() ? nullptr : owner->second;
    }

    ModelAppearance *appearance_for(unsigned common) {
        if(auto *model=model_for_common(common))return &model->appearance;
        return nullptr;
    }

    unsigned next(ModelRange requested,unsigned ordinal,CollectionPhase phase,Model **selected=nullptr) {
        if(ordinal>=requested.count)return requested.count;
        select(requested);
        const auto &list=indices[unsigned(phase)];
        const auto at=std::lower_bound(list.begin(),list.end(),ordinal);
        if(at==list.end())return range.count;
        if(selected)*selected=rows[*at];
        return *at;
    }

    void state(state::Stream &s) {
        const auto record=[&](Model &model) {
            s.pod(model.address); s.pod(model.type); s.pod(model.program); s.pod(model.ready);
            s.pod(model.enabled); s.pod(model.visible); s.pod(model.depth);
            s.pod(model.lifetime);
            s.pod(model.bounds);
            s.pod(model.common);
            s.pod(model.facing);
            s.pod(model.facing_joint);
            s.pod(model.camera);
            s.pod(model.appearance);
        };
        if(s.saving()) {
            s.pod(last_lifetime);
            s.count(models.size());
            for(auto &[_,model]:models)record(model);
            return;
        }
        Registry restored;
        std::uint64_t lifetime{};
        s.pod(lifetime);
        const auto count=s.count(0);
        std::set<std::uint64_t> lifetimes;
        for(unsigned i=0;i<count;++i) {
            Model model;
            record(model);
            if(model.address!=ram_address::offset(model.address) || restored.find(model.address) ||
               !model.lifetime || model.lifetime>lifetime || !lifetimes.insert(model.lifetime).second ||
               model.facing>CameraFacing::joint)
                throw std::runtime_error("invalid native model identity");
            restored.publish(model.address,model.type,model.program,model.ready);
            *restored.find(model.address)=model;
            if(model.common)restored.bind_common(model.address,model.common);
        }
        restored.last_lifetime=lifetime;
        *this=std::move(restored);
    }

    bool known_lifetime(std::uint64_t value) const { return value && value<=last_lifetime; }
};

inline Registry registry;
inline void publish(unsigned address,unsigned type,unsigned program,bool ready=true) {
    registry.publish(address,static_cast<DrawClass>(type),program,ready);
}
inline bool retire(unsigned address) { return registry.retire(address); }
inline void prepare_bounds(unsigned address,const Bounds &bounds) {
    auto *model=registry.find(address);
    if(!model) {
        publish(address,unsigned(DrawClass::foreground),1,false);
        model=registry.find(address);
    }
    model->bounds=bounds;
}
inline const Bounds &bounds_at(unsigned address) {
    if(const auto *model=registry.find(address))return model->bounds;
    throw std::runtime_error("model bounds have no owner");
}
inline void face_camera(unsigned address,std::int32_t joint) {
    auto *model=registry.find(address);
    if(!model)throw std::runtime_error("HiP billboard has no model owner");
    model->facing=joint<0 ? CameraFacing::translation : CameraFacing::joint;
    model->facing_joint=joint<0 ? 0u : unsigned(joint);
}
inline void enable(unsigned address,bool enabled) {
    if(auto *model=registry.find(address))model->enabled=enabled;
}
inline unsigned program(unsigned address) {
    if(auto *model=registry.find(address))return model->program;
    throw std::runtime_error("model program has no owner");
}
inline unsigned micro_selection(unsigned selector) {
    // The Micro node's borrowed pointer identifies the model which supplied
    // the program. Other Micro nodes pass their own independent authored word.
    constexpr unsigned program_link=44;
    if(const auto *model=registry.find(selector-program_link))return model->program;
    return ld32(selector);
}

struct Entry {
    std::uint32_t ordinal;
    std::uint32_t depth;
    std::uint64_t lifetime;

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

    // The EE needs the exact callback order before it can run the three
    // passes. Only the resulting entries and cursor are checkpoint state.
    void order_for_callbacks() {
        // Small collections fit in 256 bytes and can be ordered in place.
        if(entries.size()<=16) {
            std::sort(entries.begin(),entries.end());
            return;
        }
        // Admission appends ascending source ordinals, including across EE
        // resumes. Prepending ties produces the same order as Entry::operator<.
        // Scratch is used only inside this synchronous operation, never by a
        // nested guest callback, a suspended collection, or its checkpoint.
        static thread_local std::vector<std::uint32_t> links;
        static thread_local std::vector<Entry> sorted;
        links.resize(entries.size());
        sorted.clear();
        sorted.reserve(entries.size());
        visual_state::prepend_order<4096>(links,[&](auto i){return entries[i].depth;},
            [&](auto i){sorted.push_back(entries[i]);});
        entries.swap(sorted);
    }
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
    auto entries=std::move(slot->entries);
    *slot={};
    slot->entries=std::move(entries);
    slot->thread=thread;
    slot->frame=frame;
    slot->return_pc=return_pc;
    slot->active=true;
    slot->models=models;
    slot->clock_remaining=clock_remaining;
    return *slot;
}

inline void discard_thread(int thread) {
    for(auto &pass:passes)
        if(pass.active && pass.thread==thread) pass.release();
}

inline void reset() {
    passes.clear();
    registry={};
}

inline void source_state(state::Stream &s) {
    s.tag("modelcol");
    const auto record=[&](Pass &pass) {
        s.fields(pass.thread,pass.frame,pass.return_pc);
        s.fields(pass.models.first,pass.models.count,pass.clock_remaining,pass.ordinal);
        s.fields(pass.material,pass.background_factor,pass.drew,pass.has_sorted);
        s.fields(pass.have_depth,pass.near_depth,pass.far_depth,pass.depth_scale);
        s.fields(pass.cursor,pass.next_depth);
        s.vec(pass.entries);
    };
    if(s.saving()) {
        registry.state(s);
        s.count(std::count_if(passes.begin(),passes.end(),[](const auto &pass){return pass.active;}));
        for(auto &pass:passes) if(pass.active) record(pass);
        return;
    }
    Registry restored_registry;
    restored_registry.state(s);
    const auto count=s.count(0);
    std::deque<Pass> restored;
    std::set<std::pair<int,std::uint32_t>> owners;
    for(std::uint32_t i=0;i<count;++i) {
        auto &pass=restored.emplace_back();
        record(pass);
        if(pass.thread<0 || !owners.emplace(pass.thread,pass.frame).second ||
           !pass.models.valid() || pass.clock_remaining>kRamSize/model_stride ||
           pass.ordinal>pass.models.count || pass.entries.size()>pass.models.count ||
           pass.cursor>pass.entries.size() || pass.next_depth>depth_count ||
           std::any_of(pass.entries.begin(),pass.entries.end(),[&](const auto &entry) {
               return entry.depth>=depth_count || entry.ordinal>=pass.models.count ||
                   !restored_registry.known_lifetime(entry.lifetime);
           }))
            throw std::runtime_error("invalid native model collection continuation");
        pass.active=true;
    }
    registry=std::move(restored_registry);
    passes.swap(restored);
}

} // namespace ps2::at1_model_collection
