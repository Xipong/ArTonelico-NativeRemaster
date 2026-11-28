#ifndef PS2_AT1_GEOMETRY_HPP
#define PS2_AT1_GEOMETRY_HPP
// Ordered native geometry command. This is a new wire ABI, reconstructed from
// the recovered producer tests; it is not an alias for the GS vertex format.
#include <array>
#include <algorithm>
#include <atomic>
#include "at1_scene_source.hpp"
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>
#include <vector>

namespace ps2::gs { struct State; }
namespace ps2 { struct Cpu; }
namespace ps2::at1_geometry {
enum class Family : unsigned { floor, decor, backdrop, qmap, hip, actor, vfx, hud, offscreen };
inline constexpr unsigned world=1u, texture_write=2u, source_plane=4u, atlas_cell=8u;
inline constexpr unsigned max_vertices=64, header_words=12, vertex_words=8;
struct Cell { std::int32_t left{},top{},right{},bottom{}; };
struct Header {
    unsigned prim{};
    std::uint64_t tex0{};
    float x_scale=1;
    unsigned flags{},count{},family{};
    Cell cell{};
};
struct Vertex {
    float x{},y{};
    std::uint32_t z{},rgba{};
    float u{},v{},q=1;
    unsigned fog=255;
};
struct Draw {
    Header header{};
    std::array<Vertex,max_vertices> vertices{};
};
// Bound only by the native render owner during initialization. No source
// author may publish commands without a consumer that understands this ABI.
using Consumer=bool (*)(const gs::State &,const Draw &);
inline Consumer consumer=nullptr;
// Source-owned world resources use the same ordered renderer owner without
// producing a GIF envelope. The producer completes pending material writes
// before calling this boundary. The callee must retain an owned copy before
// returning; immutable geometry remains shared across source frames.
using WorldSubmit=bool (*)(Cpu &,unsigned,const scene_source::WorldDraw &);
inline std::atomic<WorldSubmit> world_submit{};
using WorldMaterial=bool (*)(Cpu &,unsigned,const scene_source::MaterialTail &);
inline std::atomic<WorldMaterial> world_material{};
using WorldRetire=void (*)(std::uint32_t,unsigned);
inline std::atomic<WorldRetire> world_retire{};
using WorldUvPrepare=bool (*)(Cpu &,unsigned,const std::shared_ptr<scene_source::WorldUvValue> &);
using WorldUvResolve=bool (*)(std::span<const std::shared_ptr<scene_source::WorldUvValue>>,
                             std::span<std::array<std::uint32_t,2>>);
inline std::atomic<WorldUvPrepare> world_uv_prepare{};
inline std::atomic<WorldUvResolve> world_uv_resolve{};
using WorldMeshPrepare=bool (*)(const scene_source::WorldMeshResource &);
inline std::atomic<WorldMeshPrepare> world_mesh_prepare{};
inline auto &world_epoch=scene_source::world_epoch;

// CPU ownership of immutable authored meshes. Revisions follow writes to the
// actual source resource, independently of camera, packet, and render frames.
// Ordinary lookups do not read or copy the vertex bytes again.
class WorldResources {
    struct Entry {
        unsigned bytes{};
        std::uint64_t lifetime{};
        bool dirty{true};
        std::vector<std::uint8_t> source;
        std::shared_ptr<const scene_source::WorldGeometry> geometry;
        std::shared_ptr<const scene_source::WorldMaterial> material;
        std::shared_ptr<const void> object;
        std::vector<std::pair<std::uint32_t,unsigned>> geometry_ranges;
        using MaterialParent=std::weak_ptr<const scene_source::WorldMaterial>;
        std::map<MaterialParent,std::shared_ptr<const scene_source::WorldMaterial>,
                 std::owner_less<MaterialParent>> material_variants;
    };
    std::map<std::uint32_t,Entry> entries_;
    // Page-local addresses index the same leases, including a prepared model
    // part that encloses its individual mesh/material resources.
    std::array<std::vector<std::uint32_t>,scene_source::world_page_count> pages_;
    std::uint64_t epoch_{}, revision_{}, lifetime_{};
    std::uint32_t first_{UINT32_MAX};
    std::uint64_t last_{};
public:
    std::uint64_t lifetime(std::uint32_t address) const noexcept {
        const auto it=entries_.find(address);
        return it==entries_.end() ? 0 : it->second.lifetime;
    }
    void clear() noexcept {
        entries_.clear();first_=UINT32_MAX;last_=0;
        for(auto &page:pages_)page.clear();
        scene_source::world_source_pages.fill(false);
        epoch_=world_epoch.load(std::memory_order_acquire);
    }
    void written(std::uint32_t address,unsigned bytes) noexcept {
        const auto begin=address&0x1fffffffu;
        const std::uint64_t end=std::uint64_t(begin)+bytes;
        if(!bytes || begin>=last_ || end<=first_)return;
        const auto first=begin>>scene_source::world_page_shift;
        const auto last=(end-1)>>scene_source::world_page_shift;
        for(auto page=first;page<=last && page<pages_.size();++page)
            for(const auto source:pages_[page]) {
                const auto it=entries_.find(source);
                if(it==entries_.end() || source>=end ||
                   std::uint64_t(source)+it->second.bytes<=begin)continue;
                auto &entry=it->second;
                if(entry.geometry_ranges.empty())entry.dirty=true;
                else for(const auto &[at,size]:entry.geometry_ranges)
                    if(at<end && std::uint64_t(at)+size>begin){entry.dirty=true;break;}
            }
    }
    void geometry_ranges(std::uint32_t address,
            std::vector<std::pair<std::uint32_t,unsigned>> ranges) {
        const auto it=entries_.find(address);
        if(it!=entries_.end())it->second.geometry_ranges=std::move(ranges);
    }
    void release(std::uint32_t address,unsigned bytes) noexcept {
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        const auto begin=address&0x1fffffffu;
        const std::uint64_t end=std::uint64_t(begin)+bytes;
        if(!bytes)return;
        if(const auto retire=world_retire.load(std::memory_order_acquire))retire(begin,bytes);
        if(begin>=last_ || end<=first_)return;
        bool retired=false;
        // Free is cold. Include enclosing source-part leases, whose start
        // precedes the released individual geometry/material allocation.
        auto it=entries_.begin();
        while(it!=entries_.end() && it->first<end) {
            if(std::uint64_t(it->first)+it->second.bytes>begin) {
                it=entries_.erase(it);retired=true;
            } else ++it;
        }
        if(!retired)return;
        first_=UINT32_MAX;last_=0;
        for(auto &page:pages_)page.clear();
        scene_source::world_source_pages.fill(false);
        for(const auto &[source,entry]:entries_) {
            first_=std::min(first_,source);
            last_=std::max(last_,std::uint64_t(source)+entry.bytes);
            const auto last=(std::uint64_t(source)+entry.bytes-1)>>scene_source::world_page_shift;
            for(auto page=source>>scene_source::world_page_shift;
                page<=last && page<scene_source::world_page_count;++page)
                {scene_source::world_source_pages[page]=true;pages_[page].push_back(source);}
        }
    }
    std::uint64_t next_revision() noexcept {return ++revision_;}
    template<class T> std::shared_ptr<const T> find_object(std::uint32_t address) {
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        const auto it=entries_.find(address);
        return it!=entries_.end() && !it->second.dirty ?
            std::static_pointer_cast<const T>(it->second.object) : std::shared_ptr<const T>{};
    }
    template<class T,class Read,class Decode>
    std::shared_ptr<const T> get_object(std::uint32_t address,unsigned bytes,Read &&read,Decode &&decode) {
        auto &entry=source_entry(address,bytes);
        if(!entry.dirty && entry.object)return std::static_pointer_cast<const T>(entry.object);
        const std::span<const std::uint8_t> input=read();
        if(input.size()!=bytes)return {};
        if(entry.object && std::equal(input.begin(),input.end(),entry.source.begin(),entry.source.end())) {
            entry.dirty=false;return std::static_pointer_cast<const T>(entry.object);
        }
        auto value=std::make_shared<T>();
        const auto previous=std::static_pointer_cast<const T>(entry.object);
        if constexpr(requires {decode(*value,input,previous);}) {
            if(!decode(*value,input,previous))return {};
        } else if(!decode(*value,input))return {};
        entry.source.assign(input.begin(),input.end());entry.object=value;entry.dirty=false;
        return value;
    }
    template<class Read,class Decode>
    std::shared_ptr<const scene_source::WorldMaterial> get_material(
            std::uint32_t address,unsigned bytes,Read &&read,Decode &&decode,
            std::shared_ptr<const scene_source::WorldMaterial> parent={}) {
        auto &entry=source_entry(address,bytes);
        if(entry.dirty || !entry.material) {
            const std::span<const std::uint8_t> input=read();
            if(input.size()!=bytes)return {};
            if(!entry.material || !std::equal(input.begin(),input.end(),entry.source.begin(),entry.source.end())) {
                auto material=std::make_shared<scene_source::WorldMaterial>();
                if(!decode(*material,input))return {};
                material->revision=++revision_;
                entry.source.assign(input.begin(),input.end());
                entry.material=std::move(material);entry.material_variants.clear();
            }
            entry.dirty=false;
        }
        if(!parent || parent->registers.empty())return entry.material;
        const typename Entry::MaterialParent key=parent;
        if(const auto it=entry.material_variants.find(key);it!=entry.material_variants.end())return it->second;
        for(auto it=entry.material_variants.begin();it!=entry.material_variants.end();)
            if(it->first.expired())it=entry.material_variants.erase(it);else ++it;
        auto merged=std::make_shared<scene_source::WorldMaterial>();
        merged->registers=parent->registers;
        merged->registers.insert(merged->registers.end(),entry.material->registers.begin(),entry.material->registers.end());
        merged->revision=++revision_;
        entry.material_variants.emplace(key,merged);
        return merged;
    }
    template<class Read,class Decode>
    std::shared_ptr<const scene_source::WorldGeometry> get(
            std::uint32_t address,unsigned bytes,Read &&read,Decode &&decode,
            std::uint64_t resource=0) {
        auto &entry=source_entry(address,bytes);
        if(!entry.dirty && entry.geometry)return entry.geometry;
        const std::span<const std::uint8_t> input=read();
        if(input.size()!=bytes)return {};
        if(entry.geometry && std::equal(input.begin(),input.end(),entry.source.begin(),entry.source.end())) {
            entry.dirty=false;return entry.geometry;
        }
        auto geometry=std::make_shared<scene_source::WorldGeometry>();
        if(!decode(*geometry,input))return {};
        geometry->revision=++revision_;
        if(!scene_source::valid(*geometry))return {};
        if(resource)if(const auto prepare=world_mesh_prepare.load(std::memory_order_acquire))
            if(!prepare({resource,entry.lifetime,geometry}))return {};
        entry.source.assign(input.begin(),input.end());
        entry.geometry=std::move(geometry);entry.dirty=false;
        return entry.geometry;
    }
private:
    Entry &source_entry(std::uint32_t address,unsigned bytes) {
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        auto &entry=entries_.try_emplace(address).first->second;
        if(!entry.lifetime)entry.lifetime=++lifetime_;
        if(entry.bytes!=bytes) {
            entry.bytes=bytes;entry.dirty=true;
            const auto first=address>>scene_source::world_page_shift;
            const auto end=(std::uint64_t(address)+bytes-1)>>scene_source::world_page_shift;
            for(auto page=first;page<=end && page<scene_source::world_page_count;++page) {
                scene_source::world_source_pages[page]=true;
                auto &addresses=pages_[page];
                if(std::find(addresses.begin(),addresses.end(),address)==addresses.end())addresses.push_back(address);
            }
        }
        first_=std::min(first_,address);last_=std::max(last_,std::uint64_t(address)+bytes);
        return entry;
    }
};
inline WorldResources world_resources;
inline void world_resource_written(std::uint32_t address,unsigned bytes) {
    world_resources.written(address,bytes);
}
inline void observe_world_resources() noexcept {
    scene_source::world_write_observer.store(world_resource_written,std::memory_order_release);
}
// The SDK free owner supplies the actual chunk extent before coalescing.
// Native meshes are retired with that allocation, including same-address
// reuse whose source bytes happen to be identical.
inline void world_allocation_freed(std::uint32_t allocation,std::span<const std::uint8_t> ram) noexcept {
    const auto address=allocation&0x1fffffffu;
    if(address<8 || address>ram.size() || ram.size()-address<4)return;
    std::uint32_t bytes;std::memcpy(&bytes,ram.data()+address-4,4);bytes&=~1u;
    if(bytes<8 || bytes>ram.size()-(address-8))return;
    world_resources.release(address-8,bytes);
}
struct KickClaim {
    const Draw &draw;
    unsigned assembled_kind;
    bool consumed{};
};
inline thread_local KickClaim *active_kick{};
// Scoped by the ordered parser to the exact run or kick. Not persisted.
class KickScope {
    KickClaim claim_;
    KickClaim *prior_;
public:
    explicit KickScope(const Draw &d, unsigned assembled_kind=8) noexcept
        :claim_{d,assembled_kind==8 ? d.header.prim&7u : assembled_kind},prior_(active_kick) {
        active_kick=prior_?nullptr:&claim_;
    }
    ~KickScope() { active_kick=prior_; }
    KickScope(const KickScope &)=delete;
    KickScope &operator=(const KickScope &)=delete;
};

constexpr unsigned payload_qwords(unsigned n) noexcept {return 3+2*n;}
constexpr unsigned qwords(unsigned n) noexcept {return 1+payload_qwords(n);}
constexpr unsigned max_payload=payload_qwords(max_vertices);
// PACKED NOP with one register. The ignored register nibbles hold a versioned
// discriminator. Old scanners can count payload words without interpreting
// any of the command as A+D or image data.
inline constexpr std::uint64_t tag_base=(1ull<<60)|0x8000ull;
inline constexpr std::uint64_t tag_regs=0x41543147454f4d0full;
constexpr bool envelope(std::uint64_t lo,std::uint64_t hi) noexcept {
    const unsigned n=unsigned(lo&0x7fff);
    return hi==tag_regs && (lo&~0x7fffull)==tag_base &&
        n>=5 && n<=max_payload;
}
inline bool valid(const Draw &d) noexcept {
    const auto &h=d.header;
    if(h.prim>0x7ff || h.family>unsigned(Family::offscreen) ||
       (h.flags&~(world|texture_write|source_plane|atlas_cell)) ||
       !std::isfinite(h.x_scale) || h.x_scale<=0 || h.x_scale>1 ||
       !h.count || h.count>max_vertices) return false;
    switch(h.prim&7) {
    case 0: break;
    case 1: case 6: if(h.count<2 || h.count%2) return false; break;
    case 2: if(h.count<2) return false; break;
    case 3: if(h.count<3 || h.count%3) return false; break;
    case 4: case 5: if(h.count<3) return false; break;
    default: return false;
    }
    if((h.flags&atlas_cell) && (h.cell.left<0 || h.cell.top<0 ||
       h.cell.right<h.cell.left || h.cell.bottom<h.cell.top ||
       h.cell.right>2047 || h.cell.bottom>2047)) return false;
    for(unsigned i=0;i<h.count;++i) {
        const auto &v=d.vertices[i];
        if(!std::isfinite(v.x)||!std::isfinite(v.y)||!std::isfinite(v.u)||
           !std::isfinite(v.v)||!std::isfinite(v.q)||v.fog>255) return false;
    }
    return true;
}
using Wire=std::array<std::uint8_t,qwords(max_vertices)*16>;
inline void put(std::span<std::uint8_t> b,unsigned word,std::uint32_t v) noexcept {
    for(unsigned i=0;i<4;++i)b[4*word+i]=std::uint8_t(v>>(8*i));
}
inline std::uint32_t get(std::span<const std::uint8_t> b,unsigned word) noexcept {
    std::uint32_t v=0;for(unsigned i=0;i<4;++i)v|=std::uint32_t(b[4*word+i])<<(8*i);return v;
}
inline unsigned encode(const Draw &d,Wire &out) noexcept {
    if(!valid(d))return 0;
    const auto &h=d.header;
    put(out,0,std::uint32_t(tag_base|payload_qwords(h.count)));put(out,1,std::uint32_t(tag_base>>32));
    put(out,2,std::uint32_t(tag_regs));put(out,3,std::uint32_t(tag_regs>>32));
    const std::uint32_t words[]={h.prim,std::uint32_t(h.tex0),std::uint32_t(h.tex0>>32),
        std::bit_cast<std::uint32_t>(h.x_scale),h.flags,h.count,h.family,
        std::bit_cast<std::uint32_t>(h.cell.left),std::bit_cast<std::uint32_t>(h.cell.top),
        std::bit_cast<std::uint32_t>(h.cell.right),std::bit_cast<std::uint32_t>(h.cell.bottom),0};
    for(unsigned i=0;i<header_words;++i)put(out,4+i,words[i]);
    for(unsigned i=0;i<h.count;++i){
        const auto &v=d.vertices[i];
        const std::uint32_t w[]={std::bit_cast<std::uint32_t>(v.x),std::bit_cast<std::uint32_t>(v.y),
            v.z,v.rgba,std::bit_cast<std::uint32_t>(v.u),std::bit_cast<std::uint32_t>(v.v),
            std::bit_cast<std::uint32_t>(v.q),v.fog};
        for(unsigned j=0;j<vertex_words;++j)put(out,4+header_words+i*vertex_words+j,w[j]);
    }
    return qwords(h.count);
}
// The pending state belongs to one ordered stream/path, never a global
// producer pointer. It contains only owned bytes and can be serialized.
struct Pending {
    Draw draw{};
    std::array<std::uint8_t,max_payload*16> bytes{};
    unsigned next{},total{};
    bool complete{};
    void reset() noexcept {next=total=0;complete=false;}
};
inline bool append(Pending &p,unsigned index,unsigned total,std::span<const std::uint8_t> word) noexcept {
    if(index==0){p.reset();p.total=total;}
    if(word.size()!=16 || total<5 || total>max_payload ||
       total!=p.total || index!=p.next || index>=total || p.complete){
        p.reset();return false;
    }
    for(unsigned j=0;j<16;++j)p.bytes[16*index+j]=word[j];
    if(++p.next!=total)return false;
    const auto b=std::span<const std::uint8_t>(p.bytes).first(total*16);
    const auto f=[&](unsigned i){return std::bit_cast<float>(get(b,i));};
    const auto s=[&](unsigned i){return std::bit_cast<std::int32_t>(get(b,i));};
    Draw d{};
    d.header={get(b,0),std::uint64_t(get(b,1))|(std::uint64_t(get(b,2))<<32),
        f(3),get(b,4),get(b,5),get(b,6),{s(7),s(8),s(9),s(10)}};
    const auto version=get(b,11);
    if(version || d.header.count>max_vertices || payload_qwords(d.header.count)!=total){
        p.reset();return false;
    }
    for(unsigned i=0;i<d.header.count;++i){
        const unsigned k=header_words+i*vertex_words;
        d.vertices[i]={f(k),f(k+1),get(b,k+2),get(b,k+3),f(k+4),f(k+5),f(k+6),get(b,k+7)};
    }
    if(!valid(d)){p.reset();return false;}
    p.draw=d;p.complete=true;return true;
}
struct Shape { unsigned prim{},count{};std::array<Vertex,3> vertices{}; };
template<class Emit> bool shapes(const Draw &d,Emit &&emit) {
    if(!valid(d))return false;
    const auto &h=d.header;
    auto one=[&](unsigned prim,unsigned n,unsigned a,unsigned b=0,unsigned c=0){
        emit(Shape{(h.prim&~7u)|prim,n,{d.vertices[a],d.vertices[b],d.vertices[c]}});
    };
    switch(h.prim&7){
    case 0: for(unsigned i=0;i<h.count;++i)one(0,1,i);break;
    case 1:case 6:for(unsigned i=0;i<h.count;i+=2)one(h.prim&7,2,i,i+1);break;
    case 2:for(unsigned i=1;i<h.count;++i)one(1,2,i-1,i);break;
    case 3:for(unsigned i=0;i<h.count;i+=3)one(3,3,i,i+1,i+2);break;
    case 4:for(unsigned i=2;i<h.count;++i)one(3,3,i-2+(i&1),i-1-(i&1),i);break;
    case 5:for(unsigned i=2;i<h.count;++i)one(3,3,0,i-1,i);break;
    }
    return true;
}
} // namespace ps2::at1_geometry
#endif // PS2_AT1_GEOMETRY_HPP
