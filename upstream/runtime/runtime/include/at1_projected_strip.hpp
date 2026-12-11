#pragma once

#include "at1_screen_source.hpp"
#include "at1_effect_math.hpp"
#include "ps2/state.hpp"
#include "ps2/memory.hpp"
#include <map>
#include <stdexcept>

namespace ps2::kernel { int current_thread(); bool in_handler(); }

namespace ps2::projected_strip {
// Only a genuine scheduler unwind needs durable storage. A guest callback
// runs synchronously to return on the kernel stack and resumes its own
// unwind before the dispatcher can switch ordinary EE threads.
constexpr unsigned handler_context=256;
inline unsigned context() {
    if(kernel::in_handler())return handler_context;
    const auto id=kernel::current_thread();
    if(id<0 || unsigned(id)>=handler_context)throw std::logic_error("Invalid projected strip thread");
    return unsigned(id);
}
struct Progress {
    unsigned stack{},record{},count{};
    ::at1::hud_source::TextureSource texture;
    std::shared_ptr<const void> lease;
    std::array<screen_source::Vertex,4> vertices;
};
inline std::map<unsigned,Progress> parked;
// The source projection survives resource callbacks and per-vertex scheduler
// yields. Its immutable inputs are independent of later edits to the records.
struct Projection {
    unsigned stack{},record{},author{},count{},mask{};
    effect_math::Mat matrix{};
    std::array<effect_math::Vec,4> positions{},integer{},texture{};
    scene_source::VisualTime time{};
    scene_source::Camera source_camera{};
    scene_source::Matrix model{};
    std::shared_ptr<const scene_source::VisualWorldState> camera;
    bool coherent=true;
};
using ProjectionKey=std::pair<unsigned,unsigned>; // thread / source stack
inline std::map<ProjectionKey,Projection> projections;
inline void discard_thread(int id) {
    parked.erase(unsigned(id));
    std::erase_if(projections,[&](const auto &entry){return entry.first.first==unsigned(id);});
}

inline void save(unsigned id,Progress progress) {
    if(!parked.emplace(id,std::move(progress)).second)
        throw std::logic_error("Projected strip overwrote a suspended invocation");
}
inline Progress take(unsigned id,unsigned sp,unsigned record,unsigned count) {
    auto node=parked.extract(id);
    if(!node || node.mapped().stack!=sp || node.mapped().record!=record || node.mapped().count!=count)
        throw std::runtime_error("Invalid projected strip continuation");
    return std::move(node.mapped());
}

// Called inside the synchronous render checkpoint. An allocated GPU bank
// can still belong to a parked strip after its guest registration retired.
// All users of one restored bank share its actual lifetime.
inline std::shared_ptr<const void> restore_surface(std::uint64_t color,std::shared_ptr<const void> owner) {
    for(auto &[id,progress]:parked)if(progress.texture.surface==color) {
        if(!owner)owner=std::make_shared<const std::uint64_t>(color);
        progress.lease=owner;
    }
    return owner;
}
inline void state(ps2::state::Stream &s) {
    if(s.loading()){parked.clear();projections.clear();}
    s.tag("stq-loop");
    auto encode=[&](unsigned &id,Progress &p) {
        s.pod(id);s.pod(p.stack);s.pod(p.record);s.pod(p.count);s.pod(p.texture);
        if(id>=handler_context || !p.stack || p.stack>kRamSize-112 || (p.stack&15) ||
           !p.record || p.record>kRamSize-152 || (p.record&15) || !p.count || p.count>3 ||
           !::at1::hud_source::valid(p.texture))throw std::runtime_error("Invalid saved projected strip");
        for(unsigned i=0;i<p.count;++i)s.pod(p.vertices[i]);
    };
    const auto n=s.count(parked.size(),handler_context);
    if(s.saving()) {
        for(auto &[key,p]:parked){unsigned id=key;encode(id,p);}
    } else for(unsigned i=0;i<n;++i) {
        unsigned id{};Progress p{};
        encode(id,p);
        save(id,std::move(p));
    }
    s.tag("effect-projection");
    auto projection=[&](ProjectionKey &key,Projection &p) {
        s.pod(key.first);s.pod(key.second);s.pod(p.stack);s.pod(p.record);
        s.pod(p.author);s.pod(p.count);s.pod(p.mask);s.pod(p.matrix);
        s.pod(p.positions);s.pod(p.integer);s.pod(p.texture);s.pod(p.coherent);
        s.pod(p.time);s.pod(p.source_camera);s.pod(p.model);
        if(key.first>handler_context || key.second!=p.stack || !p.stack ||
           p.stack>kRamSize-160 || (p.stack&15) || !p.record ||
           p.record>kRamSize-152 || (p.record&15) || !p.count || p.count>4 ||
           p.mask>=(1u<<p.count))throw std::runtime_error("Invalid saved effect projection");
    };
    const auto pending=s.count(projections.size(),handler_context*32);
    if(s.saving())for(auto &[key,value]:projections){auto k=key;projection(k,value);}
    else for(unsigned i=0;i<pending;++i) {
        ProjectionKey key{};Projection p{};projection(key,p);
        if(!projections.emplace(key,std::move(p)).second)throw std::runtime_error("Duplicate saved effect projection");
    }
}
}
