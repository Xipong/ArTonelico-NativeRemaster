#ifndef PS2_AT1_GEOMETRY_HPP
#define PS2_AT1_GEOMETRY_HPP
// Ordered native geometry command. This is a new wire ABI, reconstructed from
// the recovered producer tests; it is not an alias for the GS vertex format.
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace ps2::gs { struct State; }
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
    // Namespaced part and owning lifetime. Zero/zero is an ordinary draw,
    // not a candidate for matching across pictures.
    std::uint64_t motion_part{}, motion_lifetime{};
};
// Bound only by the native render owner during initialization. No source
// author may publish commands without a consumer that understands this ABI.
using Consumer=bool (*)(const gs::State &,const Draw &);
inline Consumer consumer=nullptr;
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

constexpr unsigned payload_qwords(unsigned n,bool motion=false) noexcept {return 3+2*n+unsigned(motion);}
constexpr unsigned qwords(unsigned n,bool motion=false) noexcept {return 1+payload_qwords(n,motion);}
constexpr unsigned max_payload=payload_qwords(max_vertices,true);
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
    if(bool(d.motion_part)!=bool(d.motion_lifetime) ||
       h.prim>0x7ff || h.family>unsigned(Family::offscreen) ||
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
using Wire=std::array<std::uint8_t,qwords(max_vertices,true)*16>;
inline void put(std::span<std::uint8_t> b,unsigned word,std::uint32_t v) noexcept {
    for(unsigned i=0;i<4;++i)b[4*word+i]=std::uint8_t(v>>(8*i));
}
inline std::uint32_t get(std::span<const std::uint8_t> b,unsigned word) noexcept {
    std::uint32_t v=0;for(unsigned i=0;i<4;++i)v|=std::uint32_t(b[4*word+i])<<(8*i);return v;
}
inline unsigned encode(const Draw &d,Wire &out) noexcept {
    if(!valid(d))return 0;
    const auto &h=d.header;
    const bool motion=d.motion_part!=0;
    put(out,0,std::uint32_t(tag_base|payload_qwords(h.count,motion)));put(out,1,std::uint32_t(tag_base>>32));
    put(out,2,std::uint32_t(tag_regs));put(out,3,std::uint32_t(tag_regs>>32));
    const std::uint32_t words[]={h.prim,std::uint32_t(h.tex0),std::uint32_t(h.tex0>>32),
        std::bit_cast<std::uint32_t>(h.x_scale),h.flags,h.count,h.family,
        std::bit_cast<std::uint32_t>(h.cell.left),std::bit_cast<std::uint32_t>(h.cell.top),
        std::bit_cast<std::uint32_t>(h.cell.right),std::bit_cast<std::uint32_t>(h.cell.bottom),unsigned(motion)};
    for(unsigned i=0;i<header_words;++i)put(out,4+i,words[i]);
    for(unsigned i=0;i<h.count;++i){
        const auto &v=d.vertices[i];
        const std::uint32_t w[]={std::bit_cast<std::uint32_t>(v.x),std::bit_cast<std::uint32_t>(v.y),
            v.z,v.rgba,std::bit_cast<std::uint32_t>(v.u),std::bit_cast<std::uint32_t>(v.v),
            std::bit_cast<std::uint32_t>(v.q),v.fog};
        for(unsigned j=0;j<vertex_words;++j)put(out,4+header_words+i*vertex_words+j,w[j]);
    }
    if(motion) {
        const unsigned k=4+header_words+h.count*vertex_words;
        put(out,k,std::uint32_t(d.motion_part));put(out,k+1,std::uint32_t(d.motion_part>>32));
        put(out,k+2,std::uint32_t(d.motion_lifetime));put(out,k+3,std::uint32_t(d.motion_lifetime>>32));
    }
    return qwords(h.count,motion);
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
    if(version>1 || d.header.count>max_vertices || payload_qwords(d.header.count,version!=0)!=total){
        p.reset();return false;
    }
    for(unsigned i=0;i<d.header.count;++i){
        const unsigned k=header_words+i*vertex_words;
        d.vertices[i]={f(k),f(k+1),get(b,k+2),get(b,k+3),f(k+4),f(k+5),f(k+6),get(b,k+7)};
    }
    if(version) {
        const unsigned k=header_words+d.header.count*vertex_words;
        d.motion_part=get(b,k)|(std::uint64_t(get(b,k+1))<<32);
        d.motion_lifetime=get(b,k+2)|(std::uint64_t(get(b,k+3))<<32);
        if(!d.motion_part || !d.motion_lifetime){p.reset();return false;}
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
