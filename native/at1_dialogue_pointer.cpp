#include "at1_dialogue_pointer.hpp"
#include "at1_ui_coordinates.hpp"
#include "desktop_pointer.hpp"
#include <algorithm>
#include <limits>


namespace ps2::at1_dialogue_pointer {
namespace {
constexpr std::uint32_t panel = 0x4177b0, descriptor = 0x58efe0;
constexpr std::uint32_t lifetime_words[][2] = {
    {0x13e4c0,0x27bdffc0}, {0x13eff8,0xa6300000},
    {0x13eb64,0xa5fe0000}, {0x13ec2c,0xa6340000}, {0x13ee40,0xa5ee0000},
    {0x13f560,0xa1cf0013}, {0x13f5b8,0xa1cf0013},
    {0x13f620,0xa1cf0013}, {0x13f668,0xa1ca0013},
};
bool slot_address(std::uint32_t s) {
    return s>=base && s<base+stride*5 && (s-base)%stride==0;
}
bool range(std::span<const std::uint8_t> r, std::uint64_t a, unsigned n) {
    return a && a <= 0x2000000 && n <= 0x2000000 - a && a + n <= r.size();
}
std::uint32_t u32(std::span<const std::uint8_t> r, std::uint64_t a) {
    if (!range(r, a, 4)) return 0xffffffffu;
    return r[a] | (std::uint32_t(r[a+1])<<8) | (std::uint32_t(r[a+2])<<16) | (std::uint32_t(r[a+3])<<24);
}
unsigned u16(std::span<const std::uint8_t> r, std::uint64_t a) {
    return range(r,a,2) ? r[a] | (unsigned(r[a+1])<<8) : 0xffff;
}
bool source(std::span<const std::uint8_t> r) {
    // Actual resident instruction/data words, not a caller assertion alone.
    constexpr std::uint32_t words[][2] = {
        {0x13eb98,0x85ef04f8}, {0x13ebbc,0x81cf096a}, {0x13ebcc,0x8defea30},
        {0x13ebd0,0x31ef6000}, {0x13ebdc,0x24160002}, {0x132510,0x27bdfff0},
        {0x140188,0x822f0002}, {0x1401e0,0x02c0202d}, {0x1401ec,0x0c044e2d},
        {0x11700c,0xc6a00010}, {0x1170dc,0x8eaf0000}, {0x117154,0x0c047f74},
        {0x120e4c,0x8d720004}, {0x120ed4,0x8fae0024},
        {descriptor,panel}, {descriptor+12,2}, {descriptor+16,3},
        // Native sprite scales: bbox must not silently ignore a render transform.
        {0x56e288,0x3f800000}, {0x56e28c,0x3f800000},
    };
    for (const auto &w : words) if (u32(r,w[0]) != w[1]) return false;
    for (const auto &w : lifetime_words) if (u32(r,w[0]) != w[1]) return false;
    return true;
}
bool live(std::span<const std::uint8_t> r, Context ctx, Snapshot &out) {
    if (!ctx.owns_surface || !ctx.generation || !ctx.modal_epoch || !ctx.viewport_revision ||
        !(ctx.x_scale>0.f && ctx.x_scale<=::at1::camera::classic_x_scale) ||
        ctx.slot < base || ctx.slot >= base+stride*5 || (ctx.slot-base)%stride ||
        !range(r,base,2420) || !source(r)) return false;
    const auto s = ctx.slot;
    if (u16(r,base+2400) != (s-base)/stride || u16(r,base+2402) != 0 ||
        r[base+2410] != 1 || r[base+2415] != 0 || u16(r,s)==0xffff ||
        r[s+18] != 0 || r[s+19] != 0 || u16(r,s+28) != 100 ||
        r[s+40] > 7 || u16(r,s+42) > 0x7fff) return false;
    // Deliberately refuse multi-balloon composition/occlusion rather than infer
    // input ownership from draw rank or any of the other four visible slots.
    for (unsigned i=0; i!=5; ++i)
        if (base+i*stride != s && u16(r,base+i*stride) != 0xffff) return false;
    const auto text = u32(r,s+64);
    if (!range(r,text,4)) return false;
    out.context=ctx; out.text=text;
    std::copy_n(r.begin()+s,64,out.identity.begin());
    // record+4/+8 (slot+20/+24) track the animated speaker's TARGET anchor.
    // 13fc70..13fdb4 resolves that target into the actual smoothed +48/+52;
    // 1401e0 captures the FINAL body endpoints. Target-only motion is neither
    // a new message nor changed presented body geometry. Keep actual pose,
    // velocity, shake, shape, name/tail and lifetime checks byte-exact.
    std::fill(out.identity.begin()+20,out.identity.begin()+28,0);
    return true;
}
bool same(const Snapshot &a, const Snapshot &b) {
    return a.context==b.context && a.rect==b.rect && a.text==b.text && a.identity==b.identity;
}
bool shape(std::span<const std::uint8_t> r, std::uint32_t slot, unsigned w, unsigned h) {
    if (u32(r,panel)!=0x410dd0 || u16(r,panel+4)!=0 || u16(r,panel+6)!=0 ||
        u16(r,panel+8)!=0 || u16(r,panel+12)!=14 || u32(r,panel+28)!=0 ||
        u32(r,panel+9*48)!=0) return false;
    // Ordinary name/tail records do not replace/expand primitive 0. Pin their
    // native kinds/pointers and actual enable pattern, but NEVER union their
    // protrusions into the clickable nine-patch body.
    constexpr std::uint32_t parts[][2] = {
        {0x410d80,25}, {0x40ff80,0}, {0x410d40,0}, {0x410d40,3},
        {0x410d2c,0}, {0x410d2c,3}, {0x410d54,0},
    };
    const unsigned name_id=u16(r,slot+42), tail=r[slot+40];
    constexpr unsigned tail_record[]{0,0,7,5,6,3,4,0};
    for (unsigned i=1;i!=8;++i) {
        const auto a=panel+i*48;
        const auto index=i==2 && name_id ? name_id-1u : 0u;
        const bool enabled=i<=2 ? name_id!=0 : tail_record[tail]==i;
        if (u32(r,a)!=parts[i-1][0] || u32(r,a+12)!=parts[i-1][1] ||
            u16(r,a+8)!=(enabled ? index : 0xffffu) || u16(r,a+10)!=0) return false;
    }
    if (name_id && (u32(r,panel+48+16)!=w-7 || u32(r,panel+48+20)!=27)) return false;
    // Name glyphs are separate from the panel: require disabled or empty label.
    const auto name=u32(r,panel+8*48+24);
    if (u16(r,panel+8*48+8)!=0xffff &&
        (u32(r,panel+8*48)!=0xc265b0 || u16(r,panel+8*48+12)!=15 ||
         !range(r,name,1) || r[name]!=0)) return false;
    if (w<48 || w>640 || h<48 || h>448 || u32(r,panel+16)!=w || u32(r,panel+20)!=h) return false;
    // 11700c -> 117154: nine 24x24 border tiles, background has -7 offsets
    // and therefore lies INSIDE this rectangle. Pin every geometry-bearing
    // field of the nine-patch, including the actual extra background sprite.
    for (unsigned i=0;i!=9;++i) {
        const auto p=0x410dd0+i*20;
        if (u16(r,p+10)!=24 || u16(r,p+12)!=24 || u16(r,p+16)!=0 || u16(r,p+18)!=0) return false;
    }
    if (u16(r,0x410e84+16)!=0xfff9 || u16(r,0x410e84+18)!=0xfff9) return false;
    return true;
}
bool still_live(std::span<const std::uint8_t> r, Context ctx, const Snapshot &s) {
    Snapshot now{};
    return live(r,ctx,now) && now.context==s.context && now.text==s.text && now.identity==s.identity &&
           shape(r,ctx.slot,unsigned(s.rect.right-s.rect.left),unsigned(s.rect.bottom-s.rect.top));
}
bool geometry(std::span<const std::uint8_t> r, Context ctx, Draw d, Rect &out) {
    if (d.pc!=0x1401e0 || d.descriptor!=descriptor || !range(r,d.stack,40)) return false;
    const auto w=u32(r,d.stack+16), h=u32(r,d.stack+20);
    if (!shape(r,ctx.slot,w,h) || d.x<0 || d.y<0 || d.x>640-int(w) || d.y>448-int(h)) return false;
    // r6/r7 ALREADY include descriptor +12/+16, anchor, margins and shake.
    // The named path shifts y by -24 and grows h BEFORE this seam; the old
    // slot+52+3 equality was therefore false for the actual named balloon.
    // Do not add GS 1728/1824, nor use text extents/pre-name slot coordinates.
    out={d.x,d.y,d.x+int(w),d.y+int(h)};
    return true;
}
}
Bridge::Bridge(std::string_view hash) : supported_(hash==retail_sha256) {}
void Bridge::bind_boot(std::string_view hash) {
    deactivate(); context_={}; supported_=hash==retail_sha256;
    frame_=last_injected_frame_=last_presented_frame_=next_generation_=0; injected_=false; generations_={};
}
void Bridge::attach(desktop_input::PointerBridge *p) { deactivate(); transport_=p; }
std::uint64_t Bridge::native_generation(std::uint32_t slot) const {
    return slot_address(slot) ? generations_[(slot-base)/stride] : 0;
}
bool Bridge::native_lifetime(std::span<const std::uint8_t> r, std::uint32_t pc, std::uint32_t slot) {
    const auto site=std::find_if(std::begin(lifetime_words),std::end(lifetime_words),
                                [pc](const auto &w){return w[0]==pc;});
    if (site==std::end(lifetime_words)) return false;
    if (!supported_ || u32(r,pc)!=(*site)[1] || (pc!=0x13e4c0 && !slot_address(slot))) {
        deactivate(); context_={}; generations_={}; return false;
    }
    if (pc==0x13e4c0) {
        deactivate(); context_={}; generations_={}; return true;
    }
    auto &generation=generations_[(slot-base)/stride];
    if (pc==0x13eff8) {
        // The original setup selected this slot and completed text init. This
        // store runs ONCE per new message even for the same slot/string address.
        // No text digest, draw counter, slot rank or timer creates a lifetime.
        deactivate(); context_={};
        if (next_generation_==std::numeric_limits<std::uint64_t>::max()) {
            generations_={}; return false;
        }
        generation=++next_generation_;
    } else {
        generation=0;
        if (slot==context_.slot) { deactivate(); context_={}; }
    }
    return true;
}
void Bridge::set_context(Context c) {
    if (!(c==context_)) { deactivate(); context_=c; }
}
void Bridge::begin_frame(std::uint64_t frame) {
    if (frame<frame_) { deactivate(); context_={}; }
    frame_=frame; staged_valid_=pending_valid_=false;
}
bool Bridge::before_draw(std::span<const std::uint8_t> r, Draw d) {
    staged_valid_=false;
    if (d.record!=context_.slot+16 || !supported_ || !frame_ ||
        context_.generation!=native_generation(context_.slot)) return false;
    Snapshot s{};
    if (!live(r,context_,s) || !geometry(r,context_,d,s.rect)) { pending_valid_=false; return false; }
    s.frame=frame_;
    s.side_serial=::at1::dialogue_scene::serial_for(frame_,context_.slot,context_.x_scale);
    staged_=s; staged_valid_=true; return true;
}
bool Bridge::after_draw(std::span<const std::uint8_t> r, std::uint32_t pc) {
    pending_valid_=pc==0x1401ec && staged_valid_ && still_live(r,context_,staged_);
    if (pending_valid_) pending_=staged_;
    staged_valid_=false; return pending_valid_;
}
bool Bridge::publish_presented(std::uint64_t frame) {
    if (!transport_ || !pending_valid_ || pending_.frame!=frame || frame!=frame_) {
        deactivate(); return false;
    }
    return commit_presented(pending_);
}
bool Bridge::publish_presented(std::span<const std::uint8_t> r,
                               const Snapshot &submitted, std::uint64_t current_ee_frame) {
    const auto frame=submitted.frame;

    // frame_ is the OPEN capture token (EE+1), not the clock at ACK/consumption.
    // Keep two-frame latency valid without widening the stale-image boundary.
    if (!transport_ || !supported_ || !frame || frame>current_ee_frame ||
        current_ee_frame-frame>2 || submitted.context.generation!=native_generation(submitted.context.slot) ||
        !still_live(r,context_,submitted)) {
        deactivate(); return false;
    }
    if (presented_valid_ && frame<presented_.frame) return false;
    return commit_presented(submitted);
}
bool Bridge::commit_presented(const Snapshot &snapshot) {
    // An ACK is a one-shot native presentation, not permission to resurrect a
    // consumed capture after typing state changed. Duplicate/out-of-order ACKs
    // cannot turn the same old image into another fresh click surface.
    if (snapshot.frame<=last_presented_frame_) return false;
    if (!presented_valid_ || !same(snapshot,presented_)) {
        if (epoch_==std::numeric_limits<std::uint64_t>::max()) { deactivate(); return false; }
        ++epoch_;
        transport_->clear(); // same SurfaceKind as choices: epoch alone isn't ownership
    }
    presented_=snapshot; presented_valid_=true; last_presented_frame_=snapshot.frame;
    if (pending_valid_ && pending_.frame==snapshot.frame) pending_valid_=false;
    transport_->publish({desktop_input::SurfaceKind::menu,epoch_,snapshot.frame,false,false});
    return true;
}
std::uint32_t Bridge::pressed_read(std::span<const std::uint8_t> r, std::uint32_t pc,
    std::uint32_t address, std::uint32_t slot, std::uint64_t frame, std::uint32_t original) {
    if (pc!=0x13ebcc || address!=0xadea30 || !supported_ || !transport_ || !presented_valid_) return original;
    if (slot!=context_.slot || context_.generation!=native_generation(slot) ||
        frame<presented_.frame || frame-presented_.frame>2 ||
        !still_live(r,context_,presented_)) { deactivate(); return original; }
    if (injected_ && last_injected_frame_==frame) return original;
    desktop_input::PointerCommand command{};
    for (unsigned i=0;i!=16 && transport_->take(frame,epoch_,command);++i) {

        if (command.action!=desktop_input::PointerAction::activate || command.x<0 || command.x>65535 ||
            command.y<0 || command.y>65535) continue;
        const auto b=presented_.rect;
        // The input queue is normalized over the entire fitted drawable.
        // Apply the picture's latched source projection to both hit edges.
        constexpr auto width=::at1::ui_coordinates::source::width;
        constexpr auto height=::at1::ui_coordinates::source::height;
        constexpr auto extent=::at1::ui_coordinates::source::normalized_extent;
        const auto x=double(command.x)*width/extent, y=double(command.y)*height/extent;
        const auto scale=presented_.context.x_scale;
        if (x<::at1::camera::project_x(b.left,width,scale) || x>=::at1::camera::project_x(b.right,width,scale) ||
            y<b.top || y>=b.bottom) continue;
        injected_=true; last_injected_frame_=frame;
        // Retire this publication/queue even if the original edge was already
        // pressed. A second queued click must not fast-forward AND advance.
        deactivate();
        return original | 0x2000u;
    }
    return original;
}
void Bridge::revoke_presented() {
    if (transport_ && presented_valid_) transport_->clear();
    presented_valid_=false; presented_={};
}
void Bridge::deactivate() {
    // Context eligibility is not transport ownership. Once deactivated, native
    // lifetime hooks still run and must not clear the next modal publisher.
    revoke_presented();
    staged_valid_=pending_valid_=false;
    staged_={}; pending_={};
}
Bridge &session() { static Bridge bridge; return bridge; }
} // namespace ps2::at1_dialogue_pointer
