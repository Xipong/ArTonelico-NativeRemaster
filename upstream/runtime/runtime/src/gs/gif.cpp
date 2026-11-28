#include "at1_new_game_transition.hpp"
#include "gif.hpp"
#include "at1_geometry.hpp"
#include "at1_qmap_motion.hpp"
#include <stdexcept>
#include "at1_q38_source.hpp"
#include "at1_encounter_hud_qa.hpp"
#include "battle_particle_ordered.hpp"

#include "gs.hpp"
#include "at1_backdrop.hpp"
#include "queue.hpp"
#include "../vif.hpp"
#include "../vu_micro.hpp"

#include "ps2/state.hpp"
#include "ps2/at1_motion_ingress.hpp"
#include "at1_native_ui.hpp"
#include "at1_scene_capture.hpp"
#ifdef AT1_SCENE_GEOMETRY_DIAG
#include "scene_geometry_diag.hpp"
#endif

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace ps2::gif {

namespace {

struct Path {
    bool active = false;
    std::uint32_t nloop = 0, loop = 0, nreg = 0, reg = 0, flg = 0;
    std::uint64_t regs = 0;
    bool eop = false;
    bool address_data = false;
};

Path g_paths[4];
// Ordered render-path ownership, independent of temporary GsSink instances.
at1_geometry::Pending g_native_geometry[4];
std::uint32_t g_stat = 0;
std::uint64_t g_tags[4][4];

template <typename Sink>
void walk(Path &p, const std::uint8_t *data, std::uint32_t qwc, Sink &sink) {
    for (std::uint32_t i = 0; i < qwc; ++i) {
        Reg128 q;
        std::memcpy(&q, data + static_cast<std::size_t>(i) * 16, 16);
        if (!p.active) {
            p.nloop = static_cast<std::uint32_t>(q.d[0]) & 0x7FFFu;
            p.eop = (q.d[0] >> 15) & 1u;
            p.flg = static_cast<std::uint32_t>(q.d[0] >> 58) & 3u;
            p.nreg = static_cast<std::uint32_t>(q.d[0] >> 60) & 0xFu;
            if (!p.nreg) p.nreg = 16;
            p.regs = q.d[1];
            p.loop = 0;
            p.reg = 0;
            if constexpr (requires { sink.scene_tag(data, qwc); }) sink.scene_tag(data+std::size_t(i)*16,qwc-i);
            sink.tag(p, q);
            p.active = p.nloop != 0;
            // Replacement belongs at the real GIF consumer, AFTER the game has
            // performed packet accounting, DMA and packet-bank rotation. Never
            // reconstruct or retain fragmented packets on the native side.
            if constexpr (requires { sink.native_packet(data,qwc,q); }) {
                if (const auto n=sink.native_packet(data + static_cast<std::size_t>(i)*16,qwc-i,q)) {
                    p.active = false;
                    p.loop = p.nloop;
                    p.reg = 0;
                    i += n-1;
                }
            }
            continue;
        }
        switch (p.flg) {
        case 0: {
            // PACKED data is nearly all of a draw: take the qwords one after another with the loop counters in registers (the sink is a call
            // the compiler cannot see into, so with `p` in memory it would load and store them for every qword) and write them back at the end.
            std::uint32_t reg = p.reg, loop = p.loop;
            const std::uint32_t nreg = p.nreg, nloop = p.nloop;
            const std::uint64_t regs = p.regs;
            if (sink.runs(regs, nreg)) {
                // the rest of this tag's data, or of this message, in one call (gs::write_packed_run)
                const std::uint64_t left = static_cast<std::uint64_t>(nloop - loop) * nreg - reg;
                const std::uint32_t n = static_cast<std::uint32_t>(std::min<std::uint64_t>(left, qwc - i));
                sink.packed_run(data + static_cast<std::size_t>(i) * 16, n, regs, nreg, reg);
                const std::uint64_t done = static_cast<std::uint64_t>(loop) * nreg + reg + n;
                p.loop = static_cast<std::uint32_t>(done / nreg);
                p.reg = static_cast<std::uint32_t>(done % nreg);
                if (p.loop >= nloop) p.active = false;
                i += n - 1;
                break;
            }
            for (;;) {
                sink.packed(static_cast<std::uint32_t>(regs >> (reg * 4)) & 0xFu, q);
                if (++reg >= nreg) {
                    reg = 0;
                    if (++loop >= nloop) {
                        p.active = false;
                        break;
                    }
                }
                if (i + 1 >= qwc) break;
                ++i;
                std::memcpy(&q, data + static_cast<std::size_t>(i) * 16, 16);
            }
            p.reg = reg;
            p.loop = loop;
            break;
        }
        case 1:
            for (int half = 0; half < 2 && p.active; ++half) {
                const auto reg=static_cast<std::uint32_t>(p.regs >> (p.reg * 4)) & 0xFu;
                if constexpr (requires { sink.reglist_at(reg,q.d[half],data); })
                    sink.reglist_at(reg,q.d[half],data+static_cast<std::size_t>(i)*16+half*8);
                else sink.reglist(reg,q.d[half]);
                if (++p.reg >= p.nreg) {
                    p.reg = 0;
                    if (++p.loop >= p.nloop) p.active = false;
                }
            }
            break;
        default: {
            const std::uint32_t run = std::min(qwc - i, p.nloop - p.loop);
            sink.image(data + static_cast<std::size_t>(i) * 16, run);
            p.loop += run;
            i += run - 1;
            if (p.loop >= p.nloop) p.active = false;
            break;
        }
        }
    }
}

// In the path argument of a GIF message: end that path's packet there (end_runaway_kick).
constexpr int kEndPacket = 0x100;

// Signs that the GIF is reading something that is not a packet (vertex data taken for a tag, which then sprays the rest over random
// registers): writes to GS registers that do not exist, and XGKICK packets without an end. A game does neither on purpose. Counted
// per path on the drawing thread (render()), with the first of each kept, and printed by stats(), so a player's log shows which
// path and from which frame on (public issue #69, Nickelodeon Barnyard: about 15000 writes to every missing register).
struct Odd {
    std::uint64_t count = 0;
    std::uint32_t frame = 0, reg = 0, address = 0;
    char how = 0;  // 'a' an A+D address, 'p' a PACKED register descriptor, 'r' a REGLIST one
    std::uint64_t tag[2] = {0, 0};
};
Odd g_missing[4], g_runaway[4];
std::uint64_t g_last_tag[4][2];

// The GS registers by address (GS manual, register list; 0x7F is the address ps2sdk writes as a NOP).
constexpr std::uint64_t kRegsLow = 0xA8F000041FF037FFull, kRegsHigh = 0x80000007001FFFFFull;
bool exists(std::uint32_t reg) { return reg < 64 ? ((kRegsLow >> reg) & 1u) : reg < 128 && ((kRegsHigh >> (reg - 64)) & 1u); }

// The first of each is also printed at once: a run that freezes later never reaches stats().
void note(Odd &o, int path, std::uint32_t reg, char how, std::uint32_t address) {
    if (o.count++) return;
    o.frame = gs::present_frame();
    o.reg = reg;
    o.how = how;
    o.address = address;
    o.tag[0] = g_last_tag[path][0];
    o.tag[1] = g_last_tag[path][1];
    if (how)
        std::fprintf(stderr, "[gif] path %d writes a GS register that does not exist about frame %u (%s 0x%02X, packet tag %016llX %016llX)\n", path, o.frame,
                     how == 'a' ? "A+D address" : how == 'p' ? "PACKED descriptor" : "REGLIST descriptor", reg,
                     static_cast<unsigned long long>(o.tag[1]), static_cast<unsigned long long>(o.tag[0]));
    else
        std::fprintf(stderr, "[gif] path %d: an XGKICK packet did not end within VU1's data memory about frame %u (kicked at 0x%03X, last tag %016llX %016llX)\n",
                     path, o.frame, address, static_cast<unsigned long long>(o.tag[1]), static_cast<unsigned long long>(o.tag[0]));
}

namespace hse = at1_scene_capture::hse_gif;

struct GsSink {
    int path;
    const std::uint8_t *native_batch = nullptr;
    std::span<const at1::native_packets::Claim> native_claims{};
    at1::hud_packets::Walker hud{};
    const at1_scene_provenance::Message *scene=nullptr;
    const at1_scene_provenance::Claim *scene_claim=nullptr;
    void scene_tag(const std::uint8_t *data,std::uint32_t remaining) {
        scene_claim=nullptr;if(!scene||remaining<7)return;
        for(unsigned i=0;i<scene->count;++i)if(data==scene->stream.data()+scene->claims[i].offset){scene_claim=&scene->claims[i];return;}
    }
    unsigned native_packet(const std::uint8_t *data,std::uint32_t remaining,const Reg128 &tag) {
        hud.begin_tag(data,remaining,tag.d[0],tag.d[1]);
        const auto census=[&](motion_ingress::Family family,unsigned complete,bool marked) {
            motion_ingress::gs.hit(family,motion_ingress::Step::stock);
            if (remaining<complete) motion_ingress::gs.hit(family,motion_ingress::Step::split);
            if (marked) motion_ingress::gs.hit(family,motion_ingress::Step::marked);
        };
        const bool trace=path==3 && motion_ingress::gs.active();
        if (trace) [[unlikely]] {
            namespace qmap=at1_qmap_atlas;
            const auto ctx=unsigned((tag.d[0]>>56)&1u);
            if (tag.d[0]==qmap::sprite_header(ctx) && tag.d[1]==qmap::sprite_registers(ctx))
                census(motion_ingress::Family::qmap_sprite,7,remaining>=3 && load<unsigned>(data+40)==qmap::sprite_marker);
            if (tag.d[0]==atlas_dma::quad_tag(ctx) && tag.d[1]==atlas_dma::quad_regs(ctx))
                census(motion_ingress::Family::qmap_quad,atlas_dma::quad_words,false); // motion mark is out-of-band
        }
        // A field actor stamp can be read only at this real, complete PATH3
        // tag. Split/unmarked packets remain stock; their stamped bits are
        // already ignored by PACKED RGBAQ and UV. PRE has executed once in
        // tag(); the ordinary run still owns TEX0/CLUT, UV and vertex queues.
        namespace actor=at1_scene_capture::actor_motion;
        const auto actor_qwc=tag.d[0]==actor::sprite_tag && tag.d[1]==actor::sprite_regs ? 7u :
            tag.d[0]==actor::strip_tag && tag.d[1]==actor::strip_regs ? 11u : 0u;
        const auto actor_family=actor_qwc==7 ? motion_ingress::Family::actor_sprite : motion_ingress::Family::actor_strip;
        if (trace && actor_qwc)
            census(actor_family,actor_qwc,remaining>=3 && (load<unsigned>(data+32)>>8)==actor::magic);
        if(path==3 && !scene_claim && actor_qwc && remaining>=actor_qwc && (load<unsigned>(data+32)>>8)==actor::magic) {
            at1_geometry::Draw draw;
            if(actor::decode({data,actor_qwc*16u},draw)) {
                motion_ingress::gs.hit(actor_family,motion_ingress::Step::decoded);
                hud.clear();
                const auto fog=static_cast<std::uint8_t>(gs::g_state.fog>>56);
                for(unsigned i=0;i<draw.header.count;++i) draw.vertices[i].fog=fog;
                const auto *payload=data+16;
                if(actor_qwc==7) {
                    const at1_geometry::KickScope scope(draw);
                    gs::write_packed_run(payload,6,tag.d[1],6,0);
                } else {
                    // Exact triangle-strip queue order: no raster for the
                    // first two vertices, then one owned draw at each kick.
                    gs::write_packed_run(payload,6,tag.d[1],10,0);
                    for(unsigned i=0;i<2;++i) {
                        const auto triangle=actor::triangle(draw,i);
                        const at1_geometry::KickScope scope(triangle,4u);
                        gs::write_packed_run(payload+(6+i*2)*16,2,tag.d[1],10,6+i*2);
                    }
                }
                return actor_qwc; // shared kick performs stock fallback if native admission fails
            }
        }
        namespace field=at1_backdrop::field_motion;
        if (path==3 && tag.d[1]==at1_backdrop::fan_regs) {
            const unsigned corners=unsigned(tag.d[0]&0x7fffu), qwc=1+3*corners;
            const auto stock=(at1_backdrop::fan_tag&~0x7fffull)|corners;
            const auto original=tag.d[0]&~field::flag;
            const bool reflect=corners==4 && original==(stock|at1_backdrop::extend_left);
            const bool motion=(tag.d[0]&field::flag)==field::flag && !scene_claim && (reflect || original==stock);
            if (trace && (reflect || original==stock) && corners>=3 && corners<=field::max_corners)
                census(motion_ingress::Family::field,qwc,(tag.d[0]&field::flag)==field::flag);
            if ((reflect || motion) && corners>=3 && corners<=field::max_corners && remaining>=qwc) {
                // Validate the entire fan before offering any triangle. Split
                // packets and ADC changes keep their ordinary GS assembler.
                for (unsigned i=0; i<corners; ++i)
                    if (load<std::uint32_t>(data+(3u+i*3u)*16u+12u)&0x8000u) return 0;
                if(motion) {
                    const auto id=field::decode({data,qwc*16u});
                    if(id.life && (id.layer==field::Layer::floor || corners==4) &&
                       (!reflect || id.layer==field::Layer::backdrop)) {
                        motion_ingress::gs.hit(motion_ingress::Family::field,motion_ingress::Step::decoded);
                        gs::write_field_fan(data+16u,corners,reflect,id);
                        return qwc;
                    }
                }
                if(reflect) { gs::write_backdrop_fan(data+16u); return qwc; }
            }
        }
        const auto qwc=at1::native_packets::packet_qwc(tag.d[0],tag.d[1]);
        if (!qwc) return 0;
        if (remaining<qwc) {
            if(tag.d[1]==at1::native_packets::caption_regs)at1::native_ui::packet_consumer::invalidate();
            return 0;
        }
        // Only a sealed claim at this exact real tag boundary may draw. Claims
        // cannot be stolen by identical packets elsewhere in the same batch.
        if (path != 3 || !native_batch) return 0;
        const auto consume = at1::native_ui::packet_consumer::consume.load();
        if (!consume) return 0;
        for(const auto &claim:native_claims)
            if(claim.qwc==qwc && data==native_batch+claim.offset) {
                const auto pair=tag.d[1]==at1::native_packets::caption_regs ? hud.caption(data) : std::nullopt;
                at1::hud_packets::Scope scope(pair?&*pair:nullptr);
                return consume(claim.token,{data,std::size_t(qwc)*16}) ? qwc : 0;
            }
        return 0;
    }
    void tag(const Path &p, const Reg128 &q) {
        hud.clear(); // a HUD pair never spans a new tag or an intervening PRE
        auto &geometry=g_native_geometry[path];
        geometry.reset();
        if(path==3 && at1_geometry::envelope(q.d[0],q.d[1]))geometry.total=p.nloop;
        ++g_tags[path][p.flg];
        g_last_tag[path][0] = q.d[0];
        g_last_tag[path][1] = q.d[1];
        gs::g_state.q = 1.0f;
        if (((q.d[0] >> 46) & 1u) && p.flg == 0) gs::write(0x00, (q.d[0] >> 47) & 0x7FFu);
    }
    void packed(std::uint32_t reg, const Reg128 &q) {
        hud.clear();
        // 0xB is the one PACKED descriptor the GS manual leaves reserved; 0xE is A+D, whose address byte must name a register.
        if ((reg == 0xEu && !exists(static_cast<std::uint32_t>(q.d[1]) & 0xFFu)) || reg == 0xBu) [[unlikely]]
            note(g_missing[path], path, reg == 0xEu ? static_cast<std::uint32_t>(q.d[1]) & 0xFFu : reg, reg == 0xEu ? 'a' : 'p', 0);
        gs::write_packed(reg, q);
    }
    // True when none of the tag's descriptors is A+D (0xE, whose address is checked qword by qword) or the reserved 0xB: its data can then
    // go to the GS in runs (packed_run) with no check per qword.
    static bool runs(std::uint64_t regs, std::uint32_t nreg) {
        for (std::uint32_t r = 0; r < nreg; ++r) {
            const std::uint32_t d = static_cast<std::uint32_t>(regs >> (r * 4)) & 0xFu;
            if (d == 0xEu || d == 0xBu) return false;
        }
        return true;
    }
    void packed_run(const std::uint8_t *data, std::uint32_t count, std::uint64_t regs, std::uint32_t nreg, std::uint32_t reg) {
        hud.clear();
        auto &geometry=g_native_geometry[path];
        if(geometry.total) {
            if(regs!=at1_geometry::tag_regs || nreg!=1 || reg || count>geometry.total-geometry.next)
                throw std::runtime_error("invalid native geometry fragment");
            for(unsigned i=0;i<count;++i){
                const auto next=geometry.next,total=geometry.total;
                const bool complete=at1_geometry::append(geometry,next,total,{data+16*i,16});
                if(next+1==total){
                    if(!complete || !at1_geometry::consumer)
                        throw std::runtime_error("native geometry command has no owner");
                    auto &command=geometry.draw;
                    // The ordered GS command owner, not the standalone GPU
                    // recorder, owns material register writes and CLUT loads.
                    gs::write(0x00,command.header.prim);
                    if(!(gs::g_state.prmodecont&1))
                        command.header.prim=(command.header.prim&7u)|(gs::g_state.prmode&~7ull);
                    if(command.header.flags&at1_geometry::texture_write){
                        gs::write(0x06+((command.header.prim>>9)&1u),command.header.tex0);
                        command.header.flags&=~at1_geometry::texture_write;
                    }
                    if(!at1_geometry::consumer(gs::g_state,command))
                        throw std::runtime_error("native geometry command rejected");
                    geometry.reset();
                } else if(complete || geometry.next!=next+1)
                    throw std::runtime_error("invalid native geometry payload");
            }
            return;
        }
        if(path==3 && reg==0 && nreg==6 && count==6 && at1_geometry::consumer) [[unlikely]] {
            namespace qmap=at1_qmap_atlas;
            const auto tag=g_last_tag[3][0];
            const auto ctx=unsigned((tag>>56)&1u);
            if(tag==qmap::sprite_header(ctx) && regs==qmap::sprite_registers(ctx)) {
                if(const auto d=qmap::sprite_draw(data,ctx)) {
                    motion_ingress::gs.hit(motion_ingress::Family::qmap_sprite,motion_ingress::Step::decoded);
                    gs::write_atlas_rectangle(data,ctx,*d);
                    return;
                }
            }
        }
        // HiP's standard untextured XGKICK: a complete triangle list, after
        // its real PRIM/PRMODE writes and before any later PATH1 operation.
        if(path==1 && regs==0x412u && nreg==3 && reg==0) {
            const auto tag=g_last_tag[1][0];
            const auto corners=unsigned(tag&0x7fffu);
            if(tag==(0x3000000000008000ull|corners) && count==3*corners &&
               gs::draw_path1_untextured_triangles(data,corners)) return;
        }
        if(!scene||!scene_claim){gs::write_packed_run(data,count,regs,nreg,reg);return;}
        const auto *claim=scene_claim;
        const bool owned=scene&&claim&&data==scene->stream.data()+claim->offset+16&&
            count==6&&nreg==6&&reg==0&&regs==0xffffffffff535316ull;
        at1_scene_provenance::Scope observation(owned?claim:nullptr,scene?scene->serial:0);
        scene_claim=nullptr;
        gs::write_packed_run(data, count, regs, nreg, reg);
    }
    void reglist(std::uint32_t reg, std::uint64_t value) {
        if (reg == 0xBu || reg == 0xEu) [[unlikely]] note(g_missing[path], path, reg, 'r', 0);
        gs::write(reg, value);
    }
    void reglist_at(std::uint32_t reg,std::uint64_t value,const std::uint8_t *word) {
        if(reg==5 && (gs::g_state.prim&7u)==6 && gs::g_state.count<2) {
            const auto pair=hud.endpoint(word,value,gs::g_state.count==0);
            at1::hud_packets::Scope scope(pair?&*pair:nullptr);
            reglist(reg,value);return;
        }
        if(reg==13 && hud.awaiting_retired() && gs::g_state.prim==0x156u && gs::g_state.count==1) {
            const auto pair=hud.endpoint(word,value,false);
            reglist(reg,value); // ordinary XYZ3; diagnostics don't change it
            if(pair && !gs::g_state.count && at1::hud_packets::current(*pair)) {
                const auto &v=pair->second;
                const auto attrs=(gs::g_state.prmodecont&1u)?gs::g_state.prim:gs::g_state.prmode;
                ::at1::encounter_hud_qa::retired(v.frame,v.epoch,v.owner,v.reserved,
                                               gs::g_state.ctx[(attrs>>9)&1u].frame);
            }
            return;
        }
        if(reg==0 || reg==4 || reg==5 || reg==12 || reg==13)hud.clear();
        reglist(reg,value);
    }
    void image(const std::uint8_t *data, std::uint32_t qwords) { gs::write_image(data, qwords); }
};

// Separate instantiation: normal GIF tags and PACKED runs have no HSE work.
struct HseSink : GsSink {
    const std::uint8_t *base;
    std::span<const hse::Claim> remaining;
    const hse::Claim *claim=nullptr;

    void scene_tag(const std::uint8_t *data,std::uint32_t qwc) {
        claim=nullptr;
        const auto offset=static_cast<std::size_t>(data-base);
        // A claim swallowed as IMAGE/PACKED data cannot be borrowed by a later
        // tag, even if the original bytes are byte-identical there.
        while(!remaining.empty() && remaining.front().at<offset)remaining=remaining.subspan(1);
        if(remaining.empty() || remaining.front().at!=offset)return;
        const auto &c=remaining.front();remaining=remaining.subspan(1);
        if(qwc>=hse::kQwords && hse::current(c) && load<std::uint64_t>(data)==hse::kTag &&
           load<std::uint64_t>(data+8)==hse::kRegs)claim=&c;
    }
    void packed_run(const std::uint8_t *data,std::uint32_t count,std::uint64_t regs,std::uint32_t nreg,std::uint32_t reg) {
        const auto *owned=claim;claim=nullptr;
        if(!owned || data!=base+owned->at+16 || count!=10 || regs!=hse::kRegs || nreg!=10 || reg!=0 || !hse::current(*owned)){
            GsSink::packed_run(data,count,regs,nreg,reg);
            return;
        }
        // No other GIF/GS work can interleave this full run. On the observed
        // path only, split the synchronous GS call at the two kick descriptors
        // so kick() sees the REAL endpoint (4 remains 4 if ADC skips 3).
        hse::Assembly observation(*owned);
        gs::write_packed_run(data,7,regs,nreg,0);
        for(unsigned i=7;i<10;++i){
            const auto *q=data+i*16;
            if(i&1)observation.xyz2(i/2, (load<std::uint64_t>(q+8)>>47)&1u);
            else observation.endpoint=0;
            gs::write_packed_run(q,1,regs,nreg,i);
        }
        observation.finish();
    }
};

void render_hse(const std::uint8_t *data,std::uint32_t qwc,std::span<const hse::Claim> claims) {
    HseSink sink{GsSink{3},data,claims};
    walk(g_paths[3],data,qwc,sink);
}

namespace q38 = q38_source;
struct Q38Sink : GsSink {
    const std::uint8_t *base;
    const q38::Receipt &receipt;
    bool tagged=false;

    void scene_tag(const std::uint8_t *at,std::uint32_t qwc) {
        tagged=at==base+receipt.offset && qwc>=q38::qwords && gs::g_state.count==0 && (gs::g_state.prmodecont&1u);
    }
    void packed_run(const std::uint8_t *at,std::uint32_t count,std::uint64_t regs,std::uint32_t nreg,std::uint32_t reg) {
        if (std::exchange(tagged,false) && count==6 && nreg==6 && !reg && regs==q38::regs && at==base+receipt.offset+16 && q38::current(receipt)) {
            q38::KickScope scope(receipt);
            GsSink::packed_run(at,count,regs,nreg,reg); // original unsplit call, including CLD and both XYZF2
        } else GsSink::packed_run(at,count,regs,nreg,reg);
    }
};

void render_q38(const std::uint8_t *data,std::uint32_t qwc,const q38::Receipt &r) {
    static std::uint64_t epoch=0, last=0; // render owner, no guest or scratch reads
    if (q38::current(r) && (epoch!=r.epoch || last<r.invocation)) {
        epoch=r.epoch; last=r.invocation;
        if (!g_paths[3].active && q38::exact(r,{data,std::size_t(qwc)*16})) {
            Q38Sink sink{GsSink{3},data,r};
            walk(g_paths[3],data,qwc,sink);
            return;
        }
    }
    render(3,data,qwc);
}

struct AtlasSink : GsSink {
    const std::uint8_t *base;
    std::span<const atlas_dma::Claim> remaining;

    static std::optional<at1_geometry::Draw> source_rectangle(const std::uint8_t *data,unsigned ctx,
                                                            const atlas_dma::Proof &proof) {
        if(!at1_geometry::consumer || !atlas_dma::current(proof.motion.lifetime>>32))return {};
        std::array<Reg128,2> corners;
        if(!field_camera::qmap_rect_corners(proof.source,corners))return {};
        at1_geometry::Draw d{};
        using atlas_dma::word;
        d.header={0x176u|(ctx<<9),word<std::uint64_t>(data+16),proof.rectangle_scale,
            at1_geometry::world|at1_geometry::source_plane,2,unsigned(at1_geometry::Family::qmap),{}};
        d.motion_part=proof.motion.part;d.motion_lifetime=proof.motion.lifetime;
        const auto rgba=unsigned(data[0])|(unsigned(data[4])<<8)|(unsigned(data[8])<<16)|(unsigned(data[12])<<24);
        for(unsigned i=0;i<2;++i) {
            const auto *uv=data+32+32*i,*xy=uv+16;
            const auto &p=corners[i];
            const auto depth=std::int32_t(p.w[2])<0?0u:p.w[2]&0xffffffu;
            const auto fog=word<std::uint32_t>(xy+12);
            // Compare the two authored points themselves. Insets, altered
            // material cuts and ADC keep the ordinary packet and owner.
            if(p.w[0]>65535u || p.w[1]>65535u || std::int32_t(p.w[3])<=0 ||
               p.w[0]!=word<std::uint16_t>(xy) || p.w[1]!=word<std::uint16_t>(xy+4) ||
               depth!=((word<std::uint32_t>(xy+8)>>4)&0xffffffu) || (fog&0x8000u))return {};
            d.vertices[i]={float(p.w[0])/16.f,float(p.w[1])/16.f,depth,rgba,
                float(word<std::uint16_t>(uv)&0x3fffu),float(word<std::uint16_t>(uv+4)&0x3fffu),
                1.f,(fog>>4)&255u};
        }
        return d;
    }

    unsigned native_packet(const std::uint8_t *at,std::uint32_t qwc,const Reg128 &tag) {
        const auto offset=static_cast<std::size_t>(at-base);
        while(!remaining.empty() && remaining.front().offset<offset)remaining=remaining.subspan(1);
        if(remaining.empty() || remaining.front().offset!=offset)
            return GsSink::native_packet(at,qwc,tag);
        const auto *owned=&remaining.front();
        remaining=remaining.subspan(1);
        const auto ctx=unsigned((tag.d[0]>>56)&1u);
        if(atlas_dma::rectangle(owned->proof)) {
            if(qwc<atlas_dma::rect_words || tag.d[0]!=atlas_dma::rect_tag(ctx) ||
               tag.d[1]!=atlas_dma::rect_regs(ctx))
                return GsSink::native_packet(at,qwc,tag);
            if(const auto draw=source_rectangle(at+16,ctx,owned->proof)) {
                constexpr auto family=motion_ingress::Family::qmap_sprite;
                motion_ingress::gs.hit(family,motion_ingress::Step::stock);
                motion_ingress::gs.hit(family,motion_ingress::Step::marked);
                motion_ingress::gs.hit(family,motion_ingress::Step::decoded);
                hud.clear();
                gs::write_atlas_rectangle(at+16,ctx,*draw);
                return atlas_dma::rect_words;
            }
            return GsSink::native_packet(at,qwc,tag);
        }
        if(qwc<atlas_dma::quad_words || tag.d[0]!=atlas_dma::quad_tag(ctx) || tag.d[1]!=atlas_dma::quad_regs(ctx))
            return GsSink::native_packet(at,qwc,tag);
        // This is the actual tag boundary, not merely an offset in DMA
        // memory. walk already applied PRE and reset Q and the HUD tracker.
        // The sealed payload now belongs to the ordered quad command.
        constexpr auto family=motion_ingress::Family::qmap_quad;
        motion_ingress::gs.hit(family,motion_ingress::Step::stock);
        const auto *data=at+16;
        const auto &proof=owned->proof;
        if(proof.motion.part) {
            motion_ingress::gs.hit(family,motion_ingress::Step::marked);
            if(atlas_dma::current(proof.motion.lifetime>>32))motion_ingress::gs.hit(family,motion_ingress::Step::decoded);
        }
        gs::write_atlas_quad(data,ctx,proof);
        return atlas_dma::quad_words;
    }
};

void scan(Path &p, const std::uint8_t *data, std::uint32_t qwc) {
    // One low bit per A+D descriptor, including the sixteenth lane
    // when the tag encoded NREG as zero.
    const auto address_slots=[](std::uint64_t regs,unsigned nreg) {
        const auto x=regs ^ 0xeeeeeeeeeeeeeeeeull;
        const auto match=~(x | (x >> 1) | (x >> 2) | (x >> 3)) & 0x1111111111111111ull;
        return match & (UINT64_MAX >> (64 - nreg * 4));
    };
    const auto scan_address=[](const std::uint8_t *at) {
        const auto reg=at[8];
        if (!((reg >= 0x50 && reg <= 0x53) || (reg >= 0x60 && reg <= 0x62))) return;
        std::uint64_t value;
        std::memcpy(&value,at,8);
        if (reg >= 0x60) gs::signal(reg,value);
        else gs::note_transfer(reg,value);
    };
    std::uint32_t i = 0;
    while (i < qwc) {
        Reg128 q;
        if (!p.active) {
            std::memcpy(&q, data + static_cast<std::size_t>(i) * 16, 16);
            p.nloop = static_cast<std::uint32_t>(q.d[0]) & 0x7FFFu;
            p.flg = static_cast<std::uint32_t>(q.d[0] >> 58) & 3u;
            p.nreg = static_cast<std::uint32_t>(q.d[0] >> 60) & 0xFu;
            if (!p.nreg) p.nreg = 16;
            p.regs = q.d[1];
            p.loop = 0;
            p.reg = 0;
            p.address_data = p.flg == 0 && address_slots(p.regs, p.nreg);
            p.active = p.nloop != 0;
            ++i;
            continue;
        }
        if (p.flg == 0 && p.address_data) {
            const auto slots = address_slots(p.regs, p.nreg);
            if (std::has_single_bit(slots)) {
                // For a single address lane every other descriptor has no
                // synchronous effect. Skip straight to that lane once per
                // row, then advance the serialized cursor in one step.
                const auto left = (p.nloop - p.loop) * p.nreg - p.reg;
                const auto take = std::min(left, qwc - i);
                const unsigned lane = std::countr_zero(slots) / 4;
                const auto first = (lane >= p.reg ? lane : lane + p.nreg) - p.reg;
                for (auto n = first; n < take; n += p.nreg)
                    scan_address(data + static_cast<std::size_t>(i + n) * 16);
                const auto done = p.reg + take;
                p.loop += done / p.nreg;
                p.reg = done % p.nreg;
                p.active = take != left;
                i += take;
                continue;
            }
            for (; i < qwc && p.active; ++i) {
                if ((slots >> (p.reg * 4)) & 1u)
                    scan_address(data + static_cast<std::size_t>(i) * 16);
                if (++p.reg >= p.nreg) {
                    p.reg = 0;
                    if (++p.loop >= p.nloop) p.active = false;
                }
            }
            continue;
        }
        const std::uint64_t done = static_cast<std::uint64_t>(p.loop) * p.nreg + p.reg;
        const std::uint64_t left = static_cast<std::uint64_t>(p.nloop) * p.nreg - done;
        std::uint64_t take, used;
        if (p.flg == 0) {
            take = used = std::min<std::uint64_t>(left, qwc - i);
        } else if (p.flg == 1) {
            take = std::min<std::uint64_t>((left + 1) / 2, qwc - i);
            used = std::min<std::uint64_t>(take * 2, left);
        } else {
            take = std::min<std::uint64_t>(p.nloop - p.loop, qwc - i);
            p.loop += static_cast<std::uint32_t>(take);
            if (p.loop >= p.nloop) p.active = false;
            i += static_cast<std::uint32_t>(take);
            continue;
        }
        p.loop = static_cast<std::uint32_t>((done + used) / p.nreg);
        p.reg = static_cast<std::uint32_t>((done + used) % p.nreg);
        if (used == left) p.active = false;
        i += static_cast<std::uint32_t>(take);
    }
}

Path g_scan[4];

// PATH3 under VIF1's MSKPATH3: while the mask is up a real GIF leaves channel 2's data
// waiting, and a mask that comes up while a packet is under way stops PATH3 at the packet's
// end (the tag with EOP). Games stream textures through a few slots of GS memory this way:
// the VIF1 list drops the mask and raises it again right away before each draw that needs
// the next texture, which lets exactly one packet through, and leaves it down at the end of
// the list, which lets the rest through. Channel 2 finishes at once here, so its data is
// held until then, in the thread that runs VIF1 for real so that it reaches the GS in order
// with VIF1's own.
struct Held {
    bool masked = false, mid_packet = false, flowing = false;
    std::uint64_t left = 0;
    bool eop = false;
    std::vector<std::uint8_t> data;
    std::array<hse::Claim,hse::kMaxClaims> claims;
    unsigned claim_count=0;

    auto ranges() {return std::span(claims).first(claim_count);}
    void retire_prefix(std::size_t bytes) {
        const auto prior=ranges();
        claim_count=static_cast<unsigned>(std::remove_if(prior.begin(),prior.end(),[&](const auto &c){
            return c.at<bytes || !hse::current(c);
        })-prior.begin());
        for(auto &c:ranges())c.at-=static_cast<std::uint32_t>(bytes);
    }
} g_held;

bool hold_here() { return !gs::queue::vu_active() || gs::queue::role() == gs::queue::Role::Vu; }

void out(int path, const std::uint8_t *data, std::uint32_t qwc) {
    if (!qwc) return;
    if (!gs::queue::active()) {
        render(path, data, qwc);
        return;
    }
    if (gs::queue::role() != gs::queue::Role::Vu) scan(g_scan[path], data, qwc);
    gs::queue::post(gs::queue::kGif, static_cast<std::uint32_t>(path), qwc, data, qwc * 16);
}

[[gnu::noinline]] void out_range(const std::uint8_t *data,std::uint32_t qwc,std::size_t begin,
                                std::span<const hse::Claim> claims) {
    std::array<hse::Claim,hse::kMaxClaims> local;
    unsigned count=0;
    const auto bytes=std::size_t(qwc)*16;
    for(auto c:claims)if(hse::contains(c,begin,bytes) && hse::current(c)){
        c.at-=static_cast<std::uint32_t>(begin);
        if(count==local.size()){out(3,data,qwc);return;}
        local[count++]=c;
    }
    if(!count || bytes>UINT32_MAX){out(3,data,qwc);return;}
    if(!gs::queue::active()){render_hse(data,qwc,std::span(local).first(count));return;}
    if(gs::queue::role()!=gs::queue::Role::Vu)scan(g_scan[3],data,qwc);
    gs::queue::outbox().post_with_trailer(gs::queue::kGif,3,qwc,data,static_cast<std::uint32_t>(bytes),
                                         local.data(),count*sizeof(hse::Claim));
}

// Same bounded trailer primitive as out_range, with a different tag contract.
// A delayed/held PATH3 segment never carries a Q38 receipt.
void out_q38(const std::uint8_t *data,std::uint32_t qwc,const q38::Receipt &r) {
    if (!q38::exact(r,{data,std::size_t(qwc)*16})) {out(3,data,qwc);return;}
    if (!gs::queue::active()) {render_q38(data,qwc,r);return;}
    if (gs::queue::role()!=gs::queue::Role::Vu) scan(g_scan[3],data,qwc);
    gs::queue::outbox().post_with_trailer(gs::queue::kGif,3,qwc,data,qwc*16,&r,sizeof r);
}

// How many of these qwords belong to the packet under way; mid_packet is left set when
// the packet goes on past them.
std::uint32_t packet_length(const std::uint8_t *data, std::uint32_t qwc) {
    Held &h = g_held;
    std::uint32_t i = 0;
    while (i < qwc) {
        if (!h.left) {
            std::uint64_t tag;
            std::memcpy(&tag, data + static_cast<std::size_t>(i) * 16, 8);
            const std::uint64_t nloop = tag & 0x7FFFu, flg = (tag >> 58) & 3u;
            std::uint64_t nreg = (tag >> 60) & 0xFu;
            if (!nreg) nreg = 16;
            h.eop = (tag >> 15) & 1u;
            h.left = flg == 0 ? nloop * nreg : flg == 1 ? (nloop * nreg + 1) / 2 : nloop;
            h.mid_packet = true;
            ++i;
        } else {
            const std::uint32_t take = static_cast<std::uint32_t>(std::min<std::uint64_t>(h.left, qwc - i));
            h.left -= take;
            i += take;
        }
        if (!h.left && h.eop) {
            h.mid_packet = false;
            return i;
        }
    }
    return qwc;
}

// Lets held data out while PATH3 may run; with only_one, just the next packet.
void release(bool only_one) {
    Held &h = g_held;
    std::size_t done = 0;
    const std::uint32_t total = static_cast<std::uint32_t>(h.data.size() / 16);
    while (done < total && (!h.masked || h.mid_packet)) {
        const std::uint8_t *at = h.data.data() + done * 16;
        const std::uint32_t n = packet_length(at, static_cast<std::uint32_t>(total - done));
        if(!h.claim_count)out(3,at,n);else out_range(at,n,done*16,h.ranges());
        done += n;
        if (only_one && !h.mid_packet) break;
    }
    const auto consumed=done*16;
    // Entirely emitted or split claims are terminal; a later equal tag
    // cannot inherit them. Still-held ranges keep their original DMA key.
    if(h.claim_count)h.retire_prefix(consumed);
    h.data.erase(h.data.begin(), h.data.begin() + static_cast<std::ptrdiff_t>(consumed));
}

}

bool native_ui_transfer_ready() {
    return !g_held.masked && !g_held.mid_packet && !g_held.left && !g_held.flowing && g_held.data.empty();
}
bool authored_path3_boundary() {
    return gs::queue::role()==gs::queue::Role::Emulation &&
           (hold_here() ? native_ui_transfer_ready() : !g_scan[3].active);
}
bool native_ui_render_ready() {
    for (int path = 1; path < 4; ++path) if (g_paths[path].active) return false;
    return true;
}

void drop_held() {
    const bool masked = g_held.masked;
    g_held = Held{};
    g_held.masked = masked;
}

void reset_scan() { for (Path &p : g_scan) p = Path{}; }

void reset() {
    // On the producer side, before the ordered GIF reset is posted. A second
    // epoch bump in render_reset would wrongly cancel packets posted after it.
    at1_scene_capture::reset_battle_hse();
    q38::invalidate();
    atlas_dma::reset_epoch();
    at1::native_ui::packet_consumer::invalidate();
    g_stat = 0;
    if (hold_here()) drop_held();
    if (gs::queue::active()) {
        for (Path &p : g_scan) p = Path{};
        gs::queue::post(gs::queue::kGifReset, 0, 0, nullptr, 0);
        return;
    }
    render_reset();
}

void render_reset() {
    at1::native_ui::packet_consumer::invalidate();
    for (Path &p : g_paths) p = Path{};
    for(auto &geometry:g_native_geometry)geometry.reset();
}

void render(int path, const std::uint8_t *data, std::uint32_t qwc) {
    if (path & kEndPacket) [[unlikely]] {
        path &= 3;
        note(g_runaway[path], path, 0, 0, qwc);  // qwc carries the kick address here
        g_paths[path].active = false;
        g_native_geometry[path].reset();
        return;
    }

    GsSink sink{path};
    walk(g_paths[path], data, qwc, sink);
}

// The metadata message never enters Held: a masked/incomplete stream downgrades
// to the exact original bytes through the original transfer owner.
static void post_native(const at1::native_packets::Message &message, std::span<const std::uint8_t> wire) {
    if (!wire.empty()) {
        gs::queue::post(gs::queue::kGifNative, 3, message.qwc, wire.data(), wire.size());
        return;
    }
    at1::native_packets::WireBuffer storage;
    const auto encoded=at1::native_packets::encode(message,storage);
    gs::queue::post(gs::queue::kGifNative, 3, message.qwc, encoded.data(), encoded.size());
}
static void transfer_native_impl(const at1::native_packets::Message &message, std::span<const std::uint8_t> wire) {
    if (!at1::native_packets::valid_message(message)) {
        at1::native_packets::drop_message(message);
        if(message.qwc<=at1::native_packets::kBankBytes/16) transfer(3,message.packet.data(),message.qwc);
        return;
    }
    if (!hold_here()) {
        // Match out(): the EE owns signal/path scanning before the VU queue.
        scan(g_scan[3], message.packet.data(), message.qwc);
        post_native(message,wire);
        return;
    }
    if (!native_ui_transfer_ready()) {
        at1::native_packets::drop_message(message);
        transfer(3, message.packet.data(), message.qwc);
        return;
    }
    // Same PATH3 hold accounting as transfer(), on the actual hold owner only.
    // A complete DMA batch can end inside its final GIF tag. Preserve that
    // remainder so a later mask cannot overtake the packet continuation.
    std::uint32_t done=0;
    while(done<message.qwc) done+=packet_length(message.packet.data()+std::size_t(done)*16,message.qwc-done);
    if (!gs::queue::active()) { render_native(message); return; }
    if (gs::queue::role() != gs::queue::Role::Vu) scan(g_scan[3], message.packet.data(), message.qwc);
    post_native(message,wire);
}
void transfer_native(const at1::native_packets::Message &message) {
    transfer_native_impl(message,{});
}
void transfer_native_queued(const std::uint8_t *payload,std::uint32_t qwc,std::uint32_t bytes) {
    const std::span<const std::uint8_t> wire(payload,bytes);
    at1::native_packets::Message message;
    if (at1::native_packets::decode(qwc,wire,message)) transfer_native_impl(message,wire);
    else if (!at1::native_packets::original_bytes(qwc,wire).empty()) transfer(3,payload,qwc);
}
// Separate diagnostic envelope, never held or reconstructed. Unsupported
// ownership falls back to the unchanged ordinary GIF bytes.
void transfer_scene(const at1_scene_provenance::Message &m) {
    if(!at1_scene_provenance::valid_message(m)) {if(m.qwc<=512)transfer(3,m.stream.data(),m.qwc);return;}
    if(!hold_here()) {
        scan(g_scan[3],m.stream.data(),m.qwc);
        gs::queue::post(gs::queue::kGifScene,3,m.qwc,&m,sizeof m);return;
    }
    if(!native_ui_transfer_ready()){transfer(3,m.stream.data(),m.qwc);return;}
    std::uint32_t done=0;while(done<m.qwc)done+=packet_length(m.stream.data()+std::size_t(done)*16,m.qwc-done);
    if(!gs::queue::active()){render_scene(m);return;}
    if(gs::queue::role()!=gs::queue::Role::Vu)scan(g_scan[3],m.stream.data(),m.qwc);
    gs::queue::post(gs::queue::kGifScene,3,m.qwc,&m,sizeof m);
}
void render_scene(const at1_scene_provenance::Message &m) {
    if(!at1_scene_provenance::valid_message(m)||!native_ui_render_ready()||!at1_scene_provenance::render_begin(m)) {
        if(m.qwc<=512)render(3,m.stream.data(),m.qwc);
        return;
    }
    GsSink sink{3};sink.scene=&m;walk(g_paths[3],m.stream.data(),m.qwc,sink);
}
static void atlas_account_held(const std::uint8_t *data,std::uint32_t qwc) {
    std::uint32_t done=0;
    while(done<qwc)done+=packet_length(data+std::size_t(done)*16,qwc-done);
}
void transfer_atlas(const atlas_dma::Message &m) {
    if(!atlas_dma::valid_stream(m))return;
    const auto *data=m.stream.data();
    const bool hold=hold_here();
    if(!atlas_dma::current(m.epoch) || !atlas_dma::valid(m) || (hold&&!native_ui_transfer_ready())) {
        transfer(3,data,m.qwc);return;
    }
    if(hold && !gs::queue::active()) {
        atlas_account_held(data,m.qwc);
        render_atlas(m);
        return;
    }
    // The ring copies the original bytes, trailer header and claim records
    // directly from their owners before publishing a single PATH3 item.
    const atlas_dma::WireHeader header{m.epoch,m.count,0};
    const auto claim_bytes=m.count*sizeof(atlas_dma::Claim);
    if(hold)atlas_account_held(data,m.qwc);
    if(gs::queue::role()!=gs::queue::Role::Vu)scan(g_scan[3],data,m.qwc);
    gs::queue::outbox().post_with_trailer(gs::queue::kGifAtlas,3,m.qwc,data,m.qwc*16,
                                             &header,sizeof(header),m.claims.data(),claim_bytes);
}
void forward_atlas_from_vu(const std::uint8_t *payload,std::uint32_t qwc,std::uint32_t bytes) {
    const std::span<const std::uint8_t> wire(payload,bytes);
    if(atlas_dma::original_bytes(qwc,wire).empty())return;
    // This entry is the VU inbox, not an alternate producer of claims.
    // Only the render queue decodes semantics; malformed framing or held
    // PATH3 uses the existing ordinary stream once.
    const auto view=atlas_dma::view_wire(qwc,wire);
    if(native_ui_transfer_ready() && atlas_dma::current(view.header.epoch)) {
        atlas_account_held(payload,qwc);
        gs::queue::post(gs::queue::kGifAtlas,3,qwc,payload,bytes);
        return;
    }
    transfer(3,payload,qwc);
}
static void render_validated_atlas(const atlas_dma::Message &m) {
    AtlasSink sink{GsSink{3},m.stream.data(),std::span(m.claims).first(m.count)};
    walk(g_paths[3],m.stream.data(),m.qwc,sink);
}
void render_atlas(const atlas_dma::Message &m) {
    if(!atlas_dma::valid_stream(m))return;
    if(!atlas_dma::current(m.epoch) || !atlas_dma::valid(m) || !native_ui_render_ready()) {
        render(3,m.stream.data(),m.qwc);return;
    }
    render_validated_atlas(m);
}
void render_atlas_queued(const std::uint8_t *payload,std::uint32_t qwc,std::uint32_t bytes) {
    const std::span<const std::uint8_t> wire(payload,bytes);
    atlas_dma::Message m;
    if(!native_ui_render_ready() || !atlas_dma::decode(qwc,wire,m)) {
        if(!atlas_dma::original_bytes(qwc,wire).empty())render(3,payload,qwc);
        return;
    }
    render_validated_atlas(m);
}
bool native_packet_render_ready(bool sprite) {
    const auto &p=g_paths[3];
    if(g_paths[1].active || g_paths[2].active || !p.active || p.flg!=1 || p.loop || p.reg)return false;
    return sprite ? p.nloop>0 && p.nreg==4 && p.regs==0x5510ull :
        p.nloop==1 && p.nreg==8 && p.regs==at1::native_packets::caption_regs;
}
void render_native(const at1::native_packets::Message &message) {
    if (!at1::native_packets::valid_message(message)) {
        at1::native_packets::drop_message(message);
        if(message.qwc<=at1::native_packets::kBankBytes/16) render(3,message.packet.data(),message.qwc);
        return;
    }

    GsSink sink{3,message.packet.data(),std::span(message.claims).first(message.claim_count)};
    if(native_ui_render_ready() && at1::hud_packets::accept(message.hud,message.qwc*16))
        sink.hud=at1::hud_packets::Walker(message.packet.data(),message.hud);
    walk(g_paths[3],message.packet.data(),message.qwc,sink);
    // Refusal, incomplete predecessor or malformed identity is also terminal.
    at1::native_packets::drop_message(message);
}
void render_native_queued(const std::uint8_t *payload,std::uint32_t qwc,std::uint32_t bytes) {
    const std::span<const std::uint8_t> wire(payload,bytes);
    at1::native_packets::Message message;
    if (at1::native_packets::decode(qwc,wire,message)) render_native(message);
    else if (!at1::native_packets::original_bytes(qwc,wire).empty()) render(3,payload,qwc);
}

// VU1's GIF reads a kicked packet round the data memory until a tag with EOP has had all its data, and the next XGKICK waits for
// that and then starts with a tag of its own (EE manual, PATH1). vu::xgkick sends at most one pass over the memory and stops before a
// tag whose data is more than the memory holds; when the packet has not ended by then (only a tag that is not one, such as vertex
// data, does that) this ends it, in order with the data, so the next kick is read as a new packet instead of as more of this one. Without it one bad tag with a large NLOOP swallowed the
// packets of many kicks after it and sprayed them over random GS registers.
void end_runaway_kick(std::uint32_t address) {
    if (!gs::queue::active()) {
        render(1 | kEndPacket, nullptr, address);
        return;
    }
    if (gs::queue::role() != gs::queue::Role::Vu) g_scan[1].active = false;
    gs::queue::post(gs::queue::kGif, static_cast<std::uint32_t>(1 | kEndPacket), address, nullptr, 0);
}

static void release_before_transfer(Held &h) {
    // Once the mask is down, whatever is still held goes ahead of anything new.
    if (h.flowing && !h.masked) {
        h.flowing = false;
        release(false);
    }
}

bool transfer_wrapped_path1(const std::uint8_t *head, std::uint32_t head_qwc,
                            const std::uint8_t *tail, std::uint32_t tail_qwc) {
    // The queue assembles this into one owned message; a synchronous
    // renderer still needs the caller's contiguous buffer.
    if (!gs::queue::active() || !head || !tail || !head_qwc || !tail_qwc ||
        std::uint64_t(head_qwc) + tail_qwc > 1024)
        return false;
    auto &out = gs::queue::outbox();
    if (!out.active()) return false;
    if (hold_here()) release_before_transfer(g_held);
    if (gs::queue::role() != gs::queue::Role::Vu) {
        // The scanner retains incomplete tags between spans. Keep GS
        // SIGNAL/FINISH/transfer writes on the same thread and before post.
        scan(g_scan[1], head, head_qwc);
        scan(g_scan[1], tail, tail_qwc);
    }
    // With an active outbox and valid nonempty bounded ranges post_split
    // cannot refuse; the scan and held packet release must run only once.
    return out.post_split(gs::queue::kGif, 1, head_qwc + tail_qwc,
                          head, head_qwc * 16, tail, tail_qwc * 16);
}

static void transfer_impl(int path,const std::uint8_t *data,std::uint32_t qwc,std::span<const hse::Claim> claims,
                          const q38::Receipt *fringe=nullptr) {
    if (path & kEndPacket) [[unlikely]] {  // the message above, should it come through the vector thread's queue
        end_runaway_kick(qwc);
        return;
    }
    Held &h = g_held;
    if (!hold_here()) {
        if(fringe)out_q38(data,qwc,*fringe);else if(claims.empty())out(path,data,qwc);else out_range(data,qwc,0,claims);
        return;
    }
    if (h.masked || h.mid_packet || h.left || h.flowing || !h.data.empty()) fringe=nullptr;
    release_before_transfer(h);
    if (path != 3) {
        out(path, data, qwc);
        return;
    }
    std::uint32_t done=0;
    if (h.data.empty() && (!h.masked || h.mid_packet)) {
        while (done < qwc && (!h.masked || h.mid_packet)) done += packet_length(data + static_cast<std::size_t>(done) * 16, qwc - done);
        if(fringe && done==qwc && !h.mid_packet)out_q38(data,done,*fringe);
        else if(claims.empty())out(3,data,done);else out_range(data,done,0,claims);
        data += static_cast<std::size_t>(done) * 16;
        qwc -= done;
    }
    if(!claims.empty() && qwc){
        if(h.claim_count)h.retire_prefix(0);
        const auto begin=std::size_t(done)*16, size=std::size_t(qwc)*16;
        for(auto c:claims)if(hse::contains(c,begin,size) && hse::current(c)){
            if(h.claim_count==h.claims.size())break;
            const auto local=std::uint64_t(h.data.size())+(c.at-begin);
            if(local>UINT32_MAX)break;
            c.at=static_cast<std::uint32_t>(local);h.claims[h.claim_count++]=c;
        }
    }
    h.data.insert(h.data.end(), data, data + static_cast<std::size_t>(qwc) * 16);
}

#ifdef AT1_SCENE_GEOMETRY_DIAG
namespace geo=at1_scene_geometry::diagnostic;
namespace geo_scene=gs::authored_scene;

// Certify whole tags and the exact marker frontier. No command semantics
// are used to build the native geometry; this is only ordered delivery.
bool geometry_whole(const std::uint8_t *data,unsigned qwc,const geo::Trailer &m) noexcept {
    if (!qwc || qwc>512 || m.magic!=geo::Trailer{}.magic || m.reserved ||
        !m.ticket.serial || !m.scene || !m.layout ||
        (m.offset&15u) || (m.bytes&15u) || std::uint64_t(m.offset)+m.bytes>16*qwc) return false;
    bool matched=false,eop=false;
    for (unsigned at=0;at<qwc;) {
        std::uint64_t tag{};
        std::memcpy(&tag,data+16*at,8);
        const unsigned loops=tag&0x7fff, fmt=(tag>>58)&3, nr=tag>>60;
        const unsigned packed=loops*(nr?nr:16);
        const unsigned count=1+(fmt==0?packed:fmt==1?(packed+1)/2:loops);
        if (count>qwc-at) return false;
        if (16*at==m.offset) {
            const auto fan=std::span(data+16*at,16*count);
            matched=fan.size()==m.bytes && m.expected_exec==loops-2 && at1_scene_geometry::no_kick_registers(fan).has_value();
        }
        eop=tag&0x8000;
        at+=count;
    }
    return matched && eop;
}
void geometry_out(const std::uint8_t *data,std::uint32_t qwc,const geo::Trailer &m) {
    if (gs::queue::role()==gs::queue::Role::Emulation) scan(g_scan[3],data,qwc);
    gs::queue::outbox().post_with_trailer(gs::queue::kGif,3,qwc,data,16*qwc,&m,sizeof m);
}
std::optional<geo::Trailer> geometry_trailer(int path,const std::uint8_t *data,
                                             unsigned qwc,unsigned bytes) noexcept {
    if (path!=3 || !qwc || qwc>512 || bytes!=16*qwc+sizeof(geo::Trailer)) return {};
    geo::Trailer m;
    std::memcpy(&m,data+16*qwc,sizeof m);
    return m.magic==geo::Trailer{}.magic ? std::optional(m) : std::nullopt;
}
void geometry_render(const std::uint8_t *data,std::uint32_t qwc,const geo::Trailer &m) {
    const auto stamp=geo_scene::source_stamp(gs::geometry_source());
    const bool exact=geometry_whole(data,qwc,m) && native_ui_render_ready() &&
        stamp==geo_scene::transport::Stamp{m.scene,m.layout};
    const char *reason=exact?"ticket-refused":"order-or-source";
    std::uint64_t target=0, exec=0;
    if (exact) {
        render(3,data,m.offset/16);
        const bool frontier=!g_paths[3].active && (gs::g_state.prim&7)==5 && gs::g_state.count==0;
        (void)geo_scene::commands.consume(m.ticket,frontier?stamp:geo_scene::transport::Stamp{},[&](const auto &work) {
            reason=gs::gpu::hw::draw_geometry_diagnostic(work.group,m.scene,m.layout,target);
        });
        if (!frontier) reason="not-fan-frontier";
        const auto before=gs::primitives_drawn();
        render(3,data+m.offset,m.bytes/16);
        exec=gs::primitives_drawn()-before;
        const auto end=m.offset+m.bytes;
        render(3,data+end,qwc-end/16);
    } else {
        (void)geo_scene::commands.consume(m.ticket,{},[](const auto &) noexcept {});
        render(3,data,qwc);
    }
    std::fprintf(stderr,"[scene-geometry] source=%llu render_source=%llu layout=%llu ticket=%llu bank=%x offset=%u bytes=%u image=%016llx generation=%llu expected_exec=%u legacy_exec=%llu counted=%u removed_exec=0 reason=%s\n",
        (unsigned long long)m.scene,(unsigned long long)stamp.scene,(unsigned long long)m.layout,
        (unsigned long long)m.ticket.serial,m.bank,m.offset,m.bytes,(unsigned long long)m.image_version,
        (unsigned long long)target,m.expected_exec,(unsigned long long)exec,unsigned(exact),reason);
}
#endif

void transfer(int path,const std::uint8_t *data,std::uint32_t qwc) {
#ifdef AT1_SCENE_GEOMETRY_DIAG
    if (path==3 && gs::queue::active() && gs::queue::role()==gs::queue::Role::Emulation &&
        geo::scratch(data,qwc) && authored_path3_boundary()) {
        if (const auto m=geo::collect(data,qwc)) {
            if (geometry_whole(data,qwc,*m)) return geometry_out(data,qwc,*m);
            geo::discard(*m);
        }
    }
#endif
    transfer_impl(path,data,qwc,{});
}
void transfer_native_capture(const std::uint8_t *data, std::uint32_t qwc,
                             const gs::at1_new_game_transition::ReadbackSlice &slice) {
    // Match the ordinary Path2 handoff; an in-progress Path3 stream must go
    // through the normal release path before any new native capture can own it.
    // MSKPATH3 is set by this very VIF1 transfer; an empty masked path
    // does not block its DIRECT. Refuse deferred work, not the mask itself.
    if (qwc!=6 || !gs::queue::active() || !hold_here() || g_held.mid_packet ||
        g_held.left || g_held.flowing || !g_held.data.empty()) {
        transfer_impl(2,data,qwc,{});
        return;
    }
    if (gs::queue::role()!=gs::queue::Role::Vu) scan(g_scan[2],data,qwc);
    gs::queue::outbox().post_with_trailer(gs::queue::kGif,2,qwc,data,qwc*16,&slice,sizeof slice);
}
void transfer_hse(const std::uint8_t *data,std::uint32_t qwc,std::span<const hse::Claim> claims) {transfer_impl(3,data,qwc,claims);}
void transfer_q38(const std::uint8_t *data,std::uint32_t qwc,const q38::Receipt &r) {transfer_impl(3,data,qwc,{},&r);}

static bool q38_trailer(int path,std::uint32_t qwc,std::uint32_t bytes) {
    static_assert(sizeof(q38::Receipt)%sizeof(hse::Claim)!=0 && std::is_trivially_copyable_v<q38::Receipt>);
    return path==3 && qwc>=q38::qwords && qwc<=q38::bank_size/16 && bytes==qwc*16+sizeof(q38::Receipt);
}

static unsigned trailer_count(int path,std::uint32_t qwc,std::uint32_t bytes) {
    const auto prefix=std::uint64_t(qwc)*16;
    if(path!=3 || bytes<=prefix)return 0;
    const auto extra=bytes-prefix;
    if(extra%sizeof(hse::Claim) || extra/sizeof(hse::Claim)>hse::kMaxClaims)return 0;
    return static_cast<unsigned>(extra/sizeof(hse::Claim));
}
std::uint32_t stream_bytes(int path,std::uint32_t qwc,std::uint32_t bytes) {
    if (gs::battle_particle_ordered::extent(path,qwc,bytes)) return qwc*16;
    if (path==2 && qwc==6 && bytes==qwc*16+sizeof(gs::at1_new_game_transition::ReadbackSlice)) return qwc*16;
#ifdef AT1_SCENE_GEOMETRY_DIAG
    if (path==3 && qwc<=512 && bytes==qwc*16+sizeof(geo::Trailer)) return qwc*16;
#endif
    return (q38_trailer(path,qwc,bytes)||trailer_count(path,qwc,bytes))?qwc*16:bytes;
}

[[gnu::noinline]] static void handle_trailer(bool vu,const std::uint8_t *data,std::uint32_t qwc,unsigned count) {
    std::array<hse::Claim,hse::kMaxClaims> local;
    const auto bytes=std::size_t(qwc)*16;
    std::memcpy(local.data(),data+bytes,count*sizeof(hse::Claim));
    auto claims=std::span<const hse::Claim>(local).first(count);
    std::size_t next=0;
    for(const auto &c:claims){
        if(!hse::valid(c) || !hse::contains(c,0,bytes) || c.at<next){claims={};break;}
        next=std::size_t(c.at)+hse::kBytes;
    }
    if(vu)transfer_hse(data,qwc,claims);
    else if(claims.empty())render(3,data,qwc);
    else render_hse(data,qwc,claims);
}
void transfer_queued(int path,const std::uint8_t *data,std::uint32_t qwc,std::uint32_t bytes) {
    namespace particle=gs::battle_particle_ordered;
    static_assert(sizeof(particle::Trailer)!=sizeof(q38::Receipt) && sizeof(particle::Trailer)%sizeof(hse::Claim)!=0);
    if (const auto m=particle::trailer(path,data,qwc,bytes)) {
        if (native_ui_transfer_ready() && gs::queue::outbox().try_post(gs::queue::kGif,3,qwc,data,bytes)) {
            // The EE carrier ends at EOP; this is the completed PATH3 hold
            // state transition that ordinary transfer_impl would make.
            g_held.eop=true;
            return;
        }
        transfer_impl(3,data,qwc,{});
        // The original may still be held. Only the terminal discard, with
        // no GIF bytes and no right to draw, goes straight to render.
        gs::queue::outbox().post(gs::queue::kGif,3,0,&*m,sizeof *m);
        return;
    }
#ifdef AT1_SCENE_GEOMETRY_DIAG
    if (const auto m=geometry_trailer(path,data,qwc,bytes)) {
        if (native_ui_transfer_ready() && geometry_whole(data,qwc,*m)) return geometry_out(data,qwc,*m);
        geo::discard(*m);
        return transfer_impl(path,data,qwc,{});
    }
#endif
    if(q38_trailer(path,qwc,bytes))transfer_q38(data,qwc,q38::word<q38::Receipt>(data+qwc*16));
    else if(const auto count=trailer_count(path,qwc,bytes))handle_trailer(true,data,qwc,count);
    else transfer(path,data,qwc);
}
void render_queued(int path,const std::uint8_t *data,std::uint32_t qwc,std::uint32_t bytes) {
    if (path==2 && qwc==6 && bytes==qwc*16+sizeof(gs::at1_new_game_transition::ReadbackSlice) &&
        native_ui_render_ready()) {
        gs::at1_new_game_transition::ReadbackSlice slice;
        std::memcpy(&slice,data+qwc*16,sizeof slice);
        return gs::at1_new_game_transition::render_capture_setup(data,qwc,slice);
    }
#ifdef AT1_SCENE_GEOMETRY_DIAG
    if (const auto m=geometry_trailer(path,data,qwc,bytes)) return geometry_render(data,qwc,*m);
#endif
    if(q38_trailer(path,qwc,bytes))render_q38(data,qwc,q38::word<q38::Receipt>(data+qwc*16));
    else if(const auto count=trailer_count(path,qwc,bytes))handle_trailer(false,data,qwc,count);
    else render(path,data,qwc);
}

void scan_signals(int path, const std::uint8_t *data, std::uint32_t qwc) { scan(g_scan[path], data, qwc); }

bool busy(int path) { return g_paths[path].active; }

void stats() {
    for (int p = 1; p < 4; ++p)
        std::fprintf(stderr, "[gif] path %d tags: packed %llu reglist %llu image %llu\n", p,
                     static_cast<unsigned long long>(g_tags[p][0]), static_cast<unsigned long long>(g_tags[p][1]),
                     static_cast<unsigned long long>(g_tags[p][2] + g_tags[p][3]));
    for (int p = 1; p < 4; ++p) {
        if (const Odd &o = g_missing[p]; o.count)
            std::fprintf(stderr, "[gif] path %d: %llu writes to GS registers that do not exist (the first about frame %u): the GIF read something that is not a packet\n",
                         p, static_cast<unsigned long long>(o.count), o.frame);
        if (const Odd &o = g_runaway[p]; o.count)
            std::fprintf(stderr, "[gif] path %d: %llu XGKICK packets did not end within VU1's data memory (the first about frame %u); each was cut there\n",
                         p, static_cast<unsigned long long>(o.count), o.frame);
    }
    vu::runaway_summary();
}

std::uint32_t read(std::uint32_t a) {
    // While PATH3 is masked a real GIF holds the stalled channel 2 transfer in its FIFO, and
    // games wait for FQC to read non-zero before they touch the GS; channel 2 finishes at
    // once here, so report the FIFO full for as long as the mask is up.
    if ((a & 0xF0u) == 0x20u) return g_stat | ((g_stat & 2u) ? 16u << 24 : 0u);
    return 0;
}

void write(std::uint32_t a, std::uint32_t v) {
    if ((a & 0xF0u) == 0x00u && (v & 1u)) reset();
    if ((a & 0xF0u) == 0x10u) g_stat = (g_stat & ~1u) | (v & 1u);
}

void vif1_idle() {
    if (!hold_here()) {
        gs::queue::vu().post(gs::queue::kPath3Idle, 0, 0, nullptr, 0);
        return;
    }
    vif::flush(1);
    Held &h = g_held;
    h.flowing = false;
    if (!h.masked) release(false);
}

void set_path3_masked(bool masked) {
    if (gs::queue::role() != gs::queue::Role::Vu) g_stat = (g_stat & ~2u) | (masked ? 2u : 0u);
    static const bool trace = std::getenv("PS2_TRACE_PATH3") != nullptr;
    if (trace) std::fprintf(stderr, "[gif] path3 %s\n", masked ? "masked" : "unmasked");
    if (!hold_here()) return;
    Held &h = g_held;
    const bool was = h.masked;
    h.masked = masked;
    // The packet that starts as the mask drops gets through even if the mask goes straight
    // back up; the rest waits for more GIF traffic or for VIF1 to go idle with it still down.
    if (was && !masked && !h.data.empty()) {
        release(true);
        h.flowing = !h.data.empty();
    }
}

}

