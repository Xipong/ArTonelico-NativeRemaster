#pragma once
// Native window layout and owned draw payload. Original GS canvases are a
// separate source adapter; only an actual source-side RGB-bank receipt may
// select the authored field HUD for retained scanout.
#include "at1_ui_coordinates.hpp"
#include "at1_ui_layout_data.hpp"
#include "at1_native_ui.hpp"
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace at1::window_ui {
using Raster = native_ui::Raster;
struct Fill {
    ui_coordinates::RectD bounds;
    std::uint32_t rgba = 0xffffffffu; // 0xAABBGGRR, conventional 0..255 alpha
};
struct GlyphQuad {
    double x = 0, y = 0, tile_size = 0; // logical tile side, not the font's em
    native_ui::Glyph glyph;
    std::uint32_t rgba = 0xffffffffu;
};
enum class ImageSampling { area, nearest };
// Image side word: two high flags, two aperture-anchor bits, then width.
// Right uses zero bits to preserve every existing 48-byte draw record.
inline constexpr unsigned image_width_mask=0x0fffffffu, image_anchor_shift=28;
constexpr unsigned hud_anchor_bits(ui_layout::Anchor anchor) noexcept {
    switch(anchor) {
    case ui_layout::Anchor::right: return 0;
    case ui_layout::Anchor::center: return 1u<<image_anchor_shift;
    case ui_layout::Anchor::left: return 2u<<image_anchor_shift;
    }
    return 3u<<image_anchor_shift; // invalid, rejected before encoding
}
struct ImageQuad {
    ui_coordinates::RectD bounds;
    std::uint32_t width{},height{};
    std::vector<std::uint32_t> pixels; // owned straight-alpha RGBA8 source texels
    std::uint32_t rgba=0xffffffffu;
    // Texel coordinates in this owned image. Absent means the whole image;
    // decreasing endpoints mirror an axis without changing source pixels.
    std::optional<ui_coordinates::RectD> source_uv{};
    ImageSampling sampling=ImageSampling::area;
    ui_layout::Anchor hud_anchor=ui_layout::Anchor::right;
    // Explicit source-owned HUD images retain their complete quad until the
    // render owner knows the fitted scene aperture. Modal images and legacy
    // adapters keep the strict full-window bounds contract.
    bool aperture_clip=false;
};
enum class Layer { hud, modal };
struct Canvas {
    ui_coordinates::CanvasSpace space;
    std::uint64_t frame = 0, owner_epoch = 0;
    std::vector<Fill> fills;
    std::vector<GlyphQuad> glyphs;
    std::vector<ImageQuad> images;
    Layer layer=Layer::modal; // HUD precedes the modal page regardless of submit order
    bool authored_hud_base=false; // one field HUD base, below ordinary HUD overlays
};
struct PresentTicket {
    std::uint64_t frame{},revision{},owner_epoch{};
    Layer layer=Layer::modal;
    bool operator==(const PresentTicket &) const = default;
};
inline std::mutex display_mutex;
inline ui_coordinates::DisplayMetrics current_display{};
inline std::array<PresentTicket,8> successful_presents{};
inline unsigned present_cursor{};
inline bool same_display(const ui_coordinates::DisplayMetrics &a,const ui_coordinates::DisplayMetrics &b);
inline void publish_display(ui_coordinates::DisplayMetrics value) {
    std::lock_guard lock(display_mutex);
    if(!same_display(value,current_display))successful_presents={};
    current_display=value;
}
inline ui_coordinates::DisplayMetrics display() {
    std::lock_guard lock(display_mutex);return current_display;
}
inline ui_coordinates::CanvasSpace space() { return ui_coordinates::make_canvas(display()); }
inline bool same_display(const ui_coordinates::DisplayMetrics &a,const ui_coordinates::DisplayMetrics &b) {
    return a.revision==b.revision && a.client_width==b.client_width && a.client_height==b.client_height &&
        a.drawable_width==b.drawable_width && a.drawable_height==b.drawable_height;
}
inline void reset_presented() { std::lock_guard lock(display_mutex);successful_presents={}; }
// Render-completion owner only. Admission/submission never certifies a picture.
inline void record_presented(PresentTicket ticket,bool success) {
    std::lock_guard lock(display_mutex);
    if(!ticket.frame || !ticket.owner_epoch || ticket.revision!=current_display.revision)return;
    auto it=std::find(successful_presents.begin(),successful_presents.end(),ticket);
    if(!success) {if(it!=successful_presents.end())*it={};return;}
    if(it==successful_presents.end())successful_presents[present_cursor++%successful_presents.size()]=ticket;
}
inline bool presented(std::uint64_t frame,std::uint64_t revision,std::uint64_t owner_epoch,Layer layer=Layer::modal) {
    std::lock_guard lock(display_mutex);
    if(!frame || !owner_epoch || revision!=current_display.revision)return false;
    return std::find(successful_presents.begin(),successful_presents.end(),PresentTicket{frame,revision,owner_epoch,layer})!=successful_presents.end();
}
inline bool valid_bounds(const ui_coordinates::CanvasSpace &s,ui_coordinates::RectD r) {
    return std::isfinite(r.left) && std::isfinite(r.top) && std::isfinite(r.right) && std::isfinite(r.bottom) &&
        r.left>=0 && r.top>=0 && r.left<r.right && r.top<r.bottom && r.right<=s.width && r.bottom<=s.height;
}
inline bool valid_hud_bounds(const ui_coordinates::CanvasSpace &s,ui_coordinates::RectD r) {
    // Covers the original 16-bit GS coordinate lanes plus bounded profile
    // offsets, without accepting unbounded/infinite offscreen geometry.
    constexpr double margin=8192.0;
    return ui_coordinates::valid(r) && r.left>=-margin && r.top>=-margin &&
        r.right<=s.width+margin && r.bottom<=s.height+margin;
}
inline bool valid(const Canvas &c) {
    if(!ui_coordinates::valid(c.space) || !c.frame || !c.owner_epoch ||
       (c.layer!=Layer::hud && c.layer!=Layer::modal) ||
       (c.authored_hud_base && (c.layer!=Layer::hud || !c.fills.empty() || !c.glyphs.empty())) ||
       c.fills.size()>1024 || c.glyphs.size()>2048 || c.images.size()>256 ||
       (c.fills.empty() && c.glyphs.empty() && c.images.empty()))return false;
    for(const auto &f:c.fills)if(!valid_bounds(c.space,f.bounds))return false;
    for(const auto &q:c.glyphs)
        if(!std::isfinite(q.tile_size) || q.tile_size<=0 ||
           !valid_bounds(c.space,{q.x,q.y,q.x+q.tile_size,q.y+q.tile_size}))return false;
    std::uint64_t image_pixels=0;
    for(const auto &q:c.images) {
        if(!q.width || !q.height || q.width>4096 || q.height>4096 ||
           std::uint64_t(q.width)*q.height!=q.pixels.size())return false;
        if(q.aperture_clip ? (c.layer!=Layer::hud || !valid_hud_bounds(c.space,q.bounds))
                           : !valid_bounds(c.space,q.bounds))return false;
        if(q.sampling!=ImageSampling::area && q.sampling!=ImageSampling::nearest)return false;
        if(hud_anchor_bits(q.hud_anchor)==(3u<<image_anchor_shift))return false;
        if(q.source_uv) {
            const auto uv=*q.source_uv;
            if(!std::isfinite(uv.left) || !std::isfinite(uv.top) || !std::isfinite(uv.right) || !std::isfinite(uv.bottom) ||
               uv.left==uv.right || uv.top==uv.bottom ||
               std::min(uv.left,uv.right)<0 || std::max(uv.left,uv.right)>q.width ||
               std::min(uv.top,uv.bottom)<0 || std::max(uv.top,uv.bottom)>q.height)return false;
        }
        image_pixels+=q.pixels.size();
    }
    if(image_pixels>4*1024*1024)return false;
    return true;
}
using Submit = bool (*)(const Canvas &);
inline std::atomic<Submit> submitter{nullptr};
inline void install(Submit fn) { submitter.store(fn,std::memory_order_release); }
inline bool available() { return submitter.load(std::memory_order_acquire)!=nullptr; }
inline bool submit(const Canvas &c) {
    const auto fn=submitter.load(std::memory_order_acquire);
    return fn && valid(c) && fn(c);
}

// The vertex/fragment pipeline reads this 48-byte immutable record. Its bounds
// are modern logical positions; physical edge coverage is evaluated on GPU.
struct Draw {
    float left{},top{},right{},bottom{};
    std::uint32_t rgba{},side{},offset{},reserved{}; // side=0 fill, else24/96
    float u0{},v0{},u1{},v1{};
    bool operator==(const Draw &other) const {
        using Words=std::array<std::uint32_t,12>;
        return std::bit_cast<Words>(*this)==std::bit_cast<Words>(other);
    }
};
static_assert(sizeof(Draw)==48);
// The retained picture supplies its *resolved* integer scene rectangle at
// render encoding. HUD bounds were authored on the full-window 1080-high
// canvas: preserve each image's horizontal anchor and its vertical position
// in the fitted picture, with uniform scale from fitted height. Right is the
// existing default; modal/window UI keeps the drawable.
// Native scene fitting is centered and trims at most one axis. Pass that
// exact trim in firstInstance; this avoids mutating in-flight layer buffers.
struct FittedViewport { int x{},y{},width{},height{}; };
inline constexpr unsigned draw_index_bits=12;
inline constexpr unsigned trim_bits=15;
inline constexpr unsigned letterbox_bit=1u<<(draw_index_bits+trim_bits);
static_assert(1024+2048+256 < (1u<<draw_index_bits));
inline std::optional<std::uint32_t> hud_fitted_instances(ui_coordinates::DisplayMetrics window,
                                                        FittedViewport fit) noexcept {
    if(!ui_coordinates::valid(window) || fit.width<=0 || fit.height<=0 ||
       fit.width>window.drawable_width || fit.height>window.drawable_height)return {};
    const unsigned dx=window.drawable_width-fit.width, dy=window.drawable_height-fit.height;
    if((dx && dy) || fit.x!=int(dx/2) || fit.y!=int(dy/2) || (dx|dy)>=(1u<<trim_bits))return {};
    return ((dx|dy)<<draw_index_bits) | (dy ? letterbox_bit : 0u);
}
struct Packet {
    ui_coordinates::CanvasSpace space;
    std::uint64_t frame{},owner_epoch{};
    std::vector<Draw> draws;
    std::vector<std::uint32_t> atlas;
    Layer layer=Layer::modal;
    bool authored_hud_base=false;
};
// Copies even the high-detail tile bytes: no catalog pointer survives a draw
// admission. Exact identity/content deduplication is local to this packet.
inline bool encode(const Canvas &c,Packet &out) {
    if(!valid(c))return false;
    Packet next;next.space=c.space;next.frame=c.frame;next.owner_epoch=c.owner_epoch;next.layer=c.layer;
    next.authored_hud_base=c.authored_hud_base;
    next.draws.reserve(c.fills.size()+c.images.size()+c.glyphs.size());
    for(const auto &f:c.fills)next.draws.push_back({float(f.bounds.left),float(f.bounds.top),
        float(f.bounds.right),float(f.bounds.bottom),f.rgba,0,0,0});
    for(const auto &q:c.images) {
        const auto offset=unsigned(next.atlas.size());
        next.atlas.insert(next.atlas.end(),q.pixels.begin(),q.pixels.end());
        const auto uv=q.source_uv.value_or(ui_coordinates::RectD{0,0,double(q.width),double(q.height)});
        next.draws.push_back({float(q.bounds.left),float(q.bounds.top),float(q.bounds.right),float(q.bounds.bottom),
            q.rgba,0x80000000u|(q.sampling==ImageSampling::nearest?0x40000000u:0u)|
                hud_anchor_bits(q.hud_anchor)|q.width,offset,q.height,
            float(uv.left),float(uv.top),float(uv.right),float(uv.bottom)});
    }
    struct Tile {const native_ui::Glyph *glyph;unsigned offset;std::uint64_t hint;};
    std::vector<Tile> tiles;
    for(const auto &q:c.glyphs) {
        const bool high=bool(q.glyph.high);
        // Identity is cheap for catalog glyphs. Check the content hint only
        // once on a miss; it rejects candidates but cannot authorize sharing.
        auto it=tiles.end();
        std::uint64_t hint=0;
        if(high) it=std::find_if(tiles.begin(),tiles.end(),[&](const Tile &t) {
            return t.glyph->high==q.glyph.high;
        });
        if(it==tiles.end()) {
            if(high)hint=native_ui::high_glyph_hint(*q.glyph.high);
            it=std::find_if(tiles.begin(),tiles.end(),[&](const Tile &t) {
                if(bool(t.glyph->high)!=high)return false;
                return high ? t.hint==hint && *t.glyph->high==*q.glyph.high : t.glyph->alpha4==q.glyph.alpha4;
            });
        }
        unsigned offset;
        if(it!=tiles.end())offset=it->offset;
        else {
            offset=unsigned(next.atlas.size());tiles.push_back({&q.glyph,offset,hint});
            native_ui::append_glyph_words(next.atlas,q.glyph);
        }
        const auto side=high?96u:24u;
        next.draws.push_back({float(q.x),float(q.y),float(q.x+q.tile_size),float(q.y+q.tile_size),
            q.rgba,side,offset,0,0,0,float(side),float(side)});
    }
    // Every bind group has a valid nonempty storage binding, including a page
    // that contains only vector plates. No shader reads this padding as ink.
    if(next.atlas.empty())next.atlas.push_back(0);
    out=std::move(next);return true;
}

// The real GIF draw and display circuit use the same GS RGB owner units.
// CT24 and CT32 share the visible RGB, but unrelated formats and strides
// cannot certify that the authored field layer belongs on this picture.
struct ColorBank {
    std::uint32_t bp{}, bw{}, psm{};
    static ColorBank from_frame(std::uint64_t frame) noexcept {
        return {std::uint32_t(frame&0x1ffu)*32u,std::uint32_t(frame>>16&63u),std::uint32_t(frame>>24&63u)};
    }
    bool valid() const noexcept {return bw && bw<=63 && psm<=1;}
    bool same_rgb(const ColorBank &other) const noexcept {
        return valid() && other.valid() && bp==other.bp && bw==other.bw;
    }
};
// Render-owner state. Modal and unclassified HUD use exact source frames.
// An authenticated field handoff can retain the displayed bank's HUD while
// fresh field work builds the other bank. Repeats never sample pending draws.
template<class Image> class Pictures {
public:
    bool can_stage(Layer layer,std::uint64_t frame) const {
        if(!frame || frame<=last_frame_ || (layer!=Layer::hud && layer!=Layer::modal))return false;
        const auto &slot=pending_[layer==Layer::hud?0:1];
        return !slot || slot->packet.frame<=frame;
    }
    bool stage(std::shared_ptr<Image> layer) {
        if(!layer || !can_stage(layer->packet.layer,layer->packet.frame))return false;
        const unsigned index=layer->packet.layer==Layer::hud?0:1;
        // A same-picture extension of the staged base retains its actual GIF
        // proof. A different source, epoch or base must attest again.
        if(!index && (!pending_[0] || pending_[0]->packet.frame!=layer->packet.frame ||
           pending_[0]->packet.owner_epoch!=layer->packet.owner_epoch ||
           pending_[0]->packet.space!=layer->packet.space ||
           pending_[0]->packet.authored_hud_base!=layer->packet.authored_hud_base)) hud_bank_={};
        pending_[index]=std::move(layer);return true;
    }
    // Only the unsealed HUD candidate may be extended. Shown layers are
    // deliberately inaccessible here: GPU jobs can still own their buffers.
    Image *pending_hud(const Packet &next) {
        const auto &slot=pending_[0];
        if(next.layer!=Layer::hud || !slot || next.frame<=last_frame_)return nullptr;
        const auto &old=slot->packet;
        if(old.frame!=next.frame || old.owner_epoch!=next.owner_epoch || old.space!=next.space ||
           old.authored_hud_base!=next.authored_hud_base)return nullptr;
        if(old.draws.size()>=next.draws.size() || old.atlas.size()>next.atlas.size() ||
           !std::equal(old.draws.begin(),old.draws.end(),next.draws.begin()) ||
           !std::equal(old.atlas.begin(),old.atlas.end(),next.atlas.begin()))return nullptr;
        return slot.get();
    }
    // Only the render-side receipt of an authenticated, retired XYZ3 can
    // supply its FRAME target. Do not guess from the producer's live scene.
    void observe_authored_hud_bank(std::uint64_t frame,std::uint64_t epoch,ui_coordinates::DisplayMetrics display,ColorBank bank) noexcept {
        const auto &p=pending_[0];
        if(!p || !p->packet.authored_hud_base || p->packet.frame!=frame ||
           p->packet.owner_epoch!=epoch || !same_display(p->packet.space.display,display) || !bank.valid() || hud_bank_.conflict)return;
        if(hud_bank_.target.valid() && !hud_bank_.target.same_rgb(bank)) hud_bank_.conflict=true;
        else hud_bank_.target=bank;
    }
    // A real original field draw can preserve the other bank's retired
    // canvas. Its own bank is overwritten by that draw and cannot keep an
    // older native layer. Source adjacency concerns seals, not canvas age:
    // scanout may hold one unchanged bank across several fresh field sources.
    bool keep_encounter_fallback_ordered(std::uint64_t frame,std::uint64_t epoch,
                                         ui_coordinates::DisplayMetrics display,ColorBank bank) noexcept {
        if(!adjacent(frame) || !field_epoch_ || field_epoch_!=epoch ||
           !same_display(field_display_,display))return false;
        if(!fallback_.frame)fallback_.frame=frame,fallback_.epoch=epoch,fallback_.display=display;
        if(fallback_.frame!=frame || fallback_.epoch!=epoch ||
           !same_display(fallback_.display,display) || !bank.valid() ||
           (fallback_.bank.target.valid() && !fallback_.bank.target.same_rgb(bank)))
            fallback_.bank.conflict=true;
        else fallback_.bank.target=bank;
        return true;
    }
    void seal(std::uint64_t frame,ColorBank scanout={}) {
        if(frame && frame==last_frame_)return; // same retained source
        reset_presented();
        std::array<HeldHud,3> candidates{{
            {std::move(shown_[0]),std::exchange(shown_hud_bank_,ColorBank{})},
            {std::move(deferred_hud_),std::exchange(deferred_bank_,ColorBank{})},
            {}}};
        shown_={};field_epoch_=0;field_display_={};
        const auto fallback=std::exchange(fallback_,Fallback{});
        const bool exact_hud=frame && pending_[0] && pending_[0]->packet.frame==frame;
        const bool native=exact_hud && pending_[0]->packet.authored_hud_base &&
            !hud_bank_.conflict && hud_bank_.target.valid() && scanout.valid();
        const bool original=adjacent(frame) && fallback.frame==frame &&
            !fallback.bank.conflict && fallback.bank.target.valid() && scanout.valid();
        if(exact_hud && !native) {
            // Generic HUD and an accepted canvas without a usable target
            // receipt retain their established exact-frame behavior. They
            // do not certify a retained field-bank lifetime.
            shown_[0]=std::move(pending_[0]);
        } else if(native || original) {
            const auto epoch=native ? pending_[0]->packet.owner_epoch : fallback.epoch;
            const auto display=native ? pending_[0]->packet.space.display : fallback.display;
            // Preserve the authenticated field owner even after original
            // writes replace both cached native canvases. Otherwise the
            // next original sprite could be promoted to an unbanked layer.
            field_epoch_=epoch;field_display_=display;
            const bool same_fallback=fallback.frame==frame && fallback.epoch==epoch &&
                same_display(fallback.display,display);
            for(unsigned i=0;i<2;++i) {
                auto &old=candidates[i];
                if(!adjacent(frame) || !retained_owner(old.layer,old.bank,epoch,display) ||
                   (same_fallback && (fallback.bank.conflict || old.bank.same_rgb(fallback.bank.target))) ||
                   (native && old.bank.same_rgb(hud_bank_.target)))old={};
            }
            if(native)candidates[2]={std::move(pending_[0]),hud_bank_.target};
            // This is bounded source handoff, not a framebuffer cache. Keep
            // the newest certified payload for scanout and the newest other
            // candidate only. Never infer content for an unobserved bank.
            const auto newest=[&](bool selected)->const HeldHud* {
                const HeldHud *result=nullptr;
                for(const auto &candidate:candidates) {
                    if(!candidate.layer || candidate.bank.same_rgb(scanout)!=selected)continue;
                    if(!result || candidate.layer->packet.frame>result->layer->packet.frame)result=&candidate;
                }
                return result;
            };
            if(const auto *selected=newest(true)) {
                shown_[0]=selected->layer;shown_hud_bank_=selected->bank;
            }
            if(const auto *other=newest(false)) {
                deferred_hud_=other->layer;deferred_bank_=other->bank;
            }
        }
        if(!pending_[0] || !frame || pending_[0]->packet.frame<=frame) {
            pending_[0].reset();
            hud_bank_={};
        }
        if(frame && pending_[1] && pending_[1]->packet.frame==frame)shown_[1]=std::move(pending_[1]);
        if(pending_[1] && (!frame || pending_[1]->packet.frame<=frame))pending_[1].reset();
        last_frame_=frame;
    }
    std::array<std::shared_ptr<const Image>,2> shown(ui_coordinates::DisplayMetrics current) const {
        std::array<std::shared_ptr<const Image>,2> result{};
        for(unsigned i=0;i<2;++i)if(shown_[i] && same_display(shown_[i]->packet.space.display,current))result[i]=shown_[i];
        return result;
    }
    void reset() {
        pending_={};shown_={};last_frame_=0;
        hud_bank_={};fallback_={};field_epoch_=0;field_display_={};
        deferred_hud_.reset();deferred_bank_={};shown_hud_bank_={};
        // Surface format changes can discard the retained layers without a
        // resize or a new source frame. Their click proofs expire here too.
        reset_presented();
    }
private:
    std::uint64_t last_frame_{};
    std::array<std::shared_ptr<Image>,2> pending_{},shown_{};
    struct BankProof {ColorBank target{};bool conflict=false;} hud_bank_;
    struct Fallback {
        std::uint64_t frame{},epoch{};
        ui_coordinates::DisplayMetrics display{};
        BankProof bank{};
    } fallback_;
    struct HeldHud {std::shared_ptr<Image> layer;ColorBank bank;};
    std::shared_ptr<Image> deferred_hud_;
    ColorBank deferred_bank_{},shown_hud_bank_{};
    std::uint64_t field_epoch_{};
    ui_coordinates::DisplayMetrics field_display_{};
    bool adjacent(std::uint64_t frame) const noexcept {
        return last_frame_ && frame>last_frame_ && frame-last_frame_==1;
    }
    static bool retained_owner(const std::shared_ptr<Image> &layer,ColorBank bank,
                                std::uint64_t epoch,ui_coordinates::DisplayMetrics display) noexcept {
        return layer && layer->packet.authored_hud_base && bank.valid() &&
            layer->packet.owner_epoch==epoch && same_display(layer->packet.space.display,display);
    }
};
} // namespace at1::window_ui
