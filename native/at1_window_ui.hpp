#pragma once
// Native window layout and owned draw payload. Original GS canvases are a
// separate source adapter; no framebuffer/scissor or game aspect enters here.
#include "at1_ui_coordinates.hpp"
#include "at1_ui_layout_data.hpp"
#include "at1_native_ui.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>
#include <stdexcept>
#include <initializer_list>
#include <utility>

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
// Publication shares a read-only allocation; a producer modifying a copied
// canvas detaches first. No ImageQuad pixel allocation is recopied by encode.
class Pixels {
    using Words=std::vector<std::uint32_t>;
    std::shared_ptr<Words> words_;
    static const Words &empty_words() {static const Words empty;return empty;}
    const Words &read() const {return words_?*words_:empty_words();}
    Words &write() {
        if(!words_)words_=std::make_shared<Words>();
        else if(words_.use_count()!=1)words_=std::make_shared<Words>(*words_);
        return *words_;
    }
public:
    Pixels()=default;
    Pixels(std::initializer_list<std::uint32_t> v):words_(std::make_shared<Words>(v)){}
    Pixels(Words v):words_(std::make_shared<Words>(std::move(v))){}
    std::shared_ptr<const Words> owner() const {return words_;}
    std::size_t size() const {return read().size();}
    bool empty() const {return read().empty();}
    const std::uint32_t *data() const {return read().data();}
    const auto &operator[](std::size_t i) const {return read()[i];}
    auto &operator[](std::size_t i) {return write()[i];}
    const auto &front() const {return read().front();}
    const auto &back() const {return read().back();}
    auto begin() const {return read().begin();}
    auto end() const {return read().end();}
    void reserve(std::size_t n) {write().reserve(n);}
    void resize(std::size_t n) {write().resize(n);}
    void assign(std::size_t n,std::uint32_t v) {write().assign(n,v);}
    template<class It> void assign(It a,It b) {write().assign(a,b);}
    void push_back(std::uint32_t v) {write().push_back(v);}
    void pop_back() {write().pop_back();}
    void clear() {words_.reset();}
    bool operator==(const Pixels &other) const {return words_==other.words_ || read()==other.read();}
    bool operator==(const Words &other) const {return read()==other;}
};