namespace ps2::gif {

void state(ps2::state::Stream &s) {
    q38::invalidate();
    // Host-side claims must never survive either side of a save/load boundary.
    // This does not change the existing serialized state format.
    at1::native_ui::packet_consumer::invalidate();
    s.tag("gif");
    s.pod(g_paths);
    s.pod(g_stat);
    s.pod(g_tags);
    s.pod(g_scan);
    // Previous state versions never carried typed geometry. A fragmented
    // render command owns only its received bytes; no pointers or render
    // objects are saved and completed commands are never replayed.
    for(unsigned path=0;path<4;++path){
        auto &geometry=g_native_geometry[path];
        if(s.loading())geometry.reset();
        if(s.version()<14)continue;
        s.pod(geometry.total);s.pod(geometry.next);
        const auto &p=g_paths[path];
        if(geometry.total){
            if(path!=3 || !p.active || p.flg!=0 || p.nreg!=1 || p.reg || !p.eop ||
               p.regs!=at1_geometry::tag_regs || p.nloop!=geometry.total ||
               p.loop!=geometry.next || geometry.total>at1_geometry::max_payload ||
               geometry.total<5 || geometry.next>=geometry.total)
                throw std::runtime_error("invalid native geometry continuation in state");
            s.bytes(geometry.bytes.data(),geometry.next*16);
        } else if(geometry.next)throw std::runtime_error("invalid empty native geometry continuation");
    }
}

}

