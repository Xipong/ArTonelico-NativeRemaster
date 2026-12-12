#pragma once

#include "at1_screen_source.hpp"
#include "at1_effect_math.hpp"
#include "at1_effect_camera.hpp"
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
constexpr unsigned record_bytes(unsigned author) {
    switch(author) {
    case 0x155634:return 68;case 0x155b64:return 52;case 0x155c58:return 80;
    case 0x156b64:return 152;case 0x1571b4:return 83;case 0x157fc8:return 80;case 0x15811c:return 144;
    default:return 0;
    }
}
constexpr unsigned stack_bytes(unsigned author) {
    return author==0x15811c?160:author==0x155c58?128:
        (author==0x156b64 || author==0x157fc8?112:96);
}
constexpr unsigned vertex_count(unsigned author) {
    return author==0x155c58 || author==0x156b64 || author==0x15811c?4:2;
}
constexpr unsigned return_offset(unsigned author) {
    return stack_bytes(author)-(author==0x157fc8?8:16);
}
constexpr unsigned projector_author(unsigned return_pc) {
    switch(return_pc) {
    case 0x155684:return 0x155634;case 0x155bb4:return 0x155b64;case 0x155ca8:return 0x155c58;
    case 0x156ba4:return 0x156b64;case 0x157204:return 0x1571b4;case 0x158038:return 0x157fc8;
    case 0x158198:return 0x15811c;default:return 0;
    }
}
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
    std::uint64_t return_address{};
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
inline void reset() {parked.clear();projections.clear();effect_camera::reset();}
inline void discard_thread(int id) {
    parked.erase(unsigned(id));
    std::erase_if(projections,[&](const auto &entry){return entry.first.first==unsigned(id);});
    effect_camera::discard_thread(id);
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

inline bool valid_continuation(const Projection &p,unsigned pc,const Reg128 *regs) {
    pc&=~kUnwind;
    const auto sp=ram_address::offset(regs[29].w[0]);
    if(!sp || sp>p.stack || ld64(p.stack+return_offset(p.author))!=p.return_address)return false;
    const auto record_register=p.author==0x15811c?19:17;
    const bool direct=sp==p.stack && ram_address::offset(regs[record_register].w[0])==p.record;
    if(pc==0x15873c || pc==0x158758) {
        const auto base=p.author==0x15811c?regs[16].w[0]:0;
        const auto done=pc==0x158758?regs[12].w[0]:0;
        return direct && projector_author(regs[31].w[0])==p.author && base<p.count &&
            regs[6].w[0]==(p.author==0x15811c?1:p.count) &&
            done<regs[6].w[0] && (pc!=0x158758 || done) && p.mask==(1u<<(base+done))-1;
    }
    if(projector_author(pc)==p.author) {
        const auto base=p.author==0x15811c?regs[16].w[0]:0;
        const auto done=p.author==0x15811c?1:p.count;
        return direct && regs[31].w[0]==pc && regs[2].d[0]==0 && base<p.count &&
            regs[12].w[0]==done && p.mask==(1u<<(base+done))-1;
    }
    if(pc==0x158000)return direct && p.author==0x157fc8 && !p.mask;
    if(pc==0x158170) {
        const auto done=regs[16].w[0];
        return direct && p.author==0x15811c && done && done<4 && p.mask==(1u<<done)-1;
    }
    if(pc==0x156cec)
        return direct && p.author==0x156b64 && p.mask==15 && regs[12].w[0] && regs[12].w[0]<4;
    if(p.mask!=(1u<<p.count)-1 || (p.author!=0x156b64 && p.author!=0x1571b4))return false;
    const auto image=p.author==0x156b64?0x156c1cu:0x157248u;
    const auto palette=p.author==0x156b64?0x156c68u:0x157294u;
    if(direct) {
        if(pc==0x10cbd4)return regs[31].w[0]==image;
        if(pc==0x10cd80)return regs[31].w[0]==palette;
        return pc==image || pc==palette || pc==(p.author==0x156b64?0x156c6cu:0x157298u);
    }
    // Both texture callbacks preserve the source record in s1 and put their
    // return link at a fixed offset immediately below this source frame.
    // Descendant calls may have moved SP further down that same live stack.
    return (p.stack>=48 && sp<=p.stack-48 && ld32(p.stack-16)==image && ram_address::offset(ld32(p.stack-40))==p.record) ||
           (p.stack>=32 && sp<=p.stack-32 && ld32(p.stack-8)==palette && ram_address::offset(ld32(p.stack-24))==p.record);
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
    if(s.loading())reset();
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
        s.pod(p.author);s.pod(p.count);s.pod(p.mask);s.pod(p.return_address);s.pod(p.matrix);
        s.pod(p.positions);s.pod(p.integer);s.pod(p.texture);s.pod(p.coherent);
        s.pod(p.time);s.pod(p.source_camera);s.pod(p.model);
        if(key.first>=handler_context || key.second!=p.stack || !p.stack || !record_bytes(p.author) ||
           p.stack>kRamSize-stack_bytes(p.author) || (p.stack&15) || !p.record ||
           p.record>kRamSize-record_bytes(p.author) || (p.record&15) || p.count!=vertex_count(p.author) ||
           p.mask>=(1u<<p.count) || !p.return_address || (p.return_address&3) ||
           (p.source_camera.identity && (!scene_source::valid(p.source_camera) || !scene_source::finite(p.model))))
            throw std::runtime_error("Invalid saved effect projection");
    };
    const auto pending=s.count(projections.size(),handler_context*32);
    if(s.saving())for(auto &[key,value]:projections){auto k=key;projection(k,value);}
    else for(unsigned i=0;i<pending;++i) {
        ProjectionKey key{};Projection p{};projection(key,p);
        if(!projections.emplace(key,std::move(p)).second)throw std::runtime_error("Duplicate saved effect projection");
    }
}
}