struct ImageQuad {
    ui_coordinates::RectD bounds;
    std::uint32_t width{},height{};
    Pixels pixels; // shared immutable straight-alpha RGBA8 source texels after publication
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
    unsigned encounter_base_draws=0; // exact initial image instances of the retail encounter gauge
};
struct PresentTicket {
    std::uint64_t frame{},revision{},owner_epoch{};
    Layer layer=Layer::modal;
    bool operator==(const PresentTicket &) const = default;
};
// A writer serializes resize and layer receipts. Readers keep using the
// last complete publication if its successor writer is suspended. Payload
// words are atomic because a reader can span two replacements of a slot.
template<std::size_t N>
class PublishedDisplayWords {
    using Words=std::array<std::uint64_t,N>;
    std::array<std::array<std::atomic<std::uint64_t>,N>,2> slots_{};
    std::atomic<std::uint64_t> version_{};
public:
    std::uint64_t version() const noexcept {return version_.load(std::memory_order_acquire);}
    void publish(const Words &words) noexcept {
        const auto next=version_.load(std::memory_order_relaxed)+1;
        auto &slot=slots_[next&1];
        for(std::size_t i=0;i<N;++i)slot[i].store(words[i]);
        version_.store(next);
    }
    Words read(std::uint64_t &observed) const noexcept {
        Words result;
        do {
            observed=version_.load();
            const auto &slot=slots_[observed&1];
            for(std::size_t i=0;i<N;++i)result[i]=slot[i].load();
        } while(observed!=version_.load());
        return result;
    }
};
static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
inline std::mutex display_mutex;
inline ui_coordinates::DisplayMetrics current_display{}; // writer only
inline PublishedDisplayWords<3> viewport;
inline PublishedDisplayWords<6> visible_layers;
inline ui_coordinates::DisplayMetrics display() {
    thread_local ui_coordinates::DisplayMetrics cached;
    thread_local std::uint64_t observed{};
    if(viewport.version()!=observed) {
        const auto words=viewport.read(observed);
        const auto client=std::bit_cast<std::array<int,2>>(words[0]);
        const auto drawable=std::bit_cast<std::array<int,2>>(words[1]);
        cached={client[0],client[1],drawable[0],drawable[1],words[2]};
    }
    return cached;
}
inline void publish_display(ui_coordinates::DisplayMetrics value) {
    std::lock_guard lock(display_mutex);
    if(value==current_display)return;
    current_display=value;
    visible_layers.publish({});
    viewport.publish({std::bit_cast<std::uint64_t>(std::array{value.client_width,value.client_height}),
                      std::bit_cast<std::uint64_t>(std::array{value.drawable_width,value.drawable_height}),
                      value.revision});
}
inline ui_coordinates::CanvasSpace space() { return ui_coordinates::make_canvas(display()); }
inline bool same_display(const ui_coordinates::DisplayMetrics &a,const ui_coordinates::DisplayMetrics &b) {
    return a==b;
}
inline void reset_presented() {
    std::lock_guard lock(display_mutex);
    visible_layers.publish({});
}
// The two layer receipts belong to one successful complete image.
inline void commit_presented(const std::array<PresentTicket,2> &tickets,bool success) {
    if(!success)return;
    std::lock_guard lock(display_mutex);
    std::array<std::uint64_t,6> words{};
    for(unsigned i=0;i<tickets.size();++i) {
        const auto &ticket=tickets[i];
        if(ticket.frame && ticket.owner_epoch && ticket.revision==current_display.revision &&
           static_cast<unsigned>(ticket.layer)==i) {
            words[3*i]=ticket.frame;
            words[3*i+1]=ticket.revision;
            words[3*i+2]=ticket.owner_epoch;
        }
    }
    visible_layers.publish(words);
}
inline bool presented(std::uint64_t frame,std::uint64_t revision,std::uint64_t owner_epoch,Layer layer=Layer::modal) {
    const auto i=static_cast<unsigned>(layer);
    if(i>=2 || !frame || !owner_epoch)return false;
    std::uint64_t version{};
    const auto words=visible_layers.read(version);
    return words[3*i]==frame && words[3*i+1]==revision && words[3*i+2]==owner_epoch;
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
inline bool valid_image(const ImageQuad &q,const ui_coordinates::CanvasSpace &space,Layer layer) {
    if(!q.width || !q.height || q.width>4096 || q.height>4096 ||
       std::uint64_t(q.width)*q.height!=q.pixels.size())return false;
    if(q.aperture_clip ? (layer!=Layer::hud || !valid_hud_bounds(space,q.bounds))
                       : !valid_bounds(space,q.bounds))return false;
    if(q.sampling!=ImageSampling::area && q.sampling!=ImageSampling::nearest)return false;
    if(hud_anchor_bits(q.hud_anchor)==(3u<<image_anchor_shift))return false;
    if(q.source_uv) {
        const auto uv=*q.source_uv;
        if(!std::isfinite(uv.left) || !std::isfinite(uv.top) || !std::isfinite(uv.right) || !std::isfinite(uv.bottom) ||
           uv.left==uv.right || uv.top==uv.bottom ||
           std::min(uv.left,uv.right)<0 || std::max(uv.left,uv.right)>q.width ||
           std::min(uv.top,uv.bottom)<0 || std::max(uv.top,uv.bottom)>q.height)return false;
    }
    return true;
}
inline bool valid(const Canvas &c) {
    if(!ui_coordinates::valid(c.space) || !c.frame || !c.owner_epoch ||
       (c.layer!=Layer::hud && c.layer!=Layer::modal) ||
       (c.authored_hud_base && (c.layer!=Layer::hud || !c.fills.empty() || !c.glyphs.empty())) ||
       (c.encounter_base_draws && (!c.authored_hud_base || c.encounter_base_draws<2 ||
        c.encounter_base_draws>3 || c.encounter_base_draws>c.images.size())) ||
       c.fills.size()>1024 || c.glyphs.size()>2048 || c.images.size()>256 ||
       (c.fills.empty() && c.glyphs.empty() && c.images.empty()))return false;
    for(const auto &f:c.fills)if(!valid_bounds(c.space,f.bounds))return false;
    for(const auto &q:c.glyphs)
        if(!std::isfinite(q.tile_size) || q.tile_size<=0 ||
           !valid_bounds(c.space,{q.x,q.y,q.x+q.tile_size,q.y+q.tile_size}))return false;
    std::uint64_t image_pixels=0;
    for(const auto &q:c.images) {
        if(!valid_image(q,c.space,c.layer))return false;
        image_pixels+=q.pixels.size();
    }
    if(image_pixels>4*1024*1024)return false;
    return true;
}
using Publish = bool (*)(Canvas);
inline std::atomic<Publish> submitter{nullptr};
inline void install(Publish fn) { submitter.store(fn,std::memory_order_release); }
inline bool available() { return submitter.load(std::memory_order_acquire)!=nullptr; }
inline bool submit(Canvas c) {
    const auto fn=submitter.load(std::memory_order_acquire);
    return fn && valid(c) && fn(std::move(c));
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
// An atlas is an ordered set of immutable blocks, not a flattened CPU image.
// Draw offsets remain word offsets in the same shader ABI. Stable blocks are
// shared across HUD appends and sealed pictures; only dirty suffixes are sent.
class Atlas {
    using Words=std::vector<std::uint32_t>;
    struct Block {
        std::size_t offset;
        std::shared_ptr<const Words> words;
    };
    std::vector<Block> blocks_;
    const Words *at_offset(std::size_t offset) const {
        const auto it=std::ranges::lower_bound(blocks_,offset,{},&Block::offset);
        return it!=blocks_.end() && it->offset==offset ? it->words.get() : nullptr;
    }
    std::size_t words_{};
public:
    std::size_t size() const noexcept {return words_;}
    bool empty() const noexcept {return !words_;}
    void append(std::shared_ptr<const Words> block) {
        if(!block || block->empty())return;
        const auto count=block->size();
        blocks_.push_back({words_,std::move(block)});words_+=count;
    }
    void append(Words block) {append(std::make_shared<const Words>(std::move(block)));}
    void append(const Atlas &tail) {
        blocks_.reserve(blocks_.size()+tail.blocks_.size());
        for(const auto &block:tail.blocks_)blocks_.push_back({words_+block.offset,block.words});
        words_+=tail.words_;
    }
    void pop_back() noexcept {
        words_=blocks_.back().offset;
        blocks_.pop_back();
    }
    bool prefix_of(const Atlas &next) const {
        if(words_>next.words_)return false;
        // The encoder's block order is deterministic. A block identity is an
        // exact proof; only independently produced blocks need byte comparison.
        std::size_t ai=0,bi=0,a=0,b=0;
        while(ai<blocks_.size()) {
            const auto &x=blocks_[ai].words,&y=next.blocks_[bi].words;
            const auto n=std::min(x->size()-a,y->size()-b);
            if(!(x==y && a==b) && !std::equal(x->begin()+a,x->begin()+a+n,y->begin()+b))return false;
            a+=n;b+=n;
            if(a==x->size()){++ai;a=0;}
            if(b==y->size()){++bi;b=0;}
        }
        return true;
    }
    // Each encoded image or interned glyph starts at an immutable block.
    // Packing an earlier draw differently can move that block without changing its texels.
    bool same_block(std::size_t offset,const Atlas &other,std::size_t other_offset) const {
        const auto *a=at_offset(offset),*b=other.at_offset(other_offset);
        return a && b && (a==b || *a==*b);
    }
    bool operator==(const Atlas &other) const {return words_==other.words_ && prefix_of(other);}
    template<class Visit> void visit(std::size_t first,Visit write) const {
        for(const auto &[offset,block]:blocks_) {
            if(first<offset+block->size()) {
                const auto begin=std::max(offset,first);
                write(begin,std::span<const std::uint32_t>(*block).subspan(begin-offset));
            }
        }
    }
    // CPU reference/test serialization. The live renderer never flattens.
    Words flatten() const {
        Words result;result.reserve(words_);
        visit(0,[&](std::size_t,std::span<const std::uint32_t> block){result.insert(result.end(),block.begin(),block.end());});
        return result;
    }
    std::uint32_t operator[](std::size_t at) const {
        for(const auto &[offset,block]:blocks_) {
            if(at<block->size())return (*block)[at];
            at-=block->size();
        }
        throw std::out_of_range("window atlas word");
    }
};
struct Packet {
    ui_coordinates::CanvasSpace space;
    std::uint64_t frame{},owner_epoch{};
    std::vector<Draw> draws;
    Atlas atlas;
    Layer layer=Layer::modal;
    bool authored_hud_base=false;
    unsigned encounter_base_draws=0;
};
// Rendering takes an owned encoded candidate. HUD accumulation and retained
// pictures use this same representation; source Canvases are not retained.
using Submit = bool (*)(Packet);
inline void append_image(Packet &packet,const ImageQuad &q) {
    const auto offset=unsigned(packet.atlas.size());
    const auto uv=q.source_uv.value_or(ui_coordinates::RectD{0,0,double(q.width),double(q.height)});
    packet.draws.push_back({float(q.bounds.left),float(q.bounds.top),float(q.bounds.right),float(q.bounds.bottom),
        q.rgba,0x80000000u|(q.sampling==ImageSampling::nearest?0x40000000u:0u)|
            hud_anchor_bits(q.hud_anchor)|q.width,offset,q.height,
        float(uv.left),float(uv.top),float(uv.right),float(uv.bottom)});
    try {packet.atlas.append(q.pixels.owner());}
    catch (...) {packet.draws.pop_back();throw;}
}
// Share image allocations with the source canvas; snapshot glyph words once
// per distinct tile, since an external font provider may own mutable bytes.
inline bool encode(const Canvas &c,Packet &out) {
    if(!valid(c))return false;
    Packet next;next.space=c.space;next.frame=c.frame;next.owner_epoch=c.owner_epoch;next.layer=c.layer;
    next.authored_hud_base=c.authored_hud_base;
    next.encounter_base_draws=c.encounter_base_draws;
    next.draws.reserve(c.fills.size()+c.images.size()+c.glyphs.size());
    for(const auto &f:c.fills)next.draws.push_back({float(f.bounds.left),float(f.bounds.top),
        float(f.bounds.right),float(f.bounds.bottom),f.rgba,0,0,0});
    for(const auto &q:c.images)append_image(next,q);
    native_ui::GlyphIndex interner(c.glyphs.size());
    std::vector<unsigned> offsets;
    offsets.reserve(c.glyphs.size());
    for(const auto &q:c.glyphs) {
        const bool high=bool(q.glyph.high);
        const auto index=interner.intern(q.glyph);
        if(index==offsets.size()) {
            offsets.push_back(unsigned(next.atlas.size()));
            std::vector<std::uint32_t> tile;
            native_ui::append_glyph_words(tile,q.glyph);
            next.atlas.append(std::move(tile));
        }
        const auto offset=offsets[index];
        const auto side=high?96u:24u;
        next.draws.push_back({float(q.x),float(q.y),float(q.x+q.tile_size),float(q.y+q.tile_size),
            q.rgba,side,offset,0,0,0,float(side),float(side)});
    }
    // Every bind group has a valid nonempty storage binding, including a page
    // that contains only vector plates. No shader reads this padding as ink.
    if(next.atlas.empty())next.atlas.append(std::vector<std::uint32_t>{0});
    out=std::move(next);return true;
}

// Render-owner state. A new source picture consumes only its own pending draw;
// a source without a draw clears the prior page. Repeats never sample pending.
template<class Image> class Pictures {
public:
    bool can_stage(Layer layer,std::uint64_t frame) const {
        if(!frame || frame<=last_frame_ || (layer!=Layer::hud && layer!=Layer::modal))return false;
        const auto &slot=pending_[layer==Layer::hud?0:1];
        return !slot || slot->packet.frame<=frame;
    }
    bool stage(std::shared_ptr<Image> layer) {
        if(!layer || !can_stage(layer->packet.layer,layer->packet.frame))return false;
        pending_[layer->packet.layer==Layer::hud?0:1]=std::move(layer);return true;
    }
    // Only the unsealed HUD candidate may be extended. Shown layers are
    // deliberately inaccessible here: GPU jobs can still own their buffers.
    Image *pending_hud(const Packet &next) {
        const auto &slot=pending_[0];
        if(next.layer!=Layer::hud || !slot || next.frame<=last_frame_)return nullptr;
        const auto &old=slot->packet;
        if(old.frame!=next.frame || old.owner_epoch!=next.owner_epoch || old.space!=next.space)return nullptr;
        if(old.draws.size()>=next.draws.size() || old.atlas.size()>next.atlas.size() ||
           !std::equal(old.draws.begin(),old.draws.end(),next.draws.begin()) ||
           !old.atlas.prefix_of(next.atlas))return nullptr;
        return slot.get();
    }
    void seal(std::uint64_t frame) {
        if(frame && frame==last_frame_)return; // same retained source
        // Move only ownership of sealed candidates. Actual screen receipts
        // advance separately on successful native presentation.
        shown_={};
        for(unsigned i=0;i<2;++i) {
            if(frame && pending_[i] && pending_[i]->packet.frame==frame)shown_[i]=std::move(pending_[i]);
            if(pending_[i] && (!frame || pending_[i]->packet.frame<=frame))pending_[i].reset();
        }
        last_frame_=frame;
    }
    std::array<std::shared_ptr<const Image>,2> shown(ui_coordinates::DisplayMetrics current) const {
        std::array<std::shared_ptr<const Image>,2> result{};
        for(unsigned i=0;i<2;++i)if(shown_[i] && same_display(shown_[i]->packet.space.display,current))result[i]=shown_[i];
        return result;
    }
    void reset() {
        pending_={};shown_={};last_frame_=0;
        // Surface format changes can discard the retained layers without a
        // resize or a new source frame. Their click proofs expire here too.
        reset_presented();
    }
private:
    std::uint64_t last_frame_{};
    std::array<std::shared_ptr<Image>,2> pending_{},shown_{};
};
} // namespace at1::window_ui