namespace ps2::gs::battle_particle_ordered {
void apply_committed_state(const std::uint8_t *data,unsigned qwc) {
    // The producer sealed complete one-row EOP packets; render() admitted the
    // replacement at an idle Path3 frontier. No generic carrier or rebatching.
    auto &p = gif::g_paths[3];
    gif::GsSink sink{3};
    constexpr unsigned nreg = primitive_qwc - 1;
    static_assert(nreg == 10 && registers == 0xffffff4343434316ULL);
    const Reg128 tag{{header,registers}};
    for (unsigned i = 0; i < qwc; i += primitive_qwc) {
        p.nloop = 1; p.eop = true; p.flg = 0; p.nreg = nreg; p.regs = registers;
        p.loop = 0; p.reg = 0;
        sink.tag(p,tag); // PRE, Q, diagnostic tag and geometry lifetime
        p.active = true;
        const auto *packet = data + 16*i;
        const auto put = [&](unsigned index,unsigned reg) {
            Reg128 q;
            std::memcpy(&q,packet+16*index,16);
            // The typed draw already owns raster. Retain XYZF2 and its
            // ordinary ADC-suppressed FIFO/fog updates, not a second kick.
            if (reg == 4) q.d[1] |= 1ull << 47;
            write_packed(reg,q);
        };
        put(1,6); // TEX0/CLD
        put(2,1); // RGBAQ
        for (unsigned j = 3; j <= 9; j += 2) {
            put(j,3); // UV
            put(j+1,4);
        }
        p.loop = 1;
        p.active = false;
    }
}

bool offer(transport::Stamp stamp,::at1::effect_author::Group &&group,
           std::span<const std::uint8_t> original) {
    if (!queue::active() || !gif::authored_path3_boundary() || gif::g_scan[3].active ||
        original.empty() || original.size()>bank_qwc*16 || original.size()%(16*primitive_qwc)) return false;
    const auto qwc=static_cast<unsigned>(original.size()/16);
    // Authenticate the exact EOP shape at the transport boundary. These
    // tags contain no A+D, so scanning after a successful try_post merely
    // updates the EE's private parser state (no MMIO signal side effects).
    for (unsigned i=0;i<qwc;i+=primitive_qwc) {
        Reg128 q;
        std::memcpy(&q,original.data()+16*i,16);
        if (q.d[0]!=header || q.d[1]!=registers) return false;
    }
    if (pending.try_publish(stamp,std::move(group),[&](auto ticket) noexcept {
        const Trailer m{ticket};
        return queue::outbox().try_post_split(queue::kGif,3,qwc,
                                             original.data(),qwc*16,&m,sizeof m);
    })!=transport::Publish::queued) return false;
    // No authenticated register here is A+D. Every row seals the same
    // idle scan cursor; retire once, without interpreting a GIF stream.
    // Keep the scanner's unused EOP field; the transfer owner tracks EOP.
    gif::g_scan[3] = {.nloop=1, .loop=1, .nreg=primitive_qwc-1,
                     .regs=registers, .eop=gif::g_scan[3].eop};
    if (!queue::vu_active()) gif::g_held.eop=true;
    return true;
}
}

