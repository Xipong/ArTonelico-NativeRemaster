#include "at1_scene_geometry.hpp"
#include "ps2/generated.hpp"
#ifdef AT1_SCENE_GEOMETRY_DIAG
#include "gs/scene_geometry_diag.hpp"
#endif

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace ps2::at1_scene_geometry {
namespace {
using Vec = std::array<double,4>;
struct Corner { Vec position; std::array<double,2> st; };
thread_local const Hooks *active{};
constexpr std::uint32_t record_bytes=368, display_writer=0xade9c0;
constexpr unsigned bank_bytes=8192, clip_stack=928;
struct Pending { Work work; unsigned stack, record, camera; };
thread_local std::optional<Pending> pending;
bool ram(std::uint32_t p,std::size_t n,unsigned align) noexcept {
    return p>=16 && p%align==0 && p<kRamSize && n<=kRamSize-p;
}
float f32(unsigned word) noexcept { return std::bit_cast<float>(word); }
Vec read_vec(unsigned at) noexcept {
    return {f32(ld32(at)),f32(ld32(at+4)),f32(ld32(at+8)),f32(ld32(at+12))};
}
Vec project(const Cpu &c,unsigned first,const Vec &v) noexcept {
    Vec out{};
    for (unsigned i=0;i<4;++i)
        for (unsigned j=0;j<4;++j) out[i]+=double(f32(c.vu0.vf[first+j].w[i]))*v[j];
    return out;
}
bool finite(const Vec &v) noexcept {
    return std::ranges::all_of(v,[](auto x){return std::isfinite(x);});
}
struct Polygon {
    std::array<Corner,8> corners;
    unsigned count;
};
// Preserve the two original non-side planes (indices 2 and 3). The classic
// X planes must not remove geometry before the target applies its aperture.
// Interpolate authored ST in the same space as positions; do not divide by W.
bool clip_non_side(Polygon &p,unsigned camera) noexcept {
    for (unsigned i=2;i<4 && p.count;++i) {
        const auto origin=read_vec(camera+1024+16*i), normal=read_vec(camera+1088+16*i);
        if (!finite(origin) || !finite(normal)) return false;
        const double len=std::hypot(normal[0],normal[1],normal[2]);
        if (!(len>.99 && len<1.01)) return false;
        const auto distance=[&](const Corner &c){
            double d{};
            for (unsigned j=0;j<3;++j) d+=(origin[j]-c.position[j])*normal[j];
            return d;
        };
        const auto emit=[](Polygon &out,const Corner &v) {
            if (out.count==out.corners.size()) return false;
            out.corners[out.count++]=v;
            return true;
        };
        Polygon out{};
        auto a=p.corners[p.count-1]; auto d_a=distance(a);
        for (unsigned j=0;j<p.count;++j) {
            const auto &b=p.corners[j]; auto d_b=distance(b);
            if ((d_a<0 && d_b>0) || (d_a>0 && d_b<0)) {
                const auto t=d_a/(d_a-d_b);
                Corner q;
                for (unsigned k=0;k<4;++k) q.position[k]=std::lerp(a.position[k],b.position[k],t);
                for (unsigned k=0;k<2;++k) q.st[k]=std::lerp(a.st[k],b.st[k],t);
                if (!emit(out,q)) return false;
            }
            if (d_b>=0 && !emit(out,b)) return false;
            a=b; d_a=d_b;
        }
        p=out;
    }
    return p.count>=3;
}

void capture(const Cpu &c,const Hooks &hooks,Writer writer) {
    const auto clipped=writer==Writer::clipped_fan;
    const auto record=c.r[clipped?17:16].w[0], camera=c.r[clipped?16:17].w[0];
    if (c.r[31].d[0]!=(clipped?0x15b7bcu:0x15ab34u) ||
        c.r[clipped?17:16].d[0]!=record || c.r[clipped?16:17].d[0]!=camera ||
        !ram(record,record_bytes,16) || !ram(camera,clipped?1156:4,16) ||
        ld32(camera)!=display_writer || ld8(record+352)!=4 ||
        (clipped ? ld32(camera+1152)!=4 : ld16(record+4)!=1)) return;
    const auto descriptor=ld32(record);
    if (!ram(descriptor,16,4) || static_cast<std::int16_t>(ld16(descriptor+8))<0) return;
    const auto slot=ld16(record+356);
    if (slot>=0x1055) return;
    Source src{writer,{slot},display_writer,ld8(record+353),ld8(record+354),{}};
    for (unsigned i=0;i<4;++i) {
        const auto channel=ld32(record+16+4*i); // one byte in each source word
        if (channel>255) return;
        src.rgba[i]=static_cast<std::uint8_t>(channel);
    }
    auto bind=hooks.bind(hooks.owner,src);
    if (!bind || !bind->target.stamp || !bind->depth_max || !bind->revision || !bind->material.valid() ||
        bind->material.uses_straight_sampling() || !bind->lease.image ||
        bind->lease.key.id!=src.image || !bind->aperture.width || !bind->aperture.height) return;
    const auto &a=bind->aperture;
    Polygon p{{},4};
    for (unsigned i=0;i<4;++i) {
        auto pos=read_vec(record+192+16*i);
        const auto uv=read_vec(record+32+16*i);
        const auto unit=[](double f){return f>=0.0 && f<=1.0;};
        if (!finite(pos) || !unit(uv[0]) || !unit(uv[1])) return;
        if (clipped) pos=project(c,16,pos);
        if (!finite(pos)) return;
        p.corners[i]={pos,{uv[0],uv[1]}};
    }
    if (clipped && !clip_non_side(p,camera)) return;
    auto geo=std::make_shared<author::MeshGeometry>();
    geo->vertices.reserve(p.count);
    geo->indices.reserve(3*(p.count-2));
    for (const auto &v:std::span(p.corners).first(p.count)) {
        auto h=project(c,20,v.position);
        if (!finite(h) || h[3]<=0) return;
        // The original aperture origin is in sixteenths of projected source
        // pixels. Leave X unscaled: WGPU applies the selected target x_scale.
        const auto w=h[3];
        h={(h[0]-a.x16*w/16.)*2/a.width-w, w-(h[1]-a.y16*w/16.)*2/a.height,
           h[2]/(double(bind->depth_max)+1), w};
        if (!std::ranges::all_of(h,[](auto x){return std::abs(x)<=std::numeric_limits<float>::max();})) return;
        geo->vertices.push_back({{float(h[0]),float(h[1]),float(h[2]),float(h[3])},
                                 {float(v.st[0]),float(v.st[1])}});
    }
    for (unsigned i=1;i+1<p.count;++i) geo->indices.insert(geo->indices.end(),{0u,i,i+1});
    const auto count=static_cast<std::uint32_t>(geo->indices.size());
    author::Group group{{{a}},{{src.image.value,bind->lease.image,bind->revision,bind->linear}},
                        {author::MeshDraw{0,src.image.value,std::move(geo),0,count,bind->material,{}}}};
    Work work{src,bind->target,bind->lease.key,std::move(group),{},bind->depth_max};
    if (!clipped) return hooks.offer(hooks.owner,std::move(work));
    pending=Pending{std::move(work),c.r[29].w[0],record,camera};
}
const Hooks *current_hooks() noexcept {
    if (active) return active;
#ifdef AT1_SCENE_GEOMETRY_DIAG
    return diagnostic::hooks();
#else
    return nullptr;
#endif
}
void before(const Cpu &c,Writer writer) noexcept {
    pending.reset();
    const auto *hooks=current_hooks();
    if (!hooks || !hooks->bind || !hooks->offer) return;
    try { capture(c,*hooks,writer); } catch (...) { /* original author always runs */ }
}
}

Scope::Scope(const Hooks &h) noexcept : previous_(active),hooks_(h) { pending.reset(); active=&hooks_; }
Scope::~Scope() { pending.reset(); active=previous_; }
ClippedInvocation::ClippedInvocation(const Cpu &c) noexcept { before(c,Writer::clipped_fan); }
ClippedInvocation::~ClippedInvocation() { pending.reset(); }
void before_direct(const Cpu &c) noexcept { before(c,Writer::direct_fan); }

void reserve_clipped_fan(const Cpu &c) noexcept {
    if (!pending) return;
    auto &p=*pending;
    const auto sp=c.r[29].w[0];
    if (p.work.old.size || c.r[29].d[0]!=sp || !ram(sp,clip_stack,16) || sp+clip_stack!=p.stack ||
        ld64(sp+848)!=p.camera || ld64(sp+856)!=p.record || ld64(sp+920)!=0x15b7d4u ||
        c.r[21].d[0]!=display_writer || c.r[22].d[0]!=p.record+16u) {
        pending.reset();
        return;
    }
    // 157C08 is reached after material preparation and the stock rollover.
    // The unmodified writer now emits 2 setup QWs, the tag, then 3 QWs/vertex.
    const auto n=c.r[20].d[0];
    const auto bank=ld32(display_writer+4), cursor=ld32(display_writer);
    if (n<3 || n>10 || (bank!=kScratchpadBase && bank!=kScratchpadBase+bank_bytes) ||
        (cursor&15u) || cursor<bank || cursor-bank>bank_bytes-48u-48u*n) {
        pending.reset();
        return;
    }
    auto &fan=p.work.old;
    fan.bank=bank;
    fan.offset=cursor-bank+32;
    fan.size=16+48*static_cast<unsigned>(n);
    for (unsigned i=0;i<fan.size/8;++i)
        fan.lanes[i]=scratch_revision::snapshot64(bank-kScratchpadBase+fan.offset+8*i);
}

void ClippedInvocation::complete(const Cpu &c) noexcept {
    auto p=std::exchange(pending,{});
    if (!p) return;
    const auto *hooks=current_hooks();
    auto &fan=p->work.old;
    if (!hooks || c.r[31].d[0]!=0x15b7d4u || c.r[29].w[0]!=p->stack ||
        c.r[16].d[0]!=p->camera || c.r[17].d[0]!=p->record || !fan.size ||
        ld32(display_writer+4)!=fan.bank || ld32(display_writer)!=fan.bank+fan.offset+fan.size) return;
    for (unsigned i=0;i<fan.size/8;++i) {
        auto &before=fan.lanes[i];
        const auto after=scratch_revision::snapshot64(before.offset);
        // Every lane in the certified tag+vertices is written exactly once.
        // An intervening identical write or reset can't acquire ownership.
        if (!before.epoch || before.epoch!=after.epoch || after.revision<=before.revision ||
            after.revision-before.revision!=1u) return;
        before=after;
    }
    const auto original=std::span(g_spr+(fan.bank-kScratchpadBase+fan.offset),fan.size);
    if (!no_kick_registers(original)) return;
    std::memcpy(fan.bytes.data(),original.data(),fan.size);
    hooks->offer(hooks->owner,std::move(p->work));
}

bool Fan::matches_transfer(std::span<const std::uint8_t> data) const noexcept {
    if ((bank!=kScratchpadBase && bank!=kScratchpadBase+bank_bytes) || (offset&15u) ||
        !size || (size&15u) || size>bytes.size() || offset>bank_bytes-size ||
        offset>data.size() || size>data.size()-offset ||
        std::memcmp(data.data()+offset,bytes.data(),size)!=0) return false;
    for (unsigned i=0;i<size/8;++i)
        if (lanes[i].offset!=bank-kScratchpadBase+offset+8*i || !scratch_revision::matches64(lanes[i])) return false;
    return true;
}

} // namespace ps2::at1_scene_geometry
