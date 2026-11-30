#include "at1_new_game_transition.hpp"
#include "at1_title_backdrop.hpp"
#include "at1_fmv_hooks.hpp"
#include "gif.hpp"
#include "at1_deferred_enter.hpp"
#include "at1_tim2_transfer.hpp"
#include <stdexcept>
#include "at1_q38_source.hpp"
#include "at1_scene_fade.hpp"
#include "at1_encounter_hud_qa.hpp"
#include "at1_encounter_hud_carry.hpp"

#include "gs.hpp"
#include "queue.hpp"
#include "../vif.hpp"
#include "../vu_micro.hpp"

#include "ps2/state.hpp"
#include "ps2/at1_motion_ingress.hpp"
#include "at1_native_ui.hpp"
#include "at1_scene_capture.hpp"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <variant>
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
namespace fade = gs::scene_fade;

struct GsSink {
    int path;
    const std::uint8_t *native_batch = nullptr;
    std::span<const at1::native_packets::Claim> native_claims{};
    at1::hud_packets::Walker hud{};
    const at1_scene_provenance::Message *scene=nullptr;
    const at1_scene_provenance::Claim *scene_claim=nullptr;
    const std::uint8_t *fade_at=nullptr;
    void scene_tag(const std::uint8_t *data,std::uint32_t remaining) {
        scene_claim=nullptr;if(!scene||remaining<7)return;
        for(unsigned i=0;i<scene->count;++i)if(data==scene->stream.data()+scene->claims[i].offset){scene_claim=&scene->claims[i];return;}
    }
    unsigned native_packet(const std::uint8_t *data,std::uint32_t remaining,const Reg128 &tag) {
        if (fade_at==data && remaining>=fade::qwords && fade::exact({data,std::size_t(remaining)*16}) &&
            fade::render()) return fade::qwords;
        hud.begin_tag(data,remaining,tag.d[0],tag.d[1]);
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
        if (native_batch && regs==at1::hse_sprite::regs && count==6 && nreg==6 && !reg) {
            for (const auto &claim:native_claims) {
                if (claim.qwc!=at1::hse_sprite::qwords || data!=native_batch+claim.offset+16) continue;
                const auto sprite=at1::native_packets::take_hse(claim.token,{data-16,at1::hse_sprite::bytes});
                if (sprite && gs::consume_hse_sprite(*sprite)) return;
                break;
            }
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
                const auto frame=gs::g_state.ctx[(attrs>>9)&1u].frame;
                namespace carry=::at1::encounter_hud_carry;
                carry::retirements.observe(v.frame,v.epoch,v.owner,v.display,v.reserved,carry::Target::frame(frame));
                ::at1::encounter_hud_qa::retired(v.frame,v.epoch,v.owner,v.reserved,frame);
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
    struct Upload {
        at1_tim2_transfer::Setup setup;
        unsigned qwords; // Stored bytes, including any typed receipt.
        std::optional<gs::queue::ScratchUpload> complete{};
    };
    struct Marker {
        std::size_t offset;
        using Operation=std::variant<Upload,at1::deferred_enter::DrawEvent>;
        Operation item;
    };
    std::vector<Marker> uploads;
    std::vector<std::uint8_t> data;

    bool empty() const { return data.empty() && uploads.empty(); }
    std::array<hse::Claim,hse::kMaxClaims> claims;
    unsigned claim_count=0;
    std::optional<fade::Receipt> fade_claim;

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

inline constexpr std::uint64_t enter_regs=0x5510;
inline constexpr std::uint64_t enter_header=(1ull<<15)|(1ull<<58)|(4ull<<60);
void finish_enter_path(Path &p,unsigned spans) {
    p.nloop=p.loop=spans;p.flg=1;p.nreg=4;p.reg=0;p.regs=enter_regs;
    p.active=false;p.address_data=false;
}

void render_enter(const at1::deferred_enter::Draw &draw) {
    auto &path=g_paths[3];
    if (path.active) throw std::logic_error("out of order renderer Enter");
    finish_enter_path(path,draw.tail.spans);
    path.eop=true;
    Reg128 tag{};
    tag.d[0]=enter_header|draw.tail.spans; tag.d[1]=enter_regs;
    GsSink{3}.tag(path,tag);
    const auto x=1728*16+at1::deferred_enter::fixed_base(draw.x,draw.tail.x0);
    const auto y=1824*16+at1::deferred_enter::fixed_base(draw.y,draw.tail.y0);
    const auto xyz=[&](int px,int py) {
        return std::uint64_t(std::uint16_t(x+16*px)) |
               (std::uint64_t(std::uint16_t(y+16*py))<<16) | (std::uint64_t(draw.tail.depth)<<32);
    };
    const auto rgba=0xffffffull | (std::uint64_t(draw.tail.opacity)<<24);
    // The source-owned spans use the renderer's live scissor, blend and
    // target. No late eligibility check or original packet is needed.
    at1::deferred_enter::visit(draw,[&](const auto &r) {
        gs::write(0,0x146);
        gs::write(1,rgba);
        gs::write(5,xyz(r.x0,r.y0));
        gs::write(5,xyz(r.x1,r.y1));
    });
}

void finish_hse_path(Path &p) {
    p.nloop=p.loop=1;p.flg=p.reg=0;p.nreg=6;p.regs=at1::hse_sprite::regs;
    p.active=false;p.address_data=false;
}

void render_deferred_hse(const at1::hse_sprite::Sprite &sprite,GsSink *bank=nullptr) {
    auto &path=g_paths[3];
    if (path.active) throw std::logic_error("typed HSE starts inside a PATH3 tag");
    finish_hse_path(path);
    path.eop=true;
    Reg128 tag{};
    tag.d[0]=at1::hse_sprite::tag;tag.d[1]=at1::hse_sprite::regs;
    if (bank) bank->tag(path,tag);
    else GsSink{3}.tag(path,tag);
    if (!gs::consume_hse_sprite(sprite)) gs::render_hse_sprite(sprite);
}

void render_deferred(const at1::deferred_enter::DrawEvent &draw) {
    if (const auto *enter=std::get_if<at1::deferred_enter::Draw>(&draw)) render_enter(*enter);
    else render_deferred_hse(std::get<at1::hse_sprite::Sprite>(draw));
}

void out_deferred(const at1::deferred_enter::DrawEvent &draw) {
    if (!gs::queue::active()) {render_deferred(draw);return;}
    std::visit([&](const auto &record) {
        using namespace at1::native_packets;
        OperationHeader header;
        if constexpr (std::is_same_v<std::remove_cvref_t<decltype(record)>,at1::deferred_enter::Draw>) {
            header.kind=OperationKind::coverage;
            header.logical_bytes=(1+2*record.tail.spans)*16;
            if (gs::queue::role()!=gs::queue::Role::Vu) finish_enter_path(g_scan[3],record.tail.spans);
        } else {
            header.kind=OperationKind::hse_sprite;
            header.logical_bytes=at1::hse_sprite::bytes;
            if (gs::queue::role()!=gs::queue::Role::Vu) finish_hse_path(g_scan[3]);
        }
        header.payload_bytes=sizeof record;
        gs::queue::outbox().post_with_trailer(gs::queue::kGifNative,3,0,&header,sizeof header,&record,sizeof record);
    },draw);
}

void publish_deferred(Held &held,const at1::deferred_enter::DrawEvent &draw) {
    if (held.left) throw std::logic_error("out of order deferred PATH3 draw");
    held.mid_packet=false;
    held.eop=true;
    out_deferred(draw);
}

bool valid_deferred_hse(const at1::hse_sprite::Sprite &sprite) {
    return std::ranges::all_of(sprite.endpoints,[](const auto &p){
        return p.u<0x4000 && p.v<0x4000 && p.z==0xffffffu && p.fog==255;
    });
}

at1::deferred_enter::DrawEvent decode_deferred(const std::uint8_t *payload,std::uint32_t bytes) {
    using namespace at1::native_packets;
    OperationHeader header;
    if (bytes<sizeof header) throw std::logic_error("short typed PATH3 operation");
    std::memcpy(&header,payload,sizeof header);
    payload+=sizeof header;bytes-=sizeof header;
    if (header.magic!=OperationHeader{}.magic || header.payload_bytes!=bytes)
        throw std::logic_error("invalid typed PATH3 envelope");
    switch (header.kind) {
    case OperationKind::hse_sprite: {
        at1::hse_sprite::Sprite sprite;
        if (bytes!=sizeof sprite || header.logical_bytes!=at1::hse_sprite::bytes)
            throw std::logic_error("invalid typed HSE interval");
        std::memcpy(&sprite,payload,sizeof sprite);
        if (!valid_deferred_hse(sprite)) throw std::logic_error("invalid deferred HSE sprite");
        return sprite;
    }
    case OperationKind::coverage: {
        at1::deferred_enter::Draw draw;
        if (bytes!=sizeof draw) throw std::logic_error("invalid typed coverage size");
        std::memcpy(&draw,payload,sizeof draw);
        if (!at1::deferred_enter::valid(draw) || header.logical_bytes!=(1+2*draw.tail.spans)*16)
            throw std::logic_error("invalid typed coverage interval");
        return draw;
    }
    default: throw std::logic_error("unknown typed PATH3 operation");
    }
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

void render_fade(const std::uint8_t *data,std::uint32_t qwc,fade::Receipt claim) {
    GsSink sink{3};
    if (fade::contains(claim,0,std::size_t(qwc)*16)) sink.fade_at=data+claim.at;
    walk(g_paths[3],data,qwc,sink);
}

void out_fade(const std::uint8_t *data,std::uint32_t qwc,std::size_t begin,
              std::span<const hse::Claim> claims,const fade::Receipt *claim) {
    const auto bytes=std::size_t(qwc)*16;
    if (!claim || !claims.empty() || qwc>fade::bank_bytes/16 || !fade::contains(*claim,begin,bytes)) {
        if (claims.empty()) out(3,data,qwc); else out_range(data,qwc,begin,claims);
        return;
    }
    const fade::Receipt local{claim->at-static_cast<unsigned>(begin)};
    if (!gs::queue::active()) {render_fade(data,qwc,local); return;}
    if (gs::queue::role()!=gs::queue::Role::Vu) scan(g_scan[3],data,qwc);
    gs::queue::outbox().post_with_trailer(gs::queue::kGif,3,qwc,data,static_cast<unsigned>(bytes),&local,sizeof local);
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

void publish_upload(Held &h,const Held::Upload &upload,const std::uint8_t *data) {
    using namespace gs::queue;
    if (upload.complete) {
        if (h.left) throw std::logic_error("typed scratch upload split a held PATH3 tag");
        h.eop=true;
        h.mid_packet=false;
        post(kScratchUpload,3,*upload.complete,data,upload.qwords*16);
    } else if (upload.qwords) {
        if (!h.mid_packet || !h.eop || h.left!=upload.qwords)
            throw std::logic_error("out of order PATH3 TIM2 pixels");
        h.left=0;
        h.mid_packet=false;
        post(kScratchUpload,3,tim2_pixels,data,upload.qwords*16);
    } else {
        if (h.left) throw std::logic_error("out of order PATH3 TIM2 setup");
        // The setup consists of a complete A+D tag followed by an open
        // IMAGE with EOP. That IMAGE can complete under a raised mask.
        h.left=upload.setup.qwc;
        h.mid_packet=h.eop=true;
        post(kScratchUpload,3,tim2_setup,&upload.setup,sizeof upload.setup);
    }
}

// Lets held data out while PATH3 may run; with only_one, just the next packet.
void release(bool only_one) {
    Held &h = g_held;
    std::size_t done = 0, typed = 0;
    const std::uint32_t total = static_cast<std::uint32_t>(h.data.size() / 16);
    while ((done < total || typed < h.uploads.size()) && (!h.masked || h.mid_packet)) {
        const auto next = typed < h.uploads.size() ? h.uploads[typed].offset / 16 : total;
        if (typed < h.uploads.size() && done==next) {
            const auto &item=h.uploads[typed++].item;
            if (const auto *upload=std::get_if<Held::Upload>(&item)) {
                publish_upload(h,*upload,upload->qwords ? h.data.data()+done*16 : nullptr);
                done+=upload->qwords;
            } else {
                publish_deferred(h,std::get<at1::deferred_enter::DrawEvent>(item));
            }
        } else {
            const auto *at=h.data.data()+done*16;
            const auto n=packet_length(at,static_cast<std::uint32_t>(next-done));
            if (h.fade_claim) out_fade(at,n,done*16,h.ranges(),&*h.fade_claim);
            else if (h.claim_count) out_range(at,n,done*16,h.ranges());
            else out(3,at,n);
            done+=n;
        }
        if (only_one && !h.mid_packet) break;
    }
    const auto consumed=done*16;
    // Entirely emitted or split claims are terminal; a later equal tag
    // cannot inherit them. Still-held ranges keep their original DMA key.
    if(h.claim_count)h.retire_prefix(consumed);
    if (h.fade_claim) {
        if (h.fade_claim->at<consumed) h.fade_claim.reset();
        else h.fade_claim->at-=static_cast<unsigned>(consumed);
    }
    h.data.erase(h.data.begin(), h.data.begin() + static_cast<std::ptrdiff_t>(consumed));
    h.uploads.erase(h.uploads.begin(),h.uploads.begin()+static_cast<std::ptrdiff_t>(typed));
    for (auto &upload:h.uploads) upload.offset-=consumed;
}

void release_before_transfer(Held &h) {
    // Once the mask is down, whatever is still held goes ahead of anything new.
    if (h.flowing && !h.masked) {
        h.flowing = false;
        release(false);
    }
}

void hold_operation(Held::Marker::Operation operation,const std::uint8_t *data,unsigned bytes) {
    auto &h=g_held;
    // Allocate both owned ranges before inserting either. A failed admission
    // cannot leave a marker pointing past its byte payload.
    h.uploads.reserve(h.uploads.size()+1);
    h.data.reserve(h.data.size()+bytes);
    release_before_transfer(h);
    if (h.empty() && (!h.masked || h.mid_packet)) {
        if (const auto *upload=std::get_if<Held::Upload>(&operation)) publish_upload(h,*upload,data);
        else publish_deferred(h,std::get<at1::deferred_enter::DrawEvent>(operation));
        return;
    }
    h.uploads.push_back({h.data.size(),std::move(operation)});
    if (bytes) h.data.insert(h.data.end(),data,data+bytes);
}
void hold_upload(Held::Upload upload,const std::uint8_t *data) {
    hold_operation(upload,data,upload.qwords*16);
}

}

static void transfer_typed_deferred(const at1::deferred_enter::DrawEvent &draw) {
    if (!hold_here()) {out_deferred(draw);return;}
    hold_operation(draw,nullptr,0);
}

bool native_ui_transfer_ready() {
    return !g_held.masked && !g_held.mid_packet && !g_held.left && !g_held.flowing && g_held.empty();
}
static bool try_scratch_upload(gs::queue::ScratchUpload source,const void *data,unsigned bytes,
                               std::span<const std::uint8_t> tail={}) {
    if (!data || !bytes || !authored_path3_boundary() || g_scan[3].active) return false;
    auto &out=gs::queue::outbox();
    return tail.empty() ? out.try_post(gs::queue::kScratchUpload,3,source,data,bytes) :
        out.try_post_split(gs::queue::kScratchUpload,3,source,data,bytes,tail.data(),tail.size());
}

static void complete_scan_image_upload(unsigned qwc) {
    auto &scan=g_scan[3];
    scan.nloop=scan.loop=qwc;
    scan.nreg=16;
    scan.reg=0;
    scan.flg=2;
    scan.regs=0;
    scan.address_data=false;
    if (hold_here()) g_held.eop=true;
}

bool try_title_upload(const gs::at1_title_backdrop::CompactBandDma &band) {
    using Band=gs::at1_title_backdrop::CompactBandDma;
    if (!try_scratch_upload(gs::queue::title_upload,&band,sizeof band)) return false;
    // The authenticated chain writes only H2L setup. No readback or SIGNAL
    // observes the middle of this STR; preserve its exact terminal scan and
    // download shadow without re-scanning the earlier seventy-nine tiles.
    gs::note_transfer(0x50,Band::transfer(band.source.block));
    gs::note_transfer(0x52,Band::tile_size);
    gs::note_transfer(0x51,Band::position(Band::tiles-1));
    gs::note_transfer(0x53,0);
    complete_scan_image_upload(Band::tile_bytes/16);
    return true;
}

bool try_movie_upload(const void *source,std::span<const std::uint8_t> pixels) {
    using Column=gs::at1_fmv::MovieColumnDma;
    if (pixels.empty() || !try_scratch_upload(gs::queue::movie_upload,source,sizeof(Column::Source),pixels)) return false;
    const auto &column=*static_cast<const Column::Source *>(source);
    gs::note_transfer(0x50,Column::buf(column.block));
    gs::note_transfer(0x52,Column::reg(column.record));
    gs::note_transfer(0x51,0);
    gs::note_transfer(0x53,0);
    complete_scan_image_upload(Column::qwc(column.record));
    return true;
}

bool try_tim2_upload(unsigned address,const std::uint8_t *data,unsigned qwc) {
    using namespace ps2::gs::queue;
    auto *const owner=at1_tim2_transfer::active;
    if (!owner || !active() || role()!=Role::Emulation) return false;
    auto &path=g_scan[3];
    const auto &setup=owner->setup;
    const bool local_hold=hold_here();
    if (!owner->header_sent) {
        if (local_hold) {
            release_before_transfer(g_held);
            // Without a VU queue the ordinary scanner has not seen held
            // bytes yet. Establish the source boundary before admission.
            if (!native_ui_transfer_ready()) return false;
        }
        if (qwc!=6 || ram_address::offset(address)!=owner->descriptor_packet || path.active) return false;
        const auto expected=setup.wire();
        if (std::memcmp(data,expected.data(),sizeof expected)) return false;
        // The admitted wire's only synchronous effects are these four A+D
        // writes. Its last tag opens an IMAGE that the next STR completes.
        gs::note_transfer(0x50,setup.buf);
        gs::note_transfer(0x51,0);
        gs::note_transfer(0x52,setup.rect);
        gs::note_transfer(0x53,0);
        path={.active=true,.nloop=setup.qwc,.nreg=16,.flg=2,.eop=path.eop};
        if (local_hold) hold_upload({setup,0},nullptr);
        else post(kScratchUpload,3,tim2_setup,&setup,sizeof setup);
        owner->header_sent=true;
        return true;
    }
    if (qwc!=setup.qwc || ram_address::offset(address)!=owner->pixels || !path.active ||
        path.flg!=2 || path.loop || path.nloop!=qwc) return false;
    path.loop=qwc;
    path.active=false;
    if (local_hold) hold_upload({{},qwc},data);
    else post(kScratchUpload,3,tim2_pixels,data,qwc*16);
    return true;
}

void transfer_title_upload_queued(const std::uint8_t *payload,std::uint32_t bytes,unsigned source) {
    using namespace ps2::gs::queue;
    if (source==tim2_setup) {
        at1_tim2_transfer::Setup setup;
        if (bytes!=sizeof setup) throw std::logic_error("invalid TIM2 setup size");
        std::memcpy(&setup,payload,sizeof setup);
        if (!setup.valid()) throw std::logic_error("invalid TIM2 setup");
        hold_upload({setup,0},nullptr);
        return;
    }
    if (source==tim2_pixels) {
        if (!at1_tim2_transfer::valid_payload(bytes)) throw std::logic_error("invalid TIM2 image size");
        hold_upload({{},bytes/16},payload);
        return;
    }
    using Band=gs::at1_title_backdrop::CompactBandDma;
    using Column=gs::at1_fmv::MovieColumnDma;
    if (source==movie_upload) {
        if (!Column::metadata(payload,bytes)) throw std::logic_error("invalid movie column size");
        hold_upload({{},bytes/16,movie_upload},payload);
        return;
    }
    if (source!=title_upload || bytes!=sizeof(Band))
        throw std::logic_error("invalid native scratch upload size");
    hold_upload({{},bytes/16,title_upload},payload);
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
}

void render(int path, const std::uint8_t *data, std::uint32_t qwc) {
    if (path & kEndPacket) [[unlikely]] {
        path &= 3;
        note(g_runaway[path], path, 0, 0, qwc);  // qwc carries the kick address here
        g_paths[path].active = false;
        return;
    }

    GsSink sink{path};
    walk(g_paths[path], data, qwc, sink);
}

void complete_packed_image_sprite() {
    auto &path = g_paths[3];
    assert(!path.active);
    path.nloop = path.loop = 1;
    path.nreg = packed_image_sprite_qwc - 1;
    path.reg = path.flg = 0;
    path.regs = packed_image_sprite_regs;
    path.eop = true;
    ++g_tags[3][0];
    g_last_tag[3][0] = packed_image_sprite_tag;
    g_last_tag[3][1] = packed_image_sprite_regs;
}

static void complete_scratch_upload(unsigned qwc,unsigned packed,unsigned images,std::uint64_t final_tag) {
    auto &path = g_paths[3];
    assert(!path.active);
    path.nloop = path.loop = qwc;
    path.nreg = 16; // The final IMAGE tag encodes NREG=0.
    path.reg = 0;
    path.flg = 2;
    path.regs = 0;
    path.eop = true;
    g_tags[3][0] += packed;
    g_tags[3][2] += images;
    g_last_tag[3][0] = final_tag;
    g_last_tag[3][1] = 0;
    gs::g_state.q = 1.0f;
}

void complete_rgb24_upload(unsigned tile_count) {
    namespace ng=gs::at1_new_game_transition;
    complete_scratch_upload(ng::image_qwc,tile_count+1,tile_count,ng::image_tag(tile_count-1,tile_count));
}

void complete_movie_scratch_upload(unsigned qwc) {
    complete_scratch_upload(qwc,2,1,gs::at1_fmv::MovieColumnDma::image_tag(qwc));
}

void render_tim2_image_begin(std::uint64_t buf,std::uint64_t rect,unsigned qwc) {
    auto &path=g_paths[3];
    if (path.active) throw std::logic_error("out of order renderer TIM2 setup");
    gs::g_state.q=1.0f;
    gs::write(0x50,buf);
    gs::write(0x51,0);
    gs::write(0x52,rect);
    gs::write(0x53,0);
    path.active=true;
    path.nloop=qwc;
    path.loop=0;
    path.nreg=16;
    path.reg=0;
    path.flg=2;
    path.regs=0;
    path.eop=true;
    ++g_tags[3][0];
    ++g_tags[3][2];
    g_last_tag[3][0]=(2ull<<58)|0x8000u|qwc;
    g_last_tag[3][1]=0;
}

void render_tim2_image_data(const std::uint8_t *pixels,unsigned qwc) {
    auto &path=g_paths[3];
    if (!path.active || path.flg!=2 || path.loop || qwc!=path.nloop || !path.eop)
        throw std::logic_error("out of order renderer TIM2 pixels");
    gs::write_image(pixels,qwc);
    path.loop=qwc;
    path.active=false;
}

// The metadata message never enters Held: a masked/incomplete stream downgrades
// to the exact original bytes through the original transfer owner.
static void post_native(const at1::native_packets::Message &message, std::span<const std::uint8_t> wire) {
    if (!wire.empty()) {
        gs::queue::post(gs::queue::kGifNative, 3, message.qwc, wire.data(), wire.size());
        return;
    }
    at1::native_packets::TrailerBuffer storage;
    const auto metadata=at1::native_packets::encode_metadata(message,storage);
    if (!gs::queue::outbox().post_split(gs::queue::kGifNative,3,message.qwc,
        message.packet.data(),message.packet.size(),metadata.data(),metadata.size()))
        throw std::logic_error("could not publish native PATH3 bank");
}
[[gnu::noinline]] static bool post_compact_native(const at1::native_packets::Message &message) {
    at1::native_packets::WireBuffer storage;
    const auto payload=at1::native_packets::encode_compact(message,storage);
    if (payload.empty()) return false;
    gs::queue::post(gs::queue::kGifNative,at1::native_packets::kCompactPath3,message.qwc,payload.data(),payload.size());
    return true;
}
static void transfer_native_impl(const at1::native_packets::Message &message, std::span<const std::uint8_t> wire) {
    if (!at1::native_packets::valid_message(message)) {
        at1::native_packets::drop_message(message);
        if (!at1::native_packets::original_bytes(message.qwc,message.packet).empty())
            transfer(3,message.packet.data(),message.qwc);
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
    const auto claims=std::span(message.claims).first(message.claim_count);
    if (std::ranges::any_of(claims,[&](const auto &claim){return at1::native_packets::hse_tag(message,claim);}) &&
        post_compact_native(message)) return;
    post_native(message,wire);
}
void transfer_native(const at1::native_packets::Message &message) {
    transfer_native_impl(message,{});
}
bool sparse_hse_ready() {
    return gs::queue::role()==gs::queue::Role::Emulation &&
        !(gs::queue::active() ? g_scan[3].active : g_paths[3].active);
}

static void transfer_sparse_hse_impl(const at1::native_packets::Message &message, std::span<const std::uint8_t> wire) {
    const auto spans=std::span(message.hse).first(message.hse_count);
    const bool here=hold_here(), direct=!here || native_ui_transfer_ready();
    if (!direct) at1::native_packets::drop_message(message);
    const auto raw=[&](unsigned from,unsigned to) {
        if (from==to) return;
        const auto *data=message.packet.data()+from;
        const auto qwc=(to-from)/16;
        if (!direct) {transfer(3,data,qwc);return;}
        if (here) for (unsigned done=0;done<qwc;)
            done+=packet_length(data+done*16,qwc-done);
        if (gs::queue::active() && gs::queue::role()!=gs::queue::Role::Vu) scan(g_scan[3],data,qwc);
    };
    unsigned cursor=0;
    for (const auto &sprite:spans) {
        raw(cursor,sprite.offset);
        if (!direct) transfer_typed_deferred(at1::native_packets::expand_hse(sprite));
        else {
            if (here) {
                if (g_held.left) throw std::logic_error("sparse HSE starts inside a PATH3 tag");
                g_held.eop=true;
                g_held.mid_packet=false;
            }
            if (gs::queue::active() && gs::queue::role()!=gs::queue::Role::Vu) finish_hse_path(g_scan[3]);
        }
        cursor=sprite.offset+at1::hse_sprite::bytes;
    }
    raw(cursor,message.qwc*16);
    if (!direct) return;
    if (!gs::queue::active()) {render_native(message);return;}
    if (!wire.empty()) {
        gs::queue::post(gs::queue::kGifNative,at1::native_packets::kCompactPath3,message.qwc,wire.data(),wire.size());
        return;
    }
    if (!post_compact_native(message)) throw std::logic_error("sparse HSE lost its source");
}

void transfer_sparse_hse(const at1::native_packets::Message &message) {
    transfer_sparse_hse_impl(message,{});
}

void transfer_native_queued(const std::uint8_t *payload,std::uint32_t qwc,std::uint32_t bytes,bool compact) {
    if (!qwc) {
        if (compact) throw std::logic_error("invalid compact PATH3 extent");
        transfer_typed_deferred(decode_deferred(payload,bytes));
        return;
    }
    const std::span<const std::uint8_t> wire(payload,bytes);
    at1::native_packets::Message message;
    if (compact) {
        std::array<std::uint8_t,at1::native_packets::kBankBytes> storage;
        if (!at1::native_packets::decode_compact(qwc,wire,storage,message))
            throw std::logic_error("invalid typed PATH3 bank");
        transfer_sparse_hse_impl(message,wire);
        return;
    }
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
bool native_packet_render_ready(bool sprite) {
    const auto &p=g_paths[3];
    if(g_paths[1].active || g_paths[2].active || !p.active || p.flg!=1 || p.loop || p.reg)return false;
    return sprite ? p.nloop>0 && p.nreg==4 && p.regs==0x5510ull :
        p.nloop==1 && p.nreg==8 && p.regs==at1::native_packets::caption_regs;
}
void render_native(const at1::native_packets::Message &message) {
    if (!at1::native_packets::valid_message(message)) {
        at1::native_packets::drop_message(message);
        if (message.hse_count) throw std::logic_error("invalid sparse HSE bank");
        if (!at1::native_packets::original_bytes(message.qwc,message.packet).empty())
            render(3,message.packet.data(),message.qwc);
        return;
    }

    GsSink sink{3,message.packet.data(),std::span(message.claims).first(message.claim_count)};
    if(native_ui_render_ready() && at1::hud_packets::accept(message.hud,message.qwc*16))
        sink.hud=at1::hud_packets::Walker(message.packet.data(),message.hud);
    auto &path=g_paths[3];
    unsigned cursor=0;
    for (unsigned i=0;i<message.hse_count;++i) {
        const auto &span=message.hse[i];
        walk(path,message.packet.data()+cursor,(span.offset-cursor)/16,sink);
        render_deferred_hse(at1::native_packets::expand_hse(span),&sink);
        cursor=span.offset+at1::hse_sprite::bytes;
    }
    walk(path,message.packet.data()+cursor,message.qwc-cursor/16,sink);
    // Refusal, incomplete predecessor or malformed identity is also terminal.
    at1::native_packets::drop_message(message);
}
void render_native_queued(const std::uint8_t *payload,std::uint32_t qwc,std::uint32_t bytes,bool compact) {
    if (!qwc) {
        if (compact) throw std::logic_error("invalid compact PATH3 extent");
        render_deferred(decode_deferred(payload,bytes));
        return;
    }
    const std::span<const std::uint8_t> wire(payload,bytes);
    at1::native_packets::Message message;
    if (compact) {
        std::array<std::uint8_t,at1::native_packets::kBankBytes> storage;
        if (!at1::native_packets::decode_compact(qwc,wire,storage,message))
            throw std::logic_error("invalid typed PATH3 bank");
        render_native(message);
        return;
    }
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

bool transfer_deferred(std::span<const std::uint8_t> packet,
                       std::span<const at1::deferred_enter::Operation> operations) {
    if (operations.empty() || (packet.size()&15u) || packet.size()>at1::native_packets::kBankBytes ||
        gs::queue::role()!=gs::queue::Role::Emulation ||
        (gs::queue::active() ? g_scan[3].active : g_paths[3].active) ||
        (hold_here() && !g_held.empty())) return false;
    // Validate every typed interval and all its raw predecessors before any
    // scan, queue publication, source retirement, or GS side effect.
    for (const auto &op:operations) {
        const auto *coverage=std::get_if<at1::deferred_enter::Draw>(&op.draw);
        const auto expected=coverage ? (1+2*coverage->tail.spans)*16 : at1::hse_sprite::bytes;
        if (op.bytes!=expected || !(coverage ? at1::deferred_enter::valid(*coverage) :
                valid_deferred_hse(std::get<at1::hse_sprite::Sprite>(op.draw)))) return false;
    }
    if (!at1::native_packets::tag_boundaries(packet,operations,[](const auto &op){return op.bytes;})) return false;
    if (hold_here()) try {
        g_held.uploads.reserve(g_held.uploads.size()+operations.size());
        g_held.data.reserve(g_held.data.size()+packet.size());
    } catch (const std::bad_alloc &) {return false;}
    unsigned cursor=0;
    for (const auto &op:operations) {
        if (cursor<op.offset) transfer(3,packet.data()+cursor,(op.offset-cursor)/16);
        transfer_typed_deferred(op.draw);
        cursor=op.offset+op.bytes;
    }
    if (cursor<packet.size()) transfer(3,packet.data()+cursor,(packet.size()-cursor)/16);
    return true;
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
                          const q38::Receipt *fringe=nullptr,const fade::Receipt *fade_claim=nullptr) {
    if (path & kEndPacket) [[unlikely]] {  // the message above, should it come through the vector thread's queue
        end_runaway_kick(qwc);
        return;
    }
    Held &h = g_held;
    if (!hold_here()) {
        if(fringe)out_q38(data,qwc,*fringe);
        else if(fade_claim)out_fade(data,qwc,0,claims,fade_claim);
        else if(claims.empty())out(path,data,qwc);
        else out_range(data,qwc,0,claims);
        return;
    }
    if (h.masked || h.mid_packet || h.left || h.flowing || !h.empty()) fringe=nullptr;
    release_before_transfer(h);
    if (path != 3) {
        out(path, data, qwc);
        return;
    }
    std::uint32_t done=0;
    if (h.empty() && (!h.masked || h.mid_packet)) {
        while (done < qwc && (!h.masked || h.mid_packet)) done += packet_length(data + static_cast<std::size_t>(done) * 16, qwc - done);
        if(fringe && done==qwc && !h.mid_packet)out_q38(data,done,*fringe);
        else if (fade_claim) out_fade(data,done,0,claims,fade_claim);
        else if (claims.empty()) out(3,data,done);
        else out_range(data,done,0,claims);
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
    if (fade_claim && !h.fade_claim && fade::contains(*fade_claim,std::size_t(done)*16,std::size_t(qwc)*16)) {
        const auto at=h.data.size()+fade_claim->at-std::size_t(done)*16;
        if (at<=UINT32_MAX) h.fade_claim=fade::Receipt{static_cast<unsigned>(at)};
    }
    h.data.insert(h.data.end(), data, data + static_cast<std::size_t>(qwc) * 16);
}


void transfer(int path,const std::uint8_t *data,std::uint32_t qwc) {
    transfer_impl(path,data,qwc,{});
}
void transfer_native_capture(const std::uint8_t *data, std::uint32_t qwc,
                             const gs::at1_new_game_transition::ReadbackSlice &slice) {
    // Match the ordinary Path2 handoff; an in-progress Path3 stream must go
    // through the normal release path before any new native capture can own it.
    // MSKPATH3 is set by this very VIF1 transfer; an empty masked path
    // does not block its DIRECT. Refuse deferred work, not the mask itself.
    if (qwc!=6 || !gs::queue::active() || !hold_here() || g_held.mid_packet ||
        g_held.left || g_held.flowing || !g_held.empty()) {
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

void transfer_fade(const std::uint8_t *data,std::uint32_t qwc,fade::Receipt r) {
    transfer_impl(3,data,qwc,{},nullptr,&r);
}

static bool fade_trailer(int path,std::uint32_t qwc,std::uint32_t bytes) {
    static_assert(sizeof(fade::Receipt)!=sizeof(q38::Receipt) && sizeof(fade::Receipt)%sizeof(hse::Claim)!=0);
    return path==3 && qwc>=fade::qwords && qwc<=fade::bank_bytes/16 && bytes==qwc*16+sizeof(fade::Receipt);
}

static unsigned trailer_count(int path,std::uint32_t qwc,std::uint32_t bytes) {
    const auto prefix=std::uint64_t(qwc)*16;
    if(path!=3 || bytes<=prefix)return 0;
    const auto extra=bytes-prefix;
    if(extra%sizeof(hse::Claim) || extra/sizeof(hse::Claim)>hse::kMaxClaims)return 0;
    return static_cast<unsigned>(extra/sizeof(hse::Claim));
}
std::uint32_t stream_bytes(int path,std::uint32_t qwc,std::uint32_t bytes) {
    if (path==2 && qwc==6 && bytes==qwc*16+sizeof(gs::at1_new_game_transition::ReadbackSlice)) return qwc*16;
    return (fade_trailer(path,qwc,bytes)||q38_trailer(path,qwc,bytes)||trailer_count(path,qwc,bytes))?qwc*16:bytes;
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
    if(fade_trailer(path,qwc,bytes))transfer_fade(data,qwc,fade::read<fade::Receipt>(data+qwc*16));
    else if(q38_trailer(path,qwc,bytes))transfer_q38(data,qwc,q38::word<q38::Receipt>(data+qwc*16));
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
    if(fade_trailer(path,qwc,bytes))render_fade(data,qwc,fade::read<fade::Receipt>(data+qwc*16));
    else if(q38_trailer(path,qwc,bytes))render_q38(data,qwc,q38::word<q38::Receipt>(data+qwc*16));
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
    if (was && !masked && !h.empty()) {
        release(true);
        h.flowing = !h.empty();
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
}

}
