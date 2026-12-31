#include "at1_retail_elf.hpp"
#include "at1_widescreen.hpp"
#include "at1_scene_visibility.hpp"
#include "at1_inventory_quantity.hpp"
#include "at1_item_sheet.hpp"
#include "at1_guest_source_ram.hpp"
#include "at1_crafting_pointer.hpp"
#include "at1_ui_owner.hpp"
#include "at1_encounter_hud.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_battle_hud.hpp"
#include "at1_battle_numbers_source.hpp"
#include "at1_scene_capture.hpp"
#include "at1_scene_registry.hpp"
#include "at1_effect_recipe_binding.hpp"
#include "at1_encounter_gauge.hpp"
#include "at1_hud_source.hpp"
#include "at1_ui_texture_source.hpp"
#include "at1_ui_screen.hpp"
#include "at1_effect_geometry.hpp"
#include "at1_title_captions.hpp"
#include "at1_dialogue_scene.hpp"
#include "at1_window_ui.hpp"
#include "ps2/memory.hpp"
#include "source_memory_revision.hpp"
#include "ps2/fpu.hpp"
#include "ps2/mmi.hpp"
#include "at1_texture_manager.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>

namespace ps2::at1_widescreen {
namespace {
unsigned model_source_hash(std::span<const std::uint8_t> bytes) noexcept {
    unsigned hash=2166136261u;
    for (const auto byte:bytes) hash=(hash^byte)*16777619u;
    return hash;
}
using source_memory_revision::Proof;
struct ModelSource { unsigned address,size,hash; Proof proof=Proof::actor; };
constexpr ModelSource portrait_code{0x18bb2c,0x54,0xf4108ad7u,Proof::portrait};
constexpr ModelSource encounter_tint_code{0x11660c,0x5c,0x5e744ab7u,Proof::encounter_tint};
constexpr ModelSource encounter_layout_code{0x118b58,0x30,0xda0ee52du,Proof::encounter_layout};
constexpr ModelSource field_menu_encounter_code{0x2bf62c,0x18,0x6f1700b6u,Proof::encounter_layout};
constexpr ModelSource ordinary_field_footer_code{0x2bf64c,0x18,0x3b74e79bu,Proof::camp_footer};
constexpr unsigned encounter_tail_frame_bytes=2384;
constexpr ModelSource actor_projector_spans[]{
    {0x127a88,0x34,0x129902c6}, {0x127abc,0xd1c,0x24e95b9d},
    {0x128f2c,0x110,0x45e4394c}, {0x1af380,0x6c,0x63fc564b},
    {0x1b5034,0x28c,0x24710ec4},
};
static_assert([] {
    for (const auto span:actor_projector_spans)
        if (!source_memory_revision::covers_code(span.proof,span.address,span.size)) return false;
    for (const auto span:{portrait_code,encounter_tint_code,encounter_layout_code,field_menu_encounter_code,ordinary_field_footer_code})
        if (!source_memory_revision::covers_code(span.proof,span.address,span.size)) return false;
    return true;
}());

bool live_model_source_matches(ModelSource source) noexcept {
    return model_source_hash({ram_access_range(source.address,source.size),source.size})==source.hash;
}
bool match_model_source(ModelSource source,source_memory_revision::CachedCheck &cache) noexcept {
    return cache.matches(source_memory_revision::revision(ram_identity(),source.proof),[source] {
        return live_model_source_matches(source);
    });
}
constexpr auto actor_projector_bytes=[] {
    std::size_t count=0;
    for (const auto &span:actor_projector_spans) count+=span.size;
    return count;
}();

struct Witness { std::uint32_t pc, word; };
// Original words from the EXACT JP retail ELF, not USA/prototype addresses.
constexpr Witness witnesses[] = {
    {0x3424b0,0x46007e86},{0x3424b4,0},{0x3424b8,0},{0x3424bc,0x4613ad43},
    {0x3424c0,0},{0x3424c4,0},{0x3424c8,0x4613a503},{0x3424d0,0x0c0d07da},
    {0x1a24e4,0xc62000e8},{0x1a24e8,0x3c0e00a8},{0x1a24ec,0x25ce8814},
    {0x1a24f0,0xc5c10000},{0x1a24f4,0x46010002},{0x1a24f8,0xe6800090},
    {0x1a24fc,0xc62000e8},{0x1a2500,0x46010002},
    {0xa77b70,0x3f800000},{0xa77b74,0x44800000},{0xa77b78,0xc3a00000},{0xa77b7c,0xc4800000},
    {0xa78814,0x44800000},{0xa78818,0xc4800000},
    {0x10f784,0xfdae0008},{0x10f7bc,0xfdae0008},
    {0x1149ac,0xfdae0030},{0x114a00,0xfdae0040},
    {0x115c58,0xfd6e0030},{0x115c8c,0xfd6e0040},
    {0x11a110,0xfe6e0048},{0x11a1b0,0xfe710058},
    {0x114e98,0xfd8e0030},{0x114f14,0xfd8e0040},
    {0x120c90,0xfdf10048},{0x120c98,0xfdf00058},
    {0x131e28,0xfd8e0048},{0x131ed8,0xfd8e0058},
    {0x1329b4,0x7dcf0010},{0x1329c8,0x7dcf0010},
    {0x14d548,0x0280202d},{0x14d54c,0x0c044611},{0x14d550,0x0200282d},
    {0x14d554,0x0c041a53},{0x14d558,0x0280202d}
};
constexpr Witness encounter_witnesses[] = {
    {0x199a74,0x0c072b49},{0x199a78,0x24a5dd10}, // field caller and delay slot
    {0x1cae50,0x0c046418},{0x1cae54,0x0240202d}, // authenticated list invocation
    {0x1149ac,0xfdae0030},{0x114a00,0xfdae0040}, // original type-0 XYZ stores
};
bool original_witnesses(std::span<const std::uint8_t> elf, std::span<const Witness> sites) {
    // These sites are in the exact retail's file-backed PT_LOAD, not BSS.
    for (const auto &w : sites) {
        const std::size_t offset = w.pc - 0xff000;
        const auto source = std::uint32_t(elf[offset]) | (std::uint32_t(elf[offset+1])<<8) |
                            (std::uint32_t(elf[offset+2])<<16) | (std::uint32_t(elf[offset+3])<<24);
        if (source != w.word || ld32(w.pc) != w.word) return false;
    }
    return true;
}
} // namespace

bool Patch::bind_cold_boot(std::span<const std::uint8_t> elf, std::string &error) {
    return bind_cold_boot(RetailElf(elf), error);
}

bool Patch::bind_cold_boot(const RetailElf &source, std::string &error) {
    const auto elf = source.bytes();
    error.clear();
    if (enabled_) { error = "widescreen already bound; cold process required"; return false; }
    if (elf.empty()) {
        error = "widescreen requires exact SLPS-25604 retail ELF SHA-256"; return false;
    }
    if (!original_witnesses(elf,witnesses)) {
        error = "widescreen original ELF/RAM witness mismatch; bind before guest execution"; return false;
    }
    static_assert(actor_projector_bytes==std::tuple_size_v<decltype(actor_code_)>);
    std::size_t actor_offset=0;
    for (const auto &span:actor_projector_spans) {
        const auto offset=span.address-0xff000u; // authenticated file-backed PT_LOAD
        if (offset>=elf.size() || span.size>elf.size()-offset ||
            model_source_hash(elf.subspan(offset,span.size))!=span.hash ||
            std::memcmp(ram_access_range(span.address,span.size),elf.data()+offset,span.size)) {
            error="actor projector source mismatch";
            return false;
        }
        std::memcpy(actor_code_.data()+actor_offset,elf.data()+offset,span.size);
        actor_offset+=span.size;
    }
    // The retail bytes were just verified by the EE owner.
    (void)actor_code_match_.matches(source_memory_revision::revision(ram_identity(),Proof::actor),[] {return true;});
    encounter_native_bound_=original_witnesses(elf,encounter_witnesses);
    enabled_ = true;
    return true;
}

bool Patch::actor_code_matches() noexcept {
    return actor_code_match_.matches(source_memory_revision::revision(ram_identity(),Proof::actor),[this] {
        std::size_t offset=0;
        for (const auto span:actor_projector_spans) {
            if (std::memcmp(ram_access_range(span.address,span.size),actor_code_.data()+offset,span.size)) return false;
            offset+=span.size;
        }
        return true;
    });
}

bool Patch::bind_encounter_cold_boot(std::span<const std::uint8_t> elf, std::string &error) {
    return bind_encounter_cold_boot(RetailElf(elf), error);
}

bool Patch::bind_encounter_cold_boot(const RetailElf &source, std::string &error) {
    const auto elf = source.bytes();
    error.clear();
    if (encounter_native_bound_ || enabled_) {
        error = "encounter source already bound; cold process required"; return false;
    }
    if (!at1_encounter_hud::mounted_atlas()) {
        error = "installed AT_ENCOUNT atlas unavailable"; return false;
    }
    if (elf.empty() || !original_witnesses(elf,encounter_witnesses)) {
        error = "encounter requires exact SLPS-25604 retail ELF and original RAM witnesses"; return false;
    }
    encounter_native_bound_=true;
    return true;
}

void Patch::observe_projection_3d(const Cpu &) noexcept {
    projection_observed_ = true;
    if (!enabled_) return;
    ++hits_3d_;
    if (active_frame_) ++frame_scene_;
}

void Patch::observe_projection_2d(const Cpu &) noexcept {
    projection_observed_ = true;
    if (!enabled_) return;
    ++hits_2d_;
    if (active_frame_) ++frame_scene_;
}


namespace {
using at1_effect_recipe_binding::detail::Resources;
using at1_effect_recipe_binding::detail::hse_owner;
using at1_effect_recipe_binding::Refusal;
using scene_source::Matrix;
using scene_source::Vector;

template<class T> T read(std::uint64_t address) noexcept {
    const auto data = at1_effect_recipe_binding::detail::ram(address, sizeof(T));
    return data.empty() ? T{} : ram_detail::load_unchecked<T>(data.data());
}

struct BodyEnvelope {
    std::uint32_t registry{};
    std::shared_ptr<const Resources::HseAsset> animation;
    Resources::Slots slots{};
    std::array<int,4> orientation{};
    std::array<float,4> bounds{}; // min X/Y, max X/Y before actor scale
};

const std::array<float,4> *body_bounds(unsigned sprite,BodyEnvelope &cache) {
    const auto table=ld32(sprite+8);
    const auto resource=ld16(sprite+122);
    if (!cache.registry || ld16(cache.registry)!=resource || ld32(cache.registry+4)!=table)
        cache.registry=hse_owner(table,resource);
    if (!cache.registry) return nullptr;
    std::shared_ptr<const Resources::HseAsset> animation;
    auto refusal=Refusal::hse_owner;
    if (!Resources::snapshot_hse(cache.registry,table,read<std::int16_t>(sprite+124),animation,refusal)) return nullptr;
    const auto slots=read<Resources::Slots>(sprite+52);
    const std::array orientation{int(read<std::int16_t>(sprite+132)),int(read<std::int16_t>(sprite+134)),
                             int(read<std::int16_t>(sprite+136)),int(ld32(sprite+148)&6u)};
    if (animation==cache.animation && orientation==cache.orientation && slots==cache.slots) return &cache.bounds;
    ::at1::effect_recipe::Actor local;
    local.rotation=orientation[0];
    local.pivot_x=orientation[1];
    local.pivot_y=orientation[2];
    local.flags=orientation[3];
    auto minimum=std::array{INFINITY,INFINITY},maximum=std::array{-INFINITY,-INFINITY};
    // The camera fits the active body animation, independent of which
    // idle cel is visible. Attached and separately submitted effects never
    // reach this path. Decode each pose through its existing resource owner.
    for (unsigned cel=0;cel<animation->cel_count();++cel) {
        const auto pose=animation->select(cel,slots);
        if (!pose) continue;
        for (const auto &part:pose->parts) {
            const auto shape=::at1::effect_recipe::detail::projected_hse_instance(*pose,part,local,true,::at1::effect_trig::source);
            if (!shape) return nullptr;
            for (unsigned axis=0;axis<2;++axis) {
                const auto &v=axis ? shape->y : shape->x;
                const auto extent=std::abs(v[1])+std::abs(v[2]);
                minimum[axis]=std::min(minimum[axis],v[0]-extent);
                maximum[axis]=std::max(maximum[axis],v[0]+extent);
            }
        }
    }
    if (!(minimum[0]<maximum[0]) || !(minimum[1]<maximum[1])) return nullptr;
    cache.animation=std::move(animation);
    cache.slots=slots;
    cache.orientation=orientation;
    cache.bounds={minimum[0],minimum[1],maximum[0],maximum[1]};
    return &cache.bounds;
}

Vector transform_point(const Matrix &matrix,const Vector &point) noexcept {
    Vector out{};
    for (unsigned row=0;row<4;++row)
        out[row]=((matrix[0][row]*point[0]+matrix[1][row]*point[1])+matrix[2][row]*point[2])+matrix[3][row]*point[3];
    return out;
}

std::optional<Vector> body_anchor(unsigned actor) {
    // 1DB504 writes the camera-facing billboard's world translation.
    constexpr unsigned body_offset=28064;
    const auto body=actor+body_offset;
    auto anchor=read<Vector>(actor+29968);
    const auto link=ld32(body+256);
    if (link) {
        if (!at1_scene_capture::range(link,48)) return std::nullopt;
        const auto offset=read<Vector>(link+32);
        for (unsigned axis=0;axis<3;++axis) anchor[axis]+=offset[axis];
    }
    const auto offset=read<Vector>(body+240);
    for (unsigned axis=0;axis<3;++axis) anchor[axis]+=offset[axis];
    return anchor;
}
} // namespace

void Patch::fit_battle_camera(const Cpu &c) {
    namespace body=at1_scene_capture::battle_body;
    constexpr auto &chart=at1_scene_aperture;
    const auto x_scale=::at1::camera::active_x_scale();
    if (!enabled_ || !active_frame_ || frame_movies_ || x_scale>=::at1::camera::classic_x_scale) return;
    constexpr unsigned context=0xd01850,view_address=context+80;
    const auto battle=c.r[23].w[0],sp=c.r[29].w[0];
    if (c.r[30].w[0]!=context || c.r[20].w[0]!=view_address || battle!=ld32(0x863dd0) ||
        !at1_scene_capture::range(battle,body::first+body::slots*body::stride) || ld32(battle)!=context ||
        !at1_scene_capture::range(sp,192) || ld64(sp+184)!=0x1cf6b0) return;
    const auto view=read<Matrix>(view_address),projection=read<Matrix>(context+144);
    if (!scene_source::finite(view) || !scene_source::finite(projection) ||
        projection[0][0]<=0.f || projection[0][1]!=0.f || projection[1][0]!=0.f ||
        projection[0][3]!=0.f || projection[1][3]!=0.f) return;
    static std::array<BodyEnvelope,body::slots> cache;
    static std::uint64_t epoch{};
    static unsigned owner{};
    const auto current=scene_source::world_epoch.load(std::memory_order_relaxed);
    if (epoch!=current || owner!=battle) {
        cache={};
        epoch=current;
        owner=battle;
    }
    double minimum=-INFINITY,maximum=INFINITY;
    bool player=false,enemy_clipped=false;
    constexpr auto x_origin=chart.source_origin_x16/16,y_origin=chart.source_origin_y16/16;
    constexpr auto width=chart.logical_width;
    constexpr double inset=1.0; // one logical pixel for fixed-point raster rounding
    for (unsigned slot=0;slot<body::slots;++slot) {
        const auto actor=battle+body::first+slot*body::stride;
        const auto sprite=actor+body::sprite_at;
        const auto side=ld32(actor+32);
        if (side>1 || !ld8(actor+8) || !ld8(actor+35817) || !ld8(sprite+119) ||
            read<std::int16_t>(sprite+124)<0 || (ld8(actor+35803) && !ld8(actor+35804))) continue;
        const auto hse=actor+28064;
        // The 1DB800 owner requires bit 48 before entering the sprite path.
        // Bound effect handles choose a different draw from the ordinary HSE cel.
        if (!(ld64(hse+184)&(1ull<<48))) continue;
        if (ld32(hse+176) || ld32(hse+180)) return;
        const auto *bounds=body_bounds(sprite,cache[slot]);
        if (!bounds) return;
        const auto anchor=body_anchor(actor);
        if (!anchor || (*anchor)[3]!=1.f || !scene_source::finite(*anchor)) return;
        const auto clip=transform_point(projection,transform_point(view,*anchor));
        if (!scene_source::finite(clip) || !(clip[3]>0.f)) return;
        std::uint32_t status=c.fcr31;
        const auto sx=std::bit_cast<float>(fp::ee::mul(status,ld32(actor+12),ld32(actor+20)));
        const auto sy=std::bit_cast<float>(fp::ee::mul(status,ld32(actor+16),ld32(actor+24)));
        if (!std::isnormal(sx) || !std::isnormal(sy)) return;
        const auto y0=(clip[1]+projection[1][1]*sy*(*bounds)[1])/clip[3]-y_origin;
        const auto y1=(clip[1]+projection[1][1]*sy*(*bounds)[3])/clip[3]-y_origin;
        if (std::min(y0,y1)>=chart.logical_height || std::max(y0,y1)<=0.f) continue;
        const auto response=double(x_scale)*projection[0][0]/clip[3];
        const auto center=::at1::camera::project_x(double(clip[0])/clip[3]-x_origin,width,x_scale);
        const auto x0=center+response*sx*(*bounds)[0],x1=center+response*sx*(*bounds)[2];
        const auto left=std::min(x0,x1),right=std::max(x0,x1);
        if (!std::isfinite(left) || !std::isfinite(right)) return;
        enemy_clipped|=side==1 && (left<0. || right>width);
        player|=side==0;
        minimum=std::max(minimum,(inset-left)/response);
        maximum=std::min(maximum,(width-inset-right)/response);
    }
    if (!enemy_clipped || !player || minimum>maximum) return;
    const auto fitted=float(double(view[3][0])+std::clamp(0.,minimum,maximum));
    if (!std::isfinite(fitted) || fitted==view[3][0]) return;
    // The source publishes this view to both projection owners. Pointer hits
    // use the same projected body corners as the renderer.
    st32(view_address+48,std::bit_cast<unsigned>(fitted));
}

bool Patch::native_sprite_visible(const Cpu &c, std::uint32_t continuation) noexcept {
    // A wide aperture can admit an otherwise complete part outside the
    // original horizontal bounds. Vertical and projection admission stay fixed.
    const bool source_visible=c.r[2].d[0]==0;
    const auto x_scale=::at1::camera::active_x_scale();
    const unsigned count = continuation == 0x127e40 ? 2u :
        (continuation == 0x128144 || continuation == 0x1284f8 ? 4u : 0u);
    if (x_scale == ::at1::camera::classic_x_scale || !enabled_ || !active_frame_ || frame_movies_ || !count ||
        c.pc != continuation || c.r[31].w[0] != continuation) return source_visible;
    const auto *projected=at1_actor_projection::current(c);
    if(!projected || projected->count!=count) return source_visible;
    constexpr unsigned context = 0xd01850;
    const auto sp = c.r[29].w[0], sprite = c.r[20].w[0];
    if (c.r[30].w[0] != context) return source_visible;
    if (ld32(sp + 296) == 0x1b5294) {
        if (sprite < 0x100040 || ((sprite - 64) & 15) || sprite - 64 > kRamSize - 432)
            return source_visible;
        if (at1_scene_registry::actors.unique_slot(sprite - 64, 1) == at1_scene_registry::slot_count)
            return source_visible;
    } else if (!at1_scene_capture::battle_body::owner(c)) {
        return source_visible;
    }
    const auto *invocation=at1_actor_projection::active(c);
    if(!invocation || !invocation->authored)return source_visible;
    for (const auto &column : invocation->clip)
        for (auto lane : column)
            if ((lane & 0x7f800000u) == 0x7f800000u)
                return source_visible;
    if (!actor_code_matches()) return source_visible;
    if(!projected->inside_vertical_view()) return source_visible;
    const bool visible=at1_scene_aperture.horizontal(projected->min_x,projected->max_x,true,x_scale);
    if(visible && !source_visible)++frame_scene_;
    return visible;
}

void Patch::reset_presentation_timeline() noexcept {
    at1_battle_numbers_source::reset_charge_placement();
    movie_observed_=projection_observed_=projected_scene_=false;
    last_frame_=0;
    portrait_input_={};
    ::at1::dialogue_scene::producer::portraits={};
    encounter_input_={};
    encounter_window_={};
    begin_frame(0); // clear active frame and every batched UI capture
}

bool Patch::begin_frame(std::uint64_t id) noexcept {
    active_frame_ = frame_ui_ = frame_movies_ = frame_scene_ = 0;
    begin_party_capture(0);
    begin_shop_capture(0);
    begin_list_capture();
    begin_category_capture();
    if (!enabled_ || !id || id <= last_frame_) return false;
    last_frame_ = active_frame_ = id;
    return true;
}

FramePresentation Patch::finish_frame(std::uint64_t id) noexcept {
    if (!active_frame_ || id != active_frame_) {
        active_frame_ = 0; // an invalid seal cannot leak an old movie tag
        return {};
    }
    const auto aspect = frame_movies_ ? (frame_ui_ ? DisplayAspect::unsupported_mixed : DisplayAspect::native_4_3)
                                     : DisplayAspect::hor_plus_16_9;
    FramePresentation result{id, aspect, frame_ui_, frame_movies_, frame_scene_};
    active_frame_ = 0;
    return result;
}

using ::at1::ui_coordinates::source::wide_gs_xyz;

namespace {
bool result_pane_sprite(std::uint32_t sprite,const screen_source::Draw &draw) noexcept {
    // The pinned retail result pane uses its own face, lettering and plate
    // descriptor tables (textures 794..798). Leave the separate animated top
    // ribbon alone: it is not part of either sliding pane.
    const auto row=[sprite](unsigned first,unsigned last) {
        return sprite>=first && sprite<=last && (sprite-first)%20==0;
    };
    if(!(row(0x49e194,0x49e284) || row(0x49e2b0,0x49e350) ||
         row(0x49e378,0x49e3a0) || row(0x49e3c8,0x49e3f0) ||
         row(0x49e418,0x49e440) || row(0x49e468,0x49e508) ||
         row(0x49e530,0x49e724)))return false;
    const auto texture=ld16(sprite);
    return texture>=794 && texture<=798 &&
        draw.texture.image.object==0xadeae0u+320u*texture;
}

bool template_sprite(std::uint32_t sprite) noexcept {
    // Exact style-0 template 4177b0: body/fill, three-piece name frame,
    // pre-rendered name images (165 records, terminator at 410c64), and tails.
    // 119060 -> 1163b0 -> 116588 selects these resources BEFORE the existing
    // final-XYZ seams. Type 25's 123bd8 uses both unscaled caps and scaled fill;
    // admit the actual records, not just each descriptor's first sprite.
    // Main-menu template 417c30 also uses type 25: three cap/fill/cap
    // groups must follow its type-15 text (13233c -> 131c2c). Restrict to
    // these nine records; adjacent atlas entries are intentionally excluded.
    // This is NOT a texture-ID, screen-position or global GS-sprite heuristic.
    const auto records = [sprite](std::uint32_t first, std::uint32_t last) {
        return sprite >= first && sprite <= last && (sprite-first)%20 == 0;
    };
    return records(0x410dd0, 0x410e84) || // nine-patch + fill
           records(0x410d80, 0x410da8) || // name-frame caps/fill
           records(0x40ff80, 0x410c50) || // native name images
           records(0x410d2c, 0x410d54) || // ordinary tails
           records(0x412220, 0x412248) || // menu third layer
           records(0x412270, 0x412298) || // menu normal caps/fill
           records(0x4122c0, 0x4122e8);   // menu selected caps/fill
}
}

std::uint64_t Patch::panel_xyz(std::uint32_t sprite, std::uint64_t xyz) noexcept {
    return template_sprite(sprite) ? text_xyz(xyz) : xyz;
}

namespace {
// Descriptor records, not texture IDs: shared atlases also serve other UI.
bool list_descriptor(std::uint32_t record, unsigned type) noexcept {
    const auto in_rows=[record](unsigned first,unsigned stride) {
        return record>=first && record-first<10*stride && (record-first)%stride==0;
    };
    if (type==20)
        return (::at1::inventory_quantity::primary_descriptor(record) ||
                in_rows(0x41f220,5*48)) && ld16(record+12)==type;
    const auto offset=(type==0?8u:7u)*48;
    return (in_rows(0x4207b0+offset,4*48) || in_rows(0x41f070+offset,5*48)) &&
        ld16(record+12)==type;
}

// Caller has first authenticated the descriptor's address.
bool indexed_sprite(std::uint32_t descriptor,std::uint32_t sprite) noexcept {
    const auto index=static_cast<std::int16_t>(ld16(descriptor+8));
    const auto expected=std::int64_t(ld32(descriptor))+std::int64_t(index)*20;
    return expected>0 && expected<=kRamSize-20 && sprite==expected;
}
bool stack_fits(std::uint32_t sp, unsigned bytes) noexcept {
    return sp && !(sp&15) && sp<=kRamSize-bytes;
}

bool result_pane_text(const Cpu &c,unsigned root) noexcept {
    const auto sp=c.r[29].w[0];
    if(!stack_fits(sp,root+8) || ld64(sp+root-40)!=0x1163f4)return false;
    switch(ld64(sp+root)) {
    case 0x322e28:return ld32(0x322e20)==0x0c0458ec; // Money panel
    case 0x322ef8:return ld32(0x322ef0)==0x0c0458ec; // Party + EXP
    case 0x323098:return ld32(0x323090)==0x0c0458ec; // Lower statistics panel
    case 0x323e8c:return ld32(0x323e84)==0x0c0458ec; // Item reward list
    default:return false;
    }
}

// 118b58 (type 0) -> 114a28 (32-byte wrapper) -> 1147e8 (64).
// The wrapper leaves s5/r21 intact; its saved value is the descriptor.
std::uint32_t type0_descriptor(std::uint32_t sp) noexcept {
    return stack_fits(sp,96) && ld32(sp+48)==0x114a70 && ld32(sp+80)==0x118b90
        ? ld32(sp+40) : 0;
}

bool dialogue_advance_sprite(std::uint32_t sp, std::uint32_t sprite) noexcept {
    constexpr std::uint32_t descriptor=0x417990, atlas=0x410f90;
    constexpr unsigned frames=6, stride=20;
    if (sprite<atlas || sprite>=atlas+frames*stride || (sprite-atlas)%stride) return false;
    // Dialogue's 13e938 -> 1430e0 -> 119060 -> 1163b0 -> 116588 -> 118250
    // (type 30) -> 114a28 -> 1147e8. 1430e0 also has non-dialogue callers.
    // Match its dialogue return and the original descriptor, not TEX0 or X/Y.
    return stack_fits(sp,2388) && ld32(sp+48)==0x114a70 && ld32(sp+80)==0x118290 &&
        ld32(sp+40)==descriptor && ld32(sp+2312)==0x1163f4 &&
        ld32(sp+2352)==0x11907c && ld32(sp+2368)==0x143110 && ld32(sp+2384)==0x13e940 &&
        ld32(descriptor)==atlas && ld16(descriptor+8)==0 && ld16(descriptor+12)==30 &&
        ld32(descriptor+32)==(sprite-atlas)/stride;
}

bool memory_card_advance(std::uint32_t sp) noexcept {
    // The established 13E918 arrow comes through 13E7BC and 13E954.
    // Save/Load draws that message just above its retained 4:3 slot chart.
    constexpr unsigned message_return=2400,group_return=2480,card_return=2544;
    if(!stack_fits(sp,card_return+8) || ld64(sp+message_return)!=0x13e904 ||
       ld64(sp+group_return)!=0x13e9c0)return false;
    constexpr Witness calls[]{
        {0x30c32c,0x0240202d}, {0x30c3b0,0x0200202d}, {0x30c764,0x02e0202d},
        {0x30c8f8,0x0220202d}, {0x30c988,0x0200202d},
    };
    const auto caller=ld64(sp+card_return);
    return std::any_of(std::begin(calls),std::end(calls),[caller](const Witness &where) {
        return caller==where.pc+8 && ld64(where.pc)==(std::uint64_t(where.word)<<32|0x0c04fa55u);
    });
}

std::uint64_t right_anchored_xyz(std::uint64_t xyz) noexcept {
    // Scale width and distance from the right edge with the same chart.
    // Anchor at guest X=640, not centre 320 or the quad edge.
    return (xyz & ~std::uint64_t(0xffff)) | at1_encounter_gauge::wide_x(std::uint32_t(xyz&0xffff));
}

bool encounter_gauge_sprite(std::uint32_t sp, std::uint32_t descriptor,
                            std::uint32_t sprite) noexcept {
    using namespace at1_encounter_gauge;
    // AT_ENCOUNT: black backing, live fill, overlaid frame. The retail draw
    // changes the fill's U/width/X in place, so do not pin those fields.
    if (!((descriptor==kList && sprite==0x415c4c) ||
          (descriptor==kFillDescriptor && sprite==kFillSprite) ||
          (descriptor==kList+96 && sprite==0x415c38))) return false;
    // Beyond the immediate type-0 frames: 116588 (2224), 1163b0 (48),
    // 119060 (16); only the call at 1cae50 in the retail encounter draw.
    return stack_fits(sp,2384) && ld32(sp+2312)==0x1163f4 &&
        ld32(sp+2352)==0x11907c && ld32(sp+2368)==kDrawReturn &&
        ld32(descriptor)==sprite && ld16(descriptor+8)==0 && ld16(descriptor+12)==0;
}

bool field_menu_encounter(std::uint32_t wrapper_stack) noexcept {
    // 1CAD24 saves 48 bytes below 1995EC. The field-menu arm returns from
    // 1995EC at 2BF634 and draws the play-time strip on the same target next.
    constexpr unsigned field_return=48+32;
    if(!stack_fits(wrapper_stack,field_return+8) || ld64(wrapper_stack+field_return)!=0x2bf634) return false;
    static source_memory_revision::CachedCheck witness;
    return match_model_source(field_menu_encounter_code,witness);
}

bool classic_camp_encounter(std::uint32_t wrapper_stack) noexcept {
    return ::at1::camera::active_x_scale()==::at1::camera::classic_x_scale &&
        field_menu_encounter(wrapper_stack);
}

constexpr unsigned camp_footer_list=0x418500, camp_footer_tile=0x4120a4;
constexpr unsigned field_footer_frame_bytes=2384;
enum class FieldFooter { none, camp, menu };

// The two native field-menu states share the retail footer widget:
// 2BF63C (camp) or 2BF65C (ordinary) -> 2C5570 -> 11E3D4 -> 11E444 ->
// 119060 -> 1163B0 -> 116588. Shops also share the table, not this caller.
FieldFooter field_footer(std::uint32_t sp) noexcept {
    constexpr unsigned footer_offset=44676, menu_bytes=44848;
    if(!stack_fits(sp,field_footer_frame_bytes+menu_bytes) || ld64(sp+2216)!=0x1163f4 ||
       ld64(sp+2256)!=0x11907c || ld64(sp+2272)!=0x11e4e8 || ld64(sp+2304)!=0x11e430 ||
       ld64(sp+2336)!=0x2c5678)return FieldFooter::none;
    const auto footer=sp+field_footer_frame_bytes+footer_offset;
    if(ld64(sp+2320)!=footer || ld32(footer)!=camp_footer_list || ld32(footer+96)!=1 ||
       ld32(footer+72)!=0 || ld32(footer+76)!=404 ||
       (ld32(footer+100)!=1 && !ld32(footer+104)))return FieldFooter::none;
    static source_memory_revision::CachedCheck camp, menu;
    switch(ld64(sp+2368)) {
    case 0x2bf644:
        return match_model_source(field_menu_encounter_code,camp)?FieldFooter::camp:FieldFooter::none;
    case 0x2bf664:
        return match_model_source(ordinary_field_footer_code,menu)?FieldFooter::menu:FieldFooter::none;
    default:
        return FieldFooter::none;
    }
}

bool title_sprite(std::uint32_t sp, std::uint32_t record, std::uint32_t sprite) noexcept {
    // Only the retail title's type-0 sprites. The shared builder also draws
    // in-game UI; a texture bank, sprite address or screen position alone is
    // not sufficient. The two immediate caller RAs are checked by the caller.
    if (sprite<0x415c88 || sprite>0x415e40 || !stack_fits(sp,2376) ||
        ld32(sp+2312)!=0x1163f4 || ld32(sp+2352)!=0x11907c) return false;
    const auto in_list=[record](std::uint32_t start, unsigned count) {
        return record>=start && record-start<count*48 && (record-start)%48==0;
    };

    // 119060 -> 1163b0 -> 116588 -> 118b58 -> 114a28 -> 1147e8.
    // The first two routes are the complementary five-tile title layers,
    // submitted directly by the root draw and by its child-background draw.
    std::uint32_t atlas=0;
    unsigned count=1;
    switch (ld32(sp+2368)) {
    case 0x2d3540: case 0x2d3730:
        if (in_list(0x42d710,5)) atlas=0x415df0+(record-0x42d710)/48*20;
        break;
    case 0x2d3560: case 0x2d3750:
        if (in_list(0x42d5f0,5)) atlas=0x415d78+(record-0x42d5f0)/48*20;
        break;
    case 0x11e4e8: // Widget draw -> same list and final sprite builder.
        if (!stack_fits(sp,2440) || ld32(sp+2400)!=0x11e430) return false;
        switch (ld32(sp+2432)) {
        case 0x2d3574: case 0x2d3764: // Single title decoration
            if (record==0x42db60) atlas=0x415c9c;
            break;
        case 0x2d3580: case 0x2d3770: // Press Start
            if (in_list(0x42d830,3)) atlas=record==0x42d830?0x415cb0:0x415c88;
            break;
        case 0x2d358c: case 0x2d377c: // Dynamic menu label + selection marks
            if (in_list(0x42d8f0,12)) {
                const bool label=(record-0x42d8f0)%144==0;
                atlas=label?0x415cc4:0x415c88;
                count=label?8:1;
            }
            break;
        }
        break;
    }
    if (!atlas || ld16(record+12)!=0 || ld32(record)!=atlas) return false;
    const unsigned index=ld16(record+8);
    return index<count && sprite==atlas+index*20;
}

bool category_descriptor(std::uint32_t descriptor, unsigned type) noexcept {
    if (descriptor<0x421260 || descriptor>=0x421260+35*48 ||
        (descriptor-0x421260)%48 || ld16(descriptor+12)!=type) return false;
    const auto i=(descriptor-0x421260)/48;
    if (type==0) return i<20 ? i%5==2 || i%5==4 :
        i<32 ? (i-20)%3<2 : i<34;
    if (type==11) return i<20 && i%5<2;
    if (type==25) return i<20 ? i%5==3 : i<32 && (i-20)%3==2;
    return type==3 && i==34;
}
bool category_arrow_call(const Cpu &c) noexcept {
    const auto sp=c.r[29].w[0];
    // 1167e4 -> 114788(32) -> 114764(16) -> 113e98(128).
    return stack_fits(sp,176) && ld32(sp+88)==0x11477c &&
        ld32(sp+128)==0x1147c8 && ld32(sp+160)==0x1167ec &&
        ld32(sp+56)==0x4218c0 && category_descriptor(0x4218c0,3) &&
        ld32(0x4218c0)==0x412454 && ld16(0x4218c8)==0;
}
}

Patch::Panel Patch::category_panel(std::uint32_t sp,std::uint32_t descriptor,std::uint32_t sprite) noexcept {
    if (category_descriptor(descriptor,0) && indexed_sprite(descriptor,sprite)) return {Panel::center};
    // Type25's saved descriptor survives the strip's 80-byte frame and
    // 64-byte cap or 80-byte fill leaf. Type11 adds a 32-byte wrapper;
    // its nine-patch frame is 224 bytes;
    // tiled packets are written directly in that frame (no leaf).
    const auto family=[&](unsigned bytes,unsigned desc,unsigned ra,unsigned caller,unsigned type,unsigned count) {
        if (!stack_fits(sp,bytes) || ld32(sp+ra)!=caller) return false;
        const auto d=ld32(sp+desc);
        if (!category_descriptor(d,type)) return false;
        const auto base=ld32(d);
        return sprite>=base && sprite-base<count*20 && (sprite-base)%20==0;
    };
    if (family(144,104,136,0x117e68,25,3) ||
        family(160,120,152,0x117e68,25,3)) {
        if (sprite>=0x413318 && sprite<=0x413340 && (sprite-0x413318)%20==0)
            return {Panel::center,&category_endpoints_[(sprite-0x413318)/20]};
        return {Panel::center};
    }
    if (family(320,280,312,0x11715c,11,10) ||
        family(336,296,328,0x11715c,11,10) ||
        family(224,184,216,0x11715c,11,10)) return {Panel::center};
    const auto records=[sprite](std::uint32_t a,std::uint32_t b) {
        return sprite>=a && sprite<=b && (sprite-a)%20==0;
    };
    // Only the new source-bound packet wrappers admit these families. Old
    // generated units keep their former behavior rather than a half-upgrade.
    const bool decoration=records(0x411020,0x4110d4) ||
        records(0x411480,0x4114a8) || records(0x4114d0,0x4114f8) ||
        records(0x411520,0x411548) || records(0x411890,0x4118b8) ||
        records(0x4118e0,0x411908) || sprite==0x41207c;
    if (decoration) {
        if (sprite>=0x411480u && sprite<=0x411548u) {
            const auto offset=sprite-0x411480u;
            auto &pair=list_endpoints_[offset/80*3+(offset%80)/20];
            return {Panel::center,&pair,2};
        }
        return {Panel::center};
    }
    if (dialogue_advance_sprite(sp,sprite))
        return {memory_card_advance(sp)?Panel::stock:Panel::right};
    if (descriptor && encounter_gauge_sprite(sp,descriptor,sprite))
        return {classic_camp_encounter(sp+encounter_tail_frame_bytes)?Panel::stock:Panel::right};
    if (descriptor && (title_sprite(sp,descriptor,sprite) ||
        (list_descriptor(descriptor,0) && indexed_sprite(descriptor,sprite)))) return {Panel::center};
    return {template_sprite(sprite)?Panel::center:Panel::unknown};
}

std::uint64_t Patch::category_arrow_xyz(const Cpu &c,std::uint64_t xyz) noexcept {
    return compose_ui() && category_arrow_call(c) ? text_xyz(xyz) : xyz;
}
void Patch::begin_category_capture() noexcept { category_endpoints_={}; }

bool Patch::consume_category_row(std::uint32_t x,std::uint32_t y,
                                 std::uint32_t width) noexcept {
    const bool match=compose_ui() && (width==42*16 || width==14*16) &&
        strip_matches(category_endpoints_.data(),0x413318,x,y,width,46*16);
    begin_category_capture();
    return match;
}

bool Patch::EndpointPair::matches(unsigned x,unsigned y,unsigned right,unsigned bottom) const noexcept {
    return count==2 && first==std::uint32_t(wide_gs_xyz((std::uint64_t(y)<<16)|x)) &&
        second==std::uint32_t(wide_gs_xyz((std::uint64_t(bottom)<<16)|right));
}

bool Patch::strip_matches(const EndpointPair *strip,unsigned atlas,unsigned x,unsigned y,
                          unsigned width,unsigned height) const noexcept {
    if (x>65535 || y>65535 || !height || width>65535-x || height>65535-y) return false;
    const unsigned left=ld16(atlas+10)*16,right=ld16(atlas+50)*16;
    if (!left || !right || left+right>=width) return false;
    const unsigned edges[]{x,x+left,x+width-right,x+width};
    for (unsigned i=0;i<3;++i)
        if (unsigned(ld16(atlas+i*20+12))*16!=height ||
            !strip[i].matches(edges[i],y,edges[i+1],y+height)) return false;
    return true;
}

namespace {
constexpr unsigned shop_list=0x429510, shop_preview=0x41d8d0, shop_footer=0x418500;

bool descriptor_in_table(unsigned descriptor,unsigned base,unsigned count) noexcept {
    return descriptor>=base && descriptor-base<count*48 && (descriptor-base)%48==0;
}
}

// Mode5 Shop preview UI only. The separate type1 object renderer is unchanged;
// its per-draw projection and clipping require their own source proof.
bool Patch::shop_preview_descriptor(std::uint32_t sp,std::uint32_t d,unsigned type) noexcept {
    constexpr auto base=shop_preview;
    if (!descriptor_in_table(d,base,19) || ld32(d+12)!=type || !stack_fits(sp,2336) ||
       ld32(sp+2216)!=0x1163f4 || ld32(sp+2256)!=0x31dce0)return false;
    const auto preview=ld32(sp+2232),owner=ld32(sp+2272);
    if(!stack_fits(owner,73584)||preview!=owner+70768 || ld32(owner+8)!=owner ||
       ld32(owner+24)!=0x2dbba8 || (ld16(owner)!=3 && ld16(owner)!=10) ||
       ld16(owner+2)!=ld16(owner) || ld32(sp+2296)!=(ld16(owner)==3?0x2dbc28u:0x2dbc4cu) ||
       ld16(preview+106)!=5 || ld32(preview+2576)!=base || !ld8(preview+40))return false;
    return shop_preview_proof_.matches(source_memory_revision::revision(ram_identity(),Proof::shop_preview), [] {
        constexpr unsigned types[]={14,5,5,5,5,0,20,20,0,15,5,5,15,0,0,0,0,0,0};
        constexpr unsigned resources[]={0x411020,0x41207c,0x41207c,0x41207c,0x41207c,
            0x411e70,0x40ce90,0x40ce90,0x411e48,0xc265b0,0x41207c,0x41207c,
            0xc265b0,0x4138e4,0x4138f8,0x41390c,0x413920,0x413934,0x413808};
        for (unsigned i=0;i<19;++i)
            if (ld32(base+i*48+12)!=types[i] || ld32(base+i*48)!=resources[i]) return false;
        return !ld32(base+19*48) && ld32(base+16)==196 && ld32(base+20)==174;
    });
}
// Shop footer is a full-width strip: its background stays full width, while
// its text and numeric contents use the same centred UI coordinate space.
bool Patch::shop_footer_descriptor(std::uint32_t sp,std::uint32_t d) noexcept {
    constexpr auto base=shop_footer;
    if (!descriptor_in_table(d,base+3*48,4) || !stack_fits(sp,2496) ||
       ld32(sp+2216)!=0x1163f4 || ld32(sp+2256)!=0x11907c)return false;
    // Original119060 frame16; optional13d02c animation frame64.
    unsigned render=sp+2288;
    const auto caller=ld32(sp+2272);
    if(caller==0x13d0d0) {
        if(ld32(render+48)!=0x11e4c4)return false;
        render+=64;
    } else if(caller!=0x11e4e8)return false;
    if(ld32(render+16)!=0x11e430 || ld32(render+48)!=0x2c5678 ||
       ld32(render+80)!=0x2dbc6c)return false;
    const auto footer=ld32(render+32), owner=ld32(render+64);
    if(!stack_fits(owner,73584)||footer!=owner+73448 || ld32(owner+8)!=owner ||
       ld32(owner+24)!=0x2dbba8 || (ld16(owner)!=3 && ld16(owner)!=10) ||
       ld16(owner+2)!=ld16(owner) || ld32(footer)!=base ||
       ld32(footer+96)!=(caller==0x13d0d0?0u:1u) ||
       (ld32(footer+100)!=1 && !ld32(footer+104)))return false;
    if (ld32(d)!=(d==base+4*48?0x40cf94u:0x40ce90u)) return false;
    return shop_footer_proof_.matches(source_memory_revision::revision(ram_identity(),Proof::shop_footer), [] {
        constexpr unsigned types[]={5,15,15,20,20,20,20};
        for (unsigned i=0;i<7;++i)
            if (ld32(base+i*48+12)!=types[i]) return false;
        return !ld32(base+7*48) && ld32(base)==0x4120a4 &&
               ld32(base+16)==640 && ld32(base+20)==44;
    });
}
// The complete Shop mode-5 list, not an atlas-wide exception. Source
// 142338 draws its prefix/rows through116420, but highlight tail through1163b0.
bool Patch::shop_descriptor(std::uint32_t sp,std::uint32_t d,unsigned type) noexcept {
    constexpr auto base=shop_list;
    if (!descriptor_in_table(d,base,77) || ld16(d+12)!=type || !stack_fits(sp,2432)) return false;
    const bool tail=ld32(sp+2216)==0x1163f4;
    const auto list_return=ld32(sp+(tail?2256:2280));
    const auto frame=sp+2224+(tail?48:64);
    if((tail && list_return!=0x1425fc) ||
       (!tail && (ld32(sp+2216)!=0x116480 ||
                  (list_return!=0x1425c8 && list_return!=0x142658 && list_return!=0x1426b8))) ||
       ld32(frame+64)!=0x14278c || ld32(frame+96)!=0x2e62e4)return false;
    const auto index=(d-base)/48;
    if((tail && index<71) || (!tail && ((list_return==0x1425c8 && index>=6) ||
       (list_return!=0x1425c8 && (index<6 || index>=71)))))return false;
    const auto g=ld32(sp+2232);
    if(g<0x100000+2224 || (g&15) || g>kRamSize-(73584-2224))return false;
    const auto owner=g-2224; const auto phase=ld16(owner);
    if((phase!=3 && phase!=10) || ld16(owner+2)!=phase || ld32(owner+8)!=owner ||
       ld32(owner+24)!=0x2dbba8 || ld32(frame+112)!=(phase==3?0x2dbc14u:0x2dbc58u) ||
       ld32(g)!=base || ld32(g+12)!=5 || ld32(g+16)!=6 || ld32(g+20)!=13 ||
       ld32(g+28)!=13 || ld32(g+32)!=5 || ld32(g+40)!=4 || ld32(g+44)!=72)return false;
    return shop_list_proof_.matches(source_memory_revision::revision(ram_identity(),Proof::shop_list), [] {
        constexpr unsigned prefix[]{14,5,0,0,26,5};
        constexpr unsigned row[]{5,0,0,0,15,15,20,15,20,20,15,0,5};
        for (unsigned i=0;i<77;++i) {
            const auto expected=i<6?prefix[i]:i<71?row[(i-6)%13]:i==71?5u:11u;
            if (ld16(base+i*48+12)!=expected) return false;
        }
        return !ld32(base+77*48) && ld32(base)==0x411020 &&
               ld32(base+16)==289 && ld32(base+20)==310;
    });
}

namespace {
// The card is copied into a live grid; static atlas IDs cannot identify its
// owner. Recover it from the original list wrapper, then authenticate the
// entire bounded Items-target call chain. Mode 5 has an extra animated overlay
// and deliberately does not qualify for this complete mode-0 composition.
constexpr unsigned card_types[]{14,0,15,0,21,0,0,42,20,0,20,0,20,0};

bool valid_target_card(unsigned card) noexcept {
    if (!card || (card&15) || card>kRamSize-5360 || !ld8(card+13) ||
        ld16(card+104) || static_cast<std::int16_t>(ld16(card+112))<0 ||
        ld32(card+212)!=0x411020 || ld32(card+228)!=192 || ld32(card+232)!=94 ||
        ld32(card+212+std::size(card_types)*48)) return false;
    // The copied list is mutable. Check all live types at draw and seal.
    for (unsigned i=0;i<std::size(card_types);++i)
        if (ld16(card+212+i*48+12)!=card_types[i]) return false;
    return true;
}

bool target_card_descriptor(std::uint32_t sp,std::uint32_t d,unsigned type,
                            std::uint32_t sprite=0) noexcept {
    if (!stack_fits(sp,2560) || ld32(sp+2216)!=0x1163f4 ||
        ld32(sp+2256)!=0x2c09b8 || ld32(sp+2464)!=0x2c18f4 ||
        ld32(sp+2520)!=0x2c22d4 || ld32(sp+2544)!=0x327d34) return false;
    const auto card=ld32(sp+2232);
    return descriptor_in_table(d,card+212,std::size(card_types)) &&
        card_types[(d-card-212)/48]==type && valid_target_card(card) &&
        (type!=0 || indexed_sprite(d,sprite));
}
}

Patch::Panel Patch::panel(std::uint32_t sp,std::uint32_t sprite) noexcept {
    if (at1_battle_hud::panel(sp,sprite)) return {Panel::battle};
    const auto type0=type0_descriptor(sp);
    if (type0 && stack_fits(sp,2528)) {
        if (descriptor_in_table(type0,shop_list,77) && indexed_sprite(type0,sprite) &&
            shop_descriptor(sp+96,type0,0)) return {Panel::center};
        if (descriptor_in_table(type0,shop_preview,19) && indexed_sprite(type0,sprite) &&
            shop_preview_descriptor(sp+96,type0,0)) return {Panel::center};
    }
    if (sprite>=0x411570 && sprite<0x411570+10*20 && (sprite-0x411570)%20==0) {
        unsigned shop_d=0,shop_owner=0;
        const auto highlight=[&](unsigned bytes,unsigned desc,unsigned ra) {
            if (!stack_fits(sp,bytes+2432) || ld32(sp+ra)!=0x11715c) return false;
            const auto d=ld32(sp+desc);
            if (!descriptor_in_table(d,shop_list,77) || ld32(d)!=0x411570 ||
                !shop_descriptor(sp+bytes,d,11)) return false;
            shop_d=d;shop_owner=ld32(sp+bytes+2232)-2224;return true;
        };
        if (highlight(320,280,312) || highlight(336,296,328) || highlight(224,184,216)) {
            if (shop_owner_ && sprite<0x411570+9*20) {
                if (shop_epoch_!=active_frame_ || shop_owner!=shop_owner_ ||
                    (shop_recording_ && shop_recording_!=shop_d)) shop_failed_=true;
                shop_recording_=shop_d;
                return {Panel::center,&shop_endpoints_[(sprite-0x411570)/20]};
            }
            return {Panel::center};
        }
    }

    // Type14 observation changes only the capture; it uses the same category
    // transform as the ordinary fallback. Keep its original priority over
    // type 0 if both sets of stack witnesses are present.
    const bool capture=party_grid_ && sprite>=0x411020 && sprite<=0x411020+9*20 &&
        (sprite-0x411020)%20==0;
    unsigned descriptor=0,frame_sp=0;
    const auto family=[&](unsigned bytes,unsigned desc,unsigned ra,unsigned caller) {
        if (!stack_fits(sp,bytes) || ld32(sp+ra)!=caller) return false;
        const auto d=ld32(sp+desc);
        if (!target_card_descriptor(sp+bytes,d,14)) return false;
        descriptor=d;frame_sp=sp+bytes;return true;
    };
    if ((capture || type0) && (family(320,280,312,0x11715c) ||
        family(336,296,328,0x11715c) || family(224,184,216,0x11715c) ||
        (stack_fits(sp,112) && ld32(sp+64)==0x115928 &&
         family(112,40,96,0x117140)))) {
        const auto card=ld32(frame_sp+2232);
        if (capture && descriptor==card+212 && card>=party_grid_+16 &&
            (card-party_grid_-16)%5360==0 && (card-party_grid_-16)/5360<8) {
            if (party_recording_ && party_recording_!=card) party_failed_=true;
            party_recording_=card;
            // The type-14 atlas always belongs to the centred 411020 family.
            return {Panel::center,&party_endpoints_[(sprite-0x411020)/20]};
        }
    } else if (type0 && stack_fits(sp,2656) && target_card_descriptor(sp+96,type0,0,sprite)) {
        return {Panel::center};
    }
    return category_panel(sp,type0,sprite);
}

void Patch::EndpointPair::append(std::uint64_t xyz,unsigned limit) noexcept {
    first=second;
    second=std::uint32_t(wide_gs_xyz(xyz));
    count=std::min(count+1,limit);
}

std::uint64_t Patch::party_panel_xyz(const Cpu &c,std::uint32_t sprite,std::uint64_t xyz) noexcept {
    if (!compose_ui()) return xyz;
    const auto p=panel(c.r[29].w[0],sprite);
    if (!p.placement) return xyz;
    ++frame_ui_;
    if (p.capture) p.capture->append(xyz,p.limit);
    if (p.placement==Panel::battle) return at1_battle_hud::right_xyz(xyz);
    if (p.placement==Panel::right) return right_anchored_xyz(xyz);
    return p.placement==Panel::center ? wide_gs_xyz(xyz) : xyz;
}

bool Patch::centered_number(unsigned sp) noexcept {
    // Both alignment wrappers save the descriptor in r21 before replacing
    // it with the digit string. Only the right wrapper handles type 20.
    if (!stack_fits(sp,4352) || ld32(sp+4216)!=0x119a88 || ld32(sp+4336)!=0x118248) return false;
    const auto d=ld32(sp+4280);
    if (ld32(sp+4224)==0x11a848 && ld32(sp+4296)==0x11ba30)
        return target_card_descriptor(sp+4352,d,21);
    if (ld32(sp+4224)!=0x11a8f4 || ld32(sp+4296)!=0x11ba08) return false;
    return list_descriptor(d,20) || target_card_descriptor(sp+4352,d,20) ||
        (stack_fits(sp,4352+2432) && (shop_descriptor(sp+4352,d,20) ||
         shop_footer_descriptor(sp+4352,d) || shop_preview_descriptor(sp+4352,d,20)));
}

bool Patch::centered_bar(unsigned sp) noexcept {
    // Full original mode-0 type42 ->124430(32)->124484(176)->10f6a4(48).
    // Both foreground and background strips are covered; only final X changes.
    return stack_fits(sp,2816) && (ld32(sp+32)==0x1246d8 || ld32(sp+32)==0x12487c) &&
        ld32(sp+200)==0x124458 && ld32(sp+240)==0x118f84 &&
        target_card_descriptor(sp+256,ld32(sp+168),42);
}

std::uint64_t Patch::party_number_xyz(const Cpu &c,std::uint64_t xyz) noexcept {
    if (!compose_ui()) return xyz;
    const auto sp=c.r[29].w[0];
    if (!at1_battle_hud::number(sp)) return centered_number(sp)?text_xyz(xyz):xyz;
    ++frame_ui_;
    return at1_battle_hud::right_xyz(xyz);
}

std::uint64_t Patch::party_bar_xyz(const Cpu &c,std::uint64_t xyz) noexcept {
    if (!compose_ui()) return xyz;
    const auto sp=c.r[29].w[0];
    if (!at1_battle_hud::bar(sp)) return centered_bar(sp)?text_xyz(xyz):xyz;
    ++frame_ui_;
    return at1_battle_hud::right_xyz(xyz);
}

namespace {
void source_pair(const Cpu &c,screen_source::Draw &draw,::at1::hud_source::Family family) noexcept {
    namespace hud=::at1::hud_source;
    if(!hud::enabled.load(std::memory_order_acquire) || !draw.frame || draw.count!=2)return;
    hud::Vertex v{};
    v.owner=c.r[29].w[0];v.family=family;v.frame=draw.frame;
    v.epoch=hud::epoch.load(std::memory_order_acquire);v.display=::at1::window_ui::display();
    v.original=v.actual=at1_ui_screen::xyz(draw.vertices[0]);
    hud::Pair pair{v,v};
    pair.second.original=pair.second.actual=at1_ui_screen::xyz(draw.vertices[1]);
    draw.hud=pair;
}
}
namespace {
bool portrait_source_data(std::uint32_t at,unsigned size) noexcept {
    return !(at&3) && at>=0x410000 && at<=0x56e2a0-size;
}

unsigned portrait_list_count(std::uint32_t at) noexcept {
    // The original 1163B0 consumer advances by 48 bytes to a null sprite.
    for (unsigned i=0;i<64 && portrait_source_data(at,48);++i,at+=48) {
        const auto sprite=ld32(at);
        if (!sprite) return i;
        const auto kind=ld16(at+12);
        if (!portrait_source_data(sprite,20) || ld32(at+8) || (kind!=0 && kind!=3)) return 0;
    }
    return 0;
}

std::uint32_t portrait_slot_list(std::uint32_t slot,unsigned side) noexcept {
    const auto id=ld32(slot);
    if (id>=491 || !ld8(slot+4) || ld8(slot+5) || !ld32(slot+16) || ld16(slot+170)!=0xffff) return 0;
    return ld32(0x56e2a0u+16u*(3u*id+side));
}
}

void Patch::begin_portrait(const Cpu &c) noexcept {
    namespace hud=::at1::hud_source;
    portrait_input_={};
    const auto side=c.r[5].d[0];
    if (side!=1 && side!=2)return;
    ::at1::dialogue_scene::producer::portraits[side-1]={};
    if (!compose_ui() || !hud::enabled.load(std::memory_order_acquire)) return;
    const auto sp=c.r[29].w[0]; // before 1251C0's 96-byte frame allocation
    if (c.r[31].d[0]!=0x125604 || c.r[6].d[0] ||
        sp<96 || !stack_fits(sp-96,136)) return;
    const auto caller=ld64(sp);
    if (caller==0x125568) { // 1CF5F0 -> 125544 -> 1255F4; loop index r16
        if (ld64(sp+32)!=0x1cf5f8 || side!=c.r[16].d[0] ||
            ld32(0x1cf5f0)!=0x0c049551 || ld32(0x1cf5f4)!=0x02c0202d ||
            ld32(0x125560)!=0x0c04957d || ld32(0x125564)!=0x0200282d) return;
    } else if (caller==0x18bb64) { // 18BB5C -> 1255F4; loop index r17
        if (side!=c.r[17].d[0] || !match_model_source(portrait_code,portrait_code_match_)) return;
    } else return;
    if (ld32(0x1251c0)!=0x27bdffa0 || ld32(0x1251c8)!=0xffb10018 ||
        ld32(0x1255fc)!=0x0c049470 || ld32(0x125600)!=0x0000302d ||
        ld32(0x125458)!=0x0c049595 || ld32(0x12550c)!=0x0c049595 ||
        ld32(0x125974)!=0x0c046418 || ld32(0x119074)!=0x0c0458ec ||
        ld32(0x1163ec)!=0x0c045962 || ld32(0x968110)!=0x118b58 || ld32(0x96811c)!=0x116710) return;
    const auto slot=0x573ee0u+unsigned(side)*256u;
    const auto portrait=portrait_slot_list(slot,unsigned(side));
    const auto stone=side==1?0x417420u:0x417510u;
    const auto portraits=portrait_list_count(portrait), stones=portrait_list_count(stone);
    if (!portraits || !stones || 2*(portraits+stones)>hud::capacity) return;
    const auto frame=hud::source_frame();
    const auto display=::at1::window_ui::display();
    if (!frame || !::at1::ui_coordinates::valid(display)) return;
    // Process lifetime; neither a recycled guest frame nor a transport reset
    // resets the EE-owned counter. Never mint an ID from a writer continuation.
    static std::uint64_t sequence=0;
    if (sequence==UINT64_MAX) return;
    portrait_input_={&c,++sequence,frame,hud::epoch.load(std::memory_order_acquire),display,
                    sp-96,std::uint32_t(caller),slot,portrait,stone,unsigned(side),portraits,stones};
}

void Patch::portrait_draw(const Cpu &c,unsigned kind,screen_source::Draw &draw) noexcept {
    const auto sp=c.r[29].w[0];
    const unsigned delta=kind==3?80:0;
    if (!portrait_input_.invocation || portrait_input_.cpu!=&c || (kind!=0 && kind!=3) ||
        !stack_fits(sp,2664+delta) || sp+delta+2528!=portrait_input_.owner) return;
    // Once a continuation of this invocation fails, no later writer can
    // restart or backfill it. In particular, ordinal zero is not a begin.
    if (!observe_portrait_part(c,kind,sp+delta,draw)) portrait_input_={};
}

bool Patch::observe_portrait_part(const Cpu &c,unsigned kind,unsigned base,screen_source::Draw &draw) noexcept {
    namespace hud=::at1::hud_source;
    auto &p=portrait_input_;
    const auto sp=c.r[29].w[0];
    const auto total=p.portraits+p.stones;
    if (!hud::enabled.load(std::memory_order_acquire) ||
        p.epoch!=hud::epoch.load(std::memory_order_acquire) || p.next>=total) return false;
    if (kind==0 ? ld64(sp+48)!=0x114a70 || ld64(sp+80)!=0x118b90 ||
                   ld32(0x1149ac)!=0xfdae0030 || ld32(0x114a00)!=0xfdae0040 :
                  ld64(sp+88)!=0x11477c || ld64(sp+128)!=0x1147c8 || ld64(sp+160)!=0x1167ec ||
                   ld32(0x1146ec)!=0xfdaf0030 || ld32(0x11471c)!=0xfdaf0040) return false;
    const auto portrait_arm=p.next<p.portraits;
    if (ld64(base+2504)!=(portrait_arm?0x125460:0x125514) || ld64(base+2312)!=0x1163f4 ||
        ld64(base+2352)!=0x11907c || ld64(base+2368)!=0x12597c || ld64(base+2480)!=0 ||
        ld64(base+2616)!=0x125604 || ld64(base+2624)!=p.caller || ld64(base+2440)!=p.side ||
        (p.caller==0x125568 ? ld64(base+2656)!=0x1cf5f8 || ld64(base+2544)!=p.side :
                             ld64(base+2552)!=p.side) || portrait_slot_list(p.slot,p.side)!=p.portrait) return false;
    const auto list=portrait_arm?p.portrait:p.stone;
    const auto ordinal=portrait_arm?p.next:p.next-p.portraits;
    const auto desc=ld32(base+2240);
    if (ld64(base+2336)!=list || desc!=list+48*ordinal || ld32(desc+8) || ld16(desc+12)!=kind) return false;
    const auto sprite=kind==0?c.r[17].w[0]:ld32(sp+16);
    if (!portrait_source_data(sprite,20) || sprite!=ld32(desc) || ld32(sp+(kind==0?40:56))!=desc) return false;
    if(draw.count!=2 || !draw.texture)return false;
    const auto xy=[](std::uint32_t x,std::uint32_t y) {return (x&0xffffu)|(y<<16);};
    const auto first=at1_ui_screen::xyz(draw.vertices[0]),second=at1_ui_screen::xyz(draw.vertices[1]);
    const auto x=c.r[20].w[0],y=c.r[21].w[0];
    const auto add=[](std::uint16_t size) {return std::uint32_t(int(std::int16_t(size))*16);};
    if (kind==0 ? std::uint32_t(first)!=xy(x,y) || std::uint32_t(second)!=xy(x+add(ld16(sprite+10)),y+add(ld16(sprite+12))) :
                  std::uint32_t(first)!=xy(y<<4,c.r[22].w[0]<<4) || std::uint32_t(second)!=xy(ld32(sp)<<4,ld32(sp+4)<<4)) return false;
    // The immutable values belong to the authenticated source invocation.
    // Its complete roster remains unpublished until the wrapper returns.
    portrait_pair(p,p.next++,draw);
    return true;
}

void Patch::finish_portrait(const Cpu &c) noexcept {
    namespace hud=::at1::hud_source;
    const auto &p=portrait_input_;
    if (!p.invocation || p.cpu!=&c || c.r[29].w[0]!=p.owner+96) return;
    if (p.next==p.portraits+p.stones && c.r[31].d[0]==0x125604 &&
        ld32(0x125604)==0xdfbf0000 && ld64(p.owner+96)==p.caller &&
        p.epoch==hud::epoch.load(std::memory_order_acquire) &&
        !ld32(p.portrait+48*p.portraits) && !ld32(p.stone+48*p.stones)) {
        ::at1::dialogue_scene::producer::portraits[p.side-1]={{p.invocation,p.frame,p.epoch,p.side},ld32(p.slot)};
    }
    portrait_input_={};
}

void Patch::portrait_pair(const PortraitInput &p,unsigned ordinal,screen_source::Draw &draw) noexcept {
    namespace hud=::at1::hud_source;
    hud::Vertex v{};
    v.owner=p.owner;v.family=p.side==1?hud::Family::portrait_left:hud::Family::portrait_right;
    v.reserved=2*(p.portraits+p.stones);v.frame=p.frame;v.epoch=p.epoch;v.display=p.display;
    v.portrait={p.invocation,std::uint16_t(ordinal),std::uint16_t(p.portraits)};
    v.original=v.actual=at1_ui_screen::xyz(draw.vertices[0]);
    hud::Pair pair{v,v};
    pair.second.original=pair.second.actual=at1_ui_screen::xyz(draw.vertices[1]);
    draw.hud=pair;
}

namespace {
constexpr unsigned encounter_texture=0xae08e0u;
}

Patch::EncounterAdmission Patch::bind_prepared_encounter(const Cpu &c,
    const at1_encounter_gauge::PreparedDraw *draw,bool synchronous) noexcept {
    namespace hud=::at1::hud_source;
    encounter_input_={};
    encounter_window_={};
    const auto frame=hud::source_frame();
    const auto sp=c.r[29].w[0];
    if(!encounter_native_bound_)return EncounterAdmission::encounter_source_unbound;
    if(encounter_movie())return EncounterAdmission::movie;
    const auto retail_wrapper=[&] {
        return stack_fits(sp,48) && ld64(sp+40)==0x199a7c &&
            ld32(0x199a74)==0x0c072b49u && ld32(0x199a78)==0x24a5dd10u &&
            !ld32(at1_encounter_gauge::kList+3*48);
    };
    const auto ctx=c.r[18].w[0]; // original a0 after the retained JAL delay slot
    const auto field_context=[&] {
        return c.r[18].d[0]==ctx && ctx>=0x100000 && !(ctx&15u) && ctx<=kRamSize-104 &&
            ld32(ctx+80)==1;
    };
    if(const auto prepare=at1_encounter_gauge::field_resources.load(std::memory_order_acquire);
       prepare && draw && (draw->count==2 || draw->count==3) &&
       c.r[5].w[0]==at1_encounter_gauge::kList && retail_wrapper() && field_context() &&
       !field_menu_encounter(sp))prepare();
    if(!hud::enabled.load(std::memory_order_acquire))return EncounterAdmission::hud_transport_disabled;
    if(!draw || (draw->count!=2 && draw->count!=3))return EncounterAdmission::prepared_draw;
    if(!frame || !stack_fits(sp,16) || sp<encounter_tail_frame_bytes || c.r[5].w[0]!=at1_encounter_gauge::kList)
        return EncounterAdmission::source_ticket_or_stack;
    encounter_input_={*draw,sp,frame,hud::epoch.load(std::memory_order_acquire)};

    // Wide camp and exploration share the window HUD owner. In classic mode
    // the camp keeps the source draw order shared with its footer.
    if(classic_camp_encounter(sp))return EncounterAdmission::classic_camp;

    // In the sole retail field wrapper, keep 119060 and all its material
    // bookkeeping. Admit only its published non-allocating texture branch:
    // 1147e8 may otherwise suspend for image publication between source draws.
    namespace win=::at1::window_ui;
    if(!synchronous)return EncounterAdmission::call_depth;
    if(!win::available())return EncounterAdmission::window_unavailable;
    if(c.budget<4096)return EncounterAdmission::call_budget;
    if(!retail_wrapper())return EncounterAdmission::retail_wrapper_or_list_end;
    if(!at1_texture_manager::image_ready(encounter_texture) || ld16(encounter_texture+16)>1 ||
       ld16(encounter_texture+26)>512 || (ld16(encounter_texture+16) &&
       (!at1_texture_manager::palette_ready(encounter_texture) ||
        ld16(encounter_texture+304)!=ld16(encounter_texture+306))))return EncounterAdmission::texture_not_published;
    if(!field_context())return EncounterAdmission::field_ui_context; // ordinary field UI setup (11399C)
    const auto atlas=at1_encounter_hud::mounted_atlas();
    if(!atlas)return EncounterAdmission::installed_atlas_missing;
    if(!at1_encounter_hud::prepare(*draw,*atlas,win::space(),frame,encounter_input_.epoch,
                                  encounter_window_.canvas))return EncounterAdmission::authored_canvas;
    encounter_window_.canvas.authored_hud_base=true;
    encounter_window_.cpu=&c;encounter_window_.context=ctx;encounter_window_.count=0;
    return EncounterAdmission::admitted;
}

void Patch::finish_prepared_encounter(Cpu &c) {
    namespace hud=::at1::hud_source;
    namespace win=::at1::window_ui;
    auto pending=std::exchange(encounter_window_,{});
    const auto &input=encounter_input_;
    if(!pending.cpu)return;
    if(pending.cpu!=&c || c.pc!=at1_encounter_gauge::kDrawReturn ||
       c.r[29].w[0]!=input.caller_stack || c.r[31].d[0]!=at1_encounter_gauge::kDrawReturn ||
       pending.count!=input.draw.count || input.frame!=hud::source_frame() ||
       input.epoch!=hud::epoch.load(std::memory_order_acquire) ||
       !hud::enabled.load(std::memory_order_acquire) || encounter_movie()) {
        // Keep the source contract strict; distinguish it from a host-only
        // viewport revocation, which may occur asynchronously during this call.
        std::fprintf(stderr,"[native-hud-encounter] invalid invocation frame=%llu current_frame=%llu "
            "epoch=%llu current_epoch=%llu pc=%08x ra=%llx sp=%08x expected_sp=%08x "
            "members=%u expected=%u cpu_match=%u enabled=%u movie=%u\n",
            static_cast<unsigned long long>(input.frame),static_cast<unsigned long long>(hud::source_frame()),
            static_cast<unsigned long long>(input.epoch),
            static_cast<unsigned long long>(hud::epoch.load(std::memory_order_acquire)),
            static_cast<unsigned>(c.pc),static_cast<unsigned long long>(c.r[31].d[0]),
            static_cast<unsigned>(c.r[29].w[0]),input.caller_stack,pending.count,input.draw.count,
            unsigned(pending.cpu==&c),unsigned(hud::enabled.load(std::memory_order_acquire)),
            unsigned(encounter_movie()));
        throw std::runtime_error("Native encounter source invocation changed");
    }
    // Focus changes, menus and resize revoke the host viewport ticket even
    // when the guest list has completed correctly. As in render_window_ui,
    // retire only the obsolete visual: never abort the EE, retag the old
    // canvas, or emit a second raster. All original material writes survive.
    const auto display=win::display();
    const bool obsolete=!win::same_display(pending.canvas.space.display,display);
    if(!obsolete) {
        pending.canvas.encounter_base_draws=pending.count;
        if(!win::submit(std::move(pending.canvas)))
            throw std::runtime_error("Native encounter canvas submission failed");
    }
    for(unsigned i=0;i<pending.count;++i) {
        auto &draw=pending.draws[i];
        draw.material_only=true;
        if(obsolete)draw.hud.reset(); // no authored canvas was published for this ticket
        else if(draw.hud)for(auto *v:{&draw.hud->first,&draw.hud->second}) {
            v->owner=input.caller_stack;v->family=hud::Family::encounter_retired;v->reserved=i+1;
        }
        at1_ui_screen::publish(c,draw);
    }
}

bool Patch::prepared_encounter_pair(std::uint32_t stack,std::uint32_t sprite,
                                    std::uint64_t first,std::uint64_t second) const noexcept {
    namespace hud=::at1::hud_source;
    using namespace at1_encounter_gauge;
    const auto &input=encounter_input_;
    if(!input.frame || input.frame!=hud::source_frame() ||
       input.epoch!=hud::epoch.load(std::memory_order_acquire) ||
       input.caller_stack!=stack+encounter_tail_frame_bytes)return false;
    const auto desc=ld32(stack+40);
    if(desc==kFillDescriptor && input.draw.count!=3)return false;
    const unsigned index=desc==kList?0u:desc==kFillDescriptor?1u:input.draw.count-1;
    const auto &record=input.draw.sprites[index];
    if(std::memcmp(record.descriptor.data(),ram_access_range(desc,record.descriptor.size()),record.descriptor.size()) ||
       std::memcmp(record.sprite.data(),ram_access_range(sprite,record.sprite.size()),record.sprite.size()))return false;

    // These authored backing/frame extents are checked by the private field
    // differential. Width of the live fill comes from the prepared sprite.
    const unsigned fill_width=unsigned(record.sprite[10])|(unsigned(record.sprite[11])<<8);
    const int x0=desc==kList?457:desc==kFillDescriptor?587-int(fill_width):436;
    const int x1=desc==kList+96?640:587;
    const int y0=desc==kList+96?334:399;
    const int y1=desc==kList+96?448:413;
    const auto point=[&](int x,int y)->std::optional<std::uint32_t> {
        const auto gx=(std::int64_t(input.draw.x)+kGsOriginX+x)*16;
        const auto gy=(std::int64_t(input.draw.y)+kGsOriginY+y)*16;
        if(gx<0 || gx>65535 || gy<0 || gy>65535)return {};
        return std::uint32_t(gx)|(std::uint32_t(gy)<<16);
    };
    const auto left=point(x0,y0), right=point(x1,y1);
    return left && right && first==*left && second==*right;
}

const at1_encounter_gauge::PreparedSprite *Patch::encounter_type0_source(const Cpu &c) const noexcept {
    namespace hud=::at1::hud_source;
    using namespace at1_encounter_gauge;
    const auto &input=encounter_input_;
    const auto sp=c.r[29].w[0], desc=c.r[21].w[0];
    if(!encounter_native_bound_ || encounter_movie() || !input.frame || input.frame!=hud::source_frame() ||
       input.epoch!=hud::epoch.load(std::memory_order_acquire) || !stack_fits(sp,2288) ||
       (input.draw.count!=2 && input.draw.count!=3) ||
       input.caller_stack!=sp+2288 || ld64(sp+2216)!=0x1163f4 ||
       ld64(sp+2256)!=0x11907c || ld64(sp+2272)!=kDrawReturn ||
       (desc!=kList && desc!=kFillDescriptor && desc!=kList+96) ||
       (desc==kFillDescriptor && input.draw.count!=3))return nullptr;
    const unsigned index=desc==kList?0u:desc==kFillDescriptor?1u:input.draw.count-1;
    const auto &source=input.draw.sprites[index].descriptor;
    const auto half=[&](unsigned i){return unsigned(source[i])|(unsigned(source[i+1])<<8);};
    constexpr std::array sprites{0x415c4cu,kFillSprite,0x415c38u};
    const auto sprite=half(0)|(half(2)<<16);
    const auto expected=desc==kList?sprites[0]:desc==kFillDescriptor?sprites[1]:sprites[2];
    if(sprite!=expected || half(8) || half(12) ||
       std::memcmp(source.data(),ram_access_range(desc,source.size()),source.size()) ||
       std::memcmp(input.draw.sprites[index].sprite.data(),ram_access_range(sprite,20),20))return nullptr;
    return &input.draw.sprites[index];
}

bool Patch::prepare_encounter_tint(Cpu &c) noexcept {
    const auto *sprite=encounter_type0_source(c);
    if(!sprite || !match_model_source(encounter_tint_code,encounter_tint_match_))return false;
    const auto &source=sprite->descriptor;
    const auto rgba=std::uint32_t(source[28]) | (std::uint32_t(source[29])<<8) |
                    (std::uint32_t(source[30])<<16) | (std::uint32_t(source[31])<<24);
    if(c.r[15].sd[0]!=std::int32_t(rgba))return false;
    // An all-zero descriptor tint leaves global RGBAQ and HI/LO unchanged.
    // Replicate the original low signed word of the signed alpha multiply
    // before division; upper GPR lanes remain untouched, including HI1/LO1.
    if(rgba) {
        mmi::mult(c,0,source[31],ld32(0xc265dc));
        const auto alpha=c.lo.sw[0];
        const auto tint=(std::uint64_t(std::int64_t(alpha/128))<<24) | (rgba&0xffffffu);
        c.r[12].d[0]=tint;
        c.r[13].d[0]=alpha<0;
        c.r[15].d[0]=0xa80000;
        st64(0xa7a778,tint);
        c.budget-=21;
    }
    c.r[14].d[0]=0; // Ordinal-zero AT_ENCOUNT list admits descriptor kind 0 only.
    c.budget-=2;
    return true;
}

bool Patch::prepare_encounter_type0(Cpu &c) noexcept {
    using namespace at1_encounter_gauge;
    const auto *prepared=encounter_type0_source(c);
    if(!prepared || !match_model_source(encounter_layout_code,encounter_layout_match_))return false;
    const auto &source=prepared->descriptor;
    const auto half=[&](unsigned i){return unsigned(source[i])|(unsigned(source[i+1])<<8);};
    const auto sprite=half(0)|(half(2)<<16);
    const auto &input=encounter_input_;
    const auto gx=(std::int64_t(input.draw.x)+kGsOriginX)*16;
    const auto gy=(std::int64_t(input.draw.y)+kGsOriginY)*16;
    const auto x=gx+std::int16_t(half(4))*16;
    const auto y=gy+std::int16_t(half(6))*16;
    if(gx<0 || gx>65535 || gy<0 || gy>65535 || x<0 || x>65535 || y<0 || y>65535 ||
       c.r[22].d[0]!=std::uint64_t(gx) || c.r[30].d[0]!=std::uint64_t(gy))return false;

    // This owner always draws sprite ordinal zero. Preserve the exact
    // registers and mul HI/LO live-outs, including untouched upper halves.
    c.r[5].sd[0]=sprite;c.r[15].sd[0]=sprite;
    c.r[6].sd[0]=std::int16_t(half(10));c.r[7].sd[0]=x;c.r[8].sd[0]=y;
    c.lo.sd[0]=0;c.hi.sd[0]=0;
    // The decoder retains the original call and its delay slot. This owner
    // accounts for all twelve layout instructions before that call.
    c.budget-=12;
    return true;
}

namespace {
struct MenuBackdropTile {
    unsigned descriptor, sprite, texture, x, y, width, height;
};
constexpr MenuBackdropTile menu_backdrop_edges[]{
    {0x4194c0,0x4126c8,49,  0,  0,256,171},
    {0x4194f0,0x4126dc,49,  0,171,171, 85},
    {0x419580,0x412718,50,  0,256,128, 77},
    {0x4192b0,0x4125e8,47,  0,333,256,115},
    {0x418f80,0x412494,45,540,  0,100,115},
    {0x419670,0x41276c,51,547,115, 93, 77},
    {0x419610,0x412758,51,477,192,163,256},
};

// 2bef50 opens the field menu. Its four lists are ordinary atlas sprites,
// not a full-screen wipe. The steady menu and Items call the same list
// renderer; only the opening wrapper is allowed to supply a motion key.
void opening_tile(const Cpu &c,screen_source::Draw &draw) {
    namespace coord=::at1::ui_coordinates::source;
    const auto sprite=c.r[17].w[0],sp=c.r[29].w[0];
    if(sprite<0x412480 || sprite>0x4127bc || !draw.frame || draw.count!=2 ||
       draw.topology!=scene_source::WorldTopology::rectangle || !draw.textured || !draw.fixed_uv ||
       draw.material_only || draw.canvas || draw.paint || draw.caption || draw.hud || draw.linear_cell ||
       draw.effect_geometry || draw.texture.surface || !stack_fits(sp,2456) ||
       ld64(sp+2312)!=0x1163f4 || ld64(sp+2352)!=0x11907c || ld64(sp+2368)!=0x2bf88c ||
       ld64(sp+2432)!=0x2bef44 || ld64(sp+2448)!=0x2befe4)return;
    const auto descriptor=type0_descriptor(sp),motion=ld32(sp+2384);
    if(!motion || motion>kRamSize-180 || motion%4 || motion!=ld32(sp+2400)+44496 ||
       ld64(sp+2408)!=44496)return;
    struct List {unsigned first,count;};
    constexpr List groups[]={{0x4194c0,6},{0x418f50,15},{0x419250,12},{0x419610,6}};
    unsigned group=0;
    while(group<4 && descriptor-groups[group].first>=48*groups[group].count)++group;
    if(group==4 || (descriptor-groups[group].first)%48 || ld32(0x890bc0+4*group)!=groups[group].first ||
       ld32(descriptor)!=sprite || ld32(descriptor+8) || ld32(descriptor+12))return;
    const auto part=motion+44*group;
    const auto x=std::int32_t(ld32(part+20)),y=std::int32_t(ld32(part+24));
    const auto &a=draw.vertices[0],&b=draw.vertices[1];
    if(x < -400 || x>400 || y < -300 || y>300 ||
       a.x!=(coord::gs_origin_x+ld16(descriptor+4)+x)*16u ||
       a.y!=(coord::gs_origin_y+ld16(descriptor+6)+y)*16u ||
       b.x!=a.x+ld16(sprite+10)*16u || b.y!=a.y+ld16(sprite+12)*16u)return;
    const auto &capture=at1_backdrop_source::pending_backdrop;
    if(!capture.menu || !capture.snapshot)return;

    // EE only. A capture owns one opening, including an early confirm/cancel.
    // Stamp the whole call at its first tile: one list can straddle VBlank.
    // A gap, a partial prior list or a restore must leave all four groups at
    // their authored positions. No guest state or input areas are changed.
    struct Point {int x,y;};
    struct Opening {
        std::weak_ptr<const at1_backdrop_source::Snapshot> capture;
        std::uint64_t epoch{},frame{};
        unsigned seen{};
        bool paired{},two_steps{};
        std::array<Point,4> earlier{},prior{},current{};
    };
    static Opening state;
    if(descriptor==groups[0].first) {
        state.two_steps=state.paired;state.earlier=state.prior;
        state.paired=state.epoch==scene_source::visual_epoch && state.frame+1==draw.frame &&
            state.capture.lock()==capture.snapshot && state.seen==39;
        state.epoch=scene_source::visual_epoch;state.frame=draw.frame;
        state.capture=capture.snapshot;state.seen=0;state.prior=state.current;
    }
    ++state.seen;
    state.current[group]={x,y};
    if(!state.paired || draw.frame!=state.frame || state.capture.lock()!=capture.snapshot)return;
    const int dx=x-state.prior[group].x,dy=y-state.prior[group].y;
    if((!dx && !dy) || std::abs(dx)>27 || std::abs(dy)>20)return;
    auto key=std::make_shared<screen_source::EffectGeometry>();
    key->slide={std::int8_t(dx),std::int8_t(dy)};
    if(state.two_steps) {
        const int px=state.prior[group].x-state.earlier[group].x;
        const int py=state.prior[group].y-state.earlier[group].y;
        if(std::abs(px)<=27 && std::abs(py)<=20) {
            key->slide.prior_x=std::int8_t(px);key->slide.prior_y=std::int8_t(py);
        }
    }
    key->count=draw.count;key->endpoint=draw.vertices;key->frame=draw.frame;
    draw.effect_geometry=std::move(key);
}

std::optional<screen_source::Draw> extend_menu_backdrop(const Cpu &c,const screen_source::Draw &draw) {
    namespace coord=::at1::ui_coordinates::source;
    const auto scale=::at1::camera::active_x_scale();
    if(!(scale>0.f && scale<1.f) || draw.count!=2 || draw.topology!=scene_source::WorldTopology::rectangle ||
       !draw.textured || !draw.fixed_uv || draw.material_only || draw.paint || draw.canvas)return {};
    const auto sp=c.r[29].w[0],sprite=c.r[17].w[0];
    const auto *tile=std::find_if(std::begin(menu_backdrop_edges),std::end(menu_backdrop_edges),
        [sprite](const auto &edge) {return edge.sprite==sprite;});
    if(tile==std::end(menu_backdrop_edges) || !stack_fits(sp,2456) ||
       type0_descriptor(sp)!=tile->descriptor || ld64(sp+2312)!=0x1163f4 ||
       ld64(sp+2352)!=0x11907c || ld64(sp+2368)!=0x2bf88c)return {};
    // Items and Help submit the same complete menu atlas directly.
    // The Main wrapper also has an opening caller; admit only the settled
    // menu, so the side panel never borrows moving/fading source tiles.
    const auto caller=ld64(sp+2432);
    if(caller!=0x2c494c && caller!=0x2ccc30 &&
       !(caller==0x2bef44 && ld64(sp+2448)==0x2bf654))return {};
    const auto descriptor=tile->descriptor;
    const auto image=at1_texture_manager::descriptors+tile->texture*at1_texture_manager::stride;
    if(ld32(descriptor)!=sprite || ld32(descriptor+8) || ld32(descriptor+12) ||
       ld16(descriptor+4)!=tile->x || ld16(descriptor+6)!=tile->y ||
       ld16(sprite)!=tile->texture || ld16(sprite+10)!=tile->width || ld16(sprite+12)!=tile->height ||
       draw.texture.image!=at1_texture_manager::image_source(image) || draw.texture.surface)return {};
    constexpr unsigned units=coord::gs_units;
    constexpr unsigned gx=coord::gs_origin_x*units,gy=coord::gs_origin_y*units;
    const auto &a=draw.vertices[0],&b=draw.vertices[1];
    if(a.x!=gx+tile->x*units || b.x!=a.x+tile->width*units || a.y!=gy+tile->y*units ||
       b.y!=a.y+tile->height*units || a.u!=ld16(sprite+2)*units+8 || b.u!=ld16(sprite+6)*units+24 ||
       a.v!=ld16(sprite+4)*units+8 || b.v!=ld16(sprite+8)*units+24)return {};
    const bool left=tile->x==0;
    const auto outer=(coord::gs_origin_x+coord::original_x(left?0:coord::width,coord::Anchor::center,scale))*units;
    const auto fixed=left?std::floor(outer):std::ceil(outer);
    if(fixed<0 || fixed>65535)return {};

    // These are background-only tiles, not a composited menu image. Reflect
    // a bounded strip of their chart so high-frequency detail does not drag
    // one texel across each scanline. Use the same span for every tile: a
    // narrow tile must not change sampling at a horizontal join.
    constexpr auto safe_columns=90u;
    const auto distance=left?a.x-unsigned(fixed):unsigned(fixed)-b.x;
    const auto span=std::min(distance,safe_columns*units);
    auto edge=draw;
    edge.hud.reset();
    edge.vertices[0].x=left?unsigned(fixed):b.x;
    edge.vertices[1].x=left?a.x:unsigned(fixed);
    edge.vertices[0].u=left?a.u+span:b.u-units;
    edge.vertices[1].u=left?a.u:b.u-units-span;
    return edge;
}

bool field_menu_heading(const Cpu &c) noexcept {
    constexpr unsigned widget=0x419760;
    const auto leaf=c.r[29].w[0];
    if(!stack_fits(leaf,2440) || type0_descriptor(leaf)!=widget)return false;
    const auto frame=leaf+96;
    const auto owner=ld32(frame+2224);
    return ld16(widget+4)==130 && ld16(widget+6)==19 && ld16(widget+12)==1 &&
        ld32(frame+2216)==0x1163f4 && ld32(frame+2256)==0x11907c &&
        ld32(frame+2272)==0x11e4e8 && ld32(frame+2304)==0x11e430 &&
        ld32(frame+2336)==0x2bfb88 && owner>=0x100064 && owner<=kRamSize-200 &&
        ld32(frame+2288)==owner && ld32(frame+2320)==owner && ld32(owner)==widget &&
        ld32(owner-100)==0x418170 && ld32(owner+100)==0x426c90 &&
        ld32(owner+8)==0 && ld32(owner+96)==1 && ld32(owner+108)==(20u<<16|209u);
}
}

void Patch::submit_screen(Cpu &c,screen_source::Draw &draw) {
    namespace charge=at1_battle_numbers_source;
    const auto *rail=draw.count==2 ? charge::charge_caption_owner(c,c.r[17].w[0]) : nullptr;
    const bool heading=draw.count==2 && field_menu_heading(c);
    if(rail)charge::detail::paint_charge_placement(*rail,draw);
    if(heading) {
        // The localized heading can own its own wider image bounds. Move
        // those exact endpoints only after its source observer has run.
        const auto dx=compose_ui() ? ::at1::ui_coordinates::source::left_dock_delta() : 0;
        for(auto &vertex:std::span{draw.vertices}.first(2))
            vertex.x=std::uint32_t(int(vertex.x)+dx*16);
        if(draw.paint && draw.paint->bounds) {
            auto &bounds=*draw.paint->bounds;
            bounds[0]=unsigned(int(bounds[0])+dx*16);
            bounds[2]=unsigned(int(bounds[2])+dx*16);
        }
        if(draw.canvas && dx)draw.canvas->wide_origin={{draw.canvas->x+dx,draw.canvas->y}};
    }
    if((rail || heading) && draw.hud) {
        const auto update=[&](auto &v,unsigned i) {
            const auto &position=draw.vertices[i];
            const auto paint=draw.paint && draw.paint->bounds;
            v.actual=v.original=at1_ui_screen::xy(paint?(*draw.paint->bounds)[2*i]:position.x,
                paint?(*draw.paint->bounds)[2*i+1]:position.y,position.z);
        };
        update(draw.hud->first,0);update(draw.hud->second,1);
    }
    auto &pending=encounter_window_;
    if(pending.cpu==&c && draw.hud && draw.hud->first.family==::at1::hud_source::Family::encounter) {
        const auto sp=c.r[29].w[0],sprite=c.r[17].w[0];
        const auto ordinal=pending.count,count=encounter_input_.draw.count;
        constexpr std::array descriptors{at1_encounter_gauge::kList,at1_encounter_gauge::kFillDescriptor,
                                        at1_encounter_gauge::kList+96};
        if(c.r[16].d[0]!=pending.context || ordinal>=count || draw.count!=2 ||
           ld32(sp+40)!=descriptors[ordinal+unsigned(count==2 && ordinal==1)] ||
           !prepared_encounter_pair(sp,sprite,at1_ui_screen::xyz(draw.vertices[0]),at1_ui_screen::xyz(draw.vertices[1])))
            throw std::runtime_error("Native encounter member changed");
        draw.material.second_context=draw.context!=0;
        pending.draws[pending.count++]=std::move(draw);++native_encounter_draws_;
        return;
    }
    if(compose_ui() && at1_battle_hud::submit_harmonics(c,draw,at1_ui_screen::publish))return;
    opening_tile(c,draw);
    at1_ui_screen::publish(c,draw);
    if(compose_ui()) {
        if(const auto edge=extend_menu_backdrop(c,draw)) {
            // The extension changes local vertices only. Retire the same
            // source register values that the original draw just published.
            const auto submit=screen_source::submit.load(std::memory_order_acquire);
            if(!submit || !submit(c,*edge))throw std::runtime_error("Native menu backdrop submission failed");
        }
    }
}

namespace {
bool field_menu_plate(std::uint32_t sp,std::uint32_t sprite,unsigned kind) noexcept {
    if(sprite<0x412220 || sprite>0x4122e8 || kind>1)return false;
    const unsigned bytes=kind==0 ? 144 : 160;
    if(!stack_fits(sp,bytes) || ld32(sp+bytes-8)!=0x117e68)return false;
    const auto descriptor=ld32(sp+bytes-40);
    const auto ram=guest_source_ram();
    if(descriptor>=at1_crafting_pointer::menu_template+3*48 ||
       !at1_crafting_pointer::field_menu_row(ram,sp+bytes,descriptor) || ld16(descriptor+12)!=25)return false;
    const auto base=ld32(descriptor);
    return (base==0x412220 || base==0x412270 || base==0x4122c0) &&
        sprite>=base && sprite-base<60 && (sprite-base)%20==0;
}
}

int Patch::field_menu_text_dx16(const Cpu &c) const noexcept {
    // 131C2C receives the completed glyph run from 13233C. Its font and
    // descriptor live in the type-15 arm of the exact same menu row that
    // emitted the plates and certified the pointer bounds. JP and translated
    // glyphs share these endpoints; the guest pen records are never moved.
    if(!compose_ui())return 0;
    const auto dx=::at1::ui_coordinates::source::left_dock_delta();
    if(!dx)return 0;
    constexpr unsigned glyph_frame=48, draw_frame=2160, font_offset=464;
    constexpr unsigned descriptor=at1_crafting_pointer::menu_template+3*48;
    const auto sp=c.r[29].w[0],widget=sp+glyph_frame+draw_frame;
    if(!stack_fits(sp,glyph_frame+draw_frame+2224) ||
       c.r[29].d[0]!=sp || c.r[16].d[0]!=sp+glyph_frame || c.r[17].d[0]!=widget+font_offset ||
       c.r[21].d[0]!=descriptor || ld64(sp+32)!=0x1324e0 || ld64(widget-16)!=0x117640 ||
       ld32(descriptor)!=0x411100 || ld16(descriptor+12)!=15 ||
       !at1_crafting_pointer::field_menu_row(guest_source_ram(),widget,descriptor))return 0;
    return dx*::at1::ui_coordinates::source::gs_units;
}

void Patch::prepare_camp_timer(Cpu &c) noexcept {
    c.r[22].d[0] = camp_timer_x(c);
}

std::uint64_t Patch::observe_tiled_panel(const Cpu &c, std::uint64_t value) noexcept {
    return party_panel_xyz(c, ld32(ld32(c.r[29].w[0] + 36u)), value);
}

std::uint64_t Patch::camp_timer_x(const Cpu &c) noexcept {
    const auto x=c.r[6].d[0];
    const auto descriptor=c.r[5].w[0];
    constexpr auto first=camp_footer_list+2*48, last=camp_footer_list+6*48;
    if(descriptor<first || descriptor>last || (descriptor-first)%48)return x;
    namespace coord=::at1::ui_coordinates::source;
    const auto scale=::at1::camera::active_x_scale();
    const auto sp=c.r[29].w[0];
    constexpr unsigned origin=coord::gs_origin_x*coord::gs_units;
    // The verified footer also runs without an installed window HUD (classic
    // scene, replay or offscreen). Only Hor+ depends on the active wide frame.
    if(encounter_movie() || (enabled_ && !active_frame_) ||
       !(scale>0.f && scale<=1.f) || x!=origin || c.r[31].d[0]!=0x1163f4)
        return x;
    const auto footer=field_footer(sp);
    if(footer==FieldFooter::none || (footer==FieldFooter::menu && (!enabled_ || scale==1.f)))return x;
    constexpr unsigned positions[]{448,576,588,600,612};
    constexpr unsigned resources[]{0xc265b0,0x40ce90,0x40cf94,0x40ce90,0x40ce90};
    static source_memory_revision::CachedCheck witness;
    if(!witness.matches(source_memory_revision::revision(ram_identity(),Proof::camp_footer), [&] {
        for(unsigned row=0;row<std::size(positions);++row) {
            const auto d=first+row*48;
            if(ld32(d)!=resources[row] || ld16(d+4)!=positions[row] || ld16(d+6)!=7 ||
               ld32(d+12)!=(row?20u:15u))return false;
        }
        return !ld32(camp_footer_list+7*48);
    }))return x;

    // The camp gauge can stay in the scene or dock to the right in the
    // window HUD. Reserve its authored footprint: docking can only move it
    // farther right. The clock must not jump when canvas admission changes.
    constexpr double gauge_left=436, gap=16, last_digit_end=624;
    const auto offset=footer==FieldFooter::camp ? gauge_left-gap-last_digit_end :
        coord::original_x(coord::width,coord::Anchor::center,scale)-coord::width;
    return std::uint64_t(std::int64_t(x)+coord::floor_fixed(offset*coord::gs_units));
}

namespace {
void spread_field_footer(const Cpu &c,screen_source::Draw &draw) noexcept {
    namespace coord=::at1::ui_coordinates::source;
    const auto scale=::at1::camera::active_x_scale();
    const auto sp=c.r[29].w[0];
    if(scale>=1.f || scale<=0.f || !stack_fits(sp,field_footer_frame_bytes+80) ||
       ld64(sp+64)!=0x116940 || ld64(sp+40)!=camp_footer_list || field_footer(sp+80)==FieldFooter::none ||
       ld32(camp_footer_list)!=camp_footer_tile || ld32(camp_footer_list+12)!=5 ||
       ld32(camp_footer_list+16)!=coord::width || ld32(camp_footer_list+20)!=44)return;
    constexpr unsigned x0=coord::gs_origin_x*coord::gs_units, x1=(coord::gs_origin_x+coord::width)*coord::gs_units;
    constexpr unsigned y0=(coord::gs_origin_y+404)*coord::gs_units, y1=(coord::gs_origin_y+coord::height)*coord::gs_units;
    if(draw.vertices[0].x!=x0 || draw.vertices[1].x!=x1 ||
       draw.vertices[0].y!=y0 || draw.vertices[1].y!=y1)return;
    // The tinted tile spans the actual aperture through the ordinary
    // source projection. Keep its original vertical bounds and material.
    draw.vertices[0].x=std::max<std::int64_t>(0,coord::floor_fixed(
        (coord::gs_origin_x+coord::original_x(0.,coord::Anchor::center,scale))*coord::gs_units));
    draw.vertices[1].x=std::min<std::int64_t>(65535,-coord::floor_fixed(
        -(coord::gs_origin_x+coord::original_x(coord::width,coord::Anchor::center,scale))*coord::gs_units));
}
}

void Patch::begin_title_rows(std::uint32_t object,bool press_start) noexcept {
    title_press_start_=press_start;
    title_object_=object;
    title_row_mask_=0;
    title_rows_={};
}
Patch::TitleRows Patch::finish_title_rows(std::uint32_t object) noexcept {
    if (!object || object!=title_object_) return {};
    title_object_=0;
    const auto count=title_press_start_ ? 1u : ld32(object+2408);
    return count && count<=4 && title_row_mask_==(1u<<count)-1 ? title_rows_ : TitleRows{};
}
void Patch::screen_draw(Cpu &c,std::uint32_t sprite,unsigned kind,screen_source::Draw &draw) {
    namespace hp=::at1::hud_source;
    namespace pg=::at1::presented_geometry;
    if(kind==4) {
        if(compose_ui() && category_arrow_call(c))
            for(unsigned i=0;i<draw.count;++i)(void)text_xyz(at1_ui_screen::xyz(draw.vertices[i]));
        return;
    }
    if(draw.count!=2)return;
    if(result_pane_sprite(sprite,draw) || (kind==0 && c.r[31].w[0]==0x114a70 &&
       result_pane_text(c,2352)))draw.projection=screen_source::Projection::source_right_edge;
    if(kind==6 && sprite==camp_footer_tile && compose_ui())spread_field_footer(c,draw);
    namespace title=at1_title_captions;
    if(kind==0 && sprite>=title::first_sprite &&
       sprite<title::first_sprite+title::captions.size()*title::sprite_stride &&
       (sprite-title::first_sprite)%title::sprite_stride==0 && (title_object_ || title::enabled())) {
        const auto sp=c.r[29].w[0];
        const auto descriptor=type0_descriptor(sp);
        if(title_sprite(sp,descriptor,sprite)) {
            const auto caption=(sprite-title::first_sprite)/title::sprite_stride;
            if(title::enabled())title::paint(c,caption,draw);
            // The root list draws each available action as a pair of sprite
            // endpoints. Background title draws while a child is open use a
            // different caller, including when they reuse the same records.
            const bool start=!caption && title_press_start_ && ld32(sp+2432)==0x2d3580;
            if(title_object_ && (start || (caption && !title_press_start_ && ld32(sp+2432)==0x2d358c))) {
                const auto row=start ? 0u : (descriptor-0x42d8f0)/144;
                if(row>=4 || (!start && ld32(title_object_+2392+4*row)!=(caption-1)/2) ||
                   (title_row_mask_&(1u<<row))) {
                    title_object_=0;
                } else {
                    namespace coord=::at1::ui_coordinates::source;
                    const auto a=coord::gs_point(at1_ui_screen::xyz(draw.vertices[0]));
                    const auto b=coord::gs_point(at1_ui_screen::xyz(draw.vertices[1]));
                    if (a.x<b.x && a.y<b.y) {
                        title_rows_[row]={a.x,a.y,b.x,b.y};
                        title_row_mask_|=1u<<row;
                    }
                }
            }
        }
    }
    const auto sp=c.r[29].w[0];
    const bool wide=compose_ui();
    Panel observed;
    if (wide && kind!=7) {
        observed=kind==3 ? Panel{category_arrow_call(c)?Panel::center:Panel::unknown} : panel(sp,sprite);
        if (observed.placement) frame_ui_+=2;
        if (observed.capture) {
            for (const auto &v:std::span{draw.vertices}.first(2))
                observed.capture->append(at1_ui_screen::xyz(v),observed.limit);
        }
    }
    const bool menu_plate=field_menu_plate(sp,sprite,kind);
    if(wide && menu_plate) {
        const int offset=::at1::ui_coordinates::source::left_dock_delta()*16;
        for(auto &vertex:std::span{draw.vertices}.first(draw.count))
            vertex.x=std::uint32_t(int(vertex.x)+offset);
    }
    if(!hp::enabled.load(std::memory_order_acquire) || !draw.frame)return;
    if(stack_fits(sp,96) && ld64(sp+48)==0x114a70 && ld64(sp+80)==0x118b90 &&
       encounter_gauge_sprite(sp,ld32(sp+40),sprite)) {
        // The gauge belongs to the field author even inside a menu. Claim
        // it before issuing pointer parts, whose ordinal and invocation
        // would invalidate the encounter proof if only the family changed.
        if(!classic_camp_encounter(sp+encounter_tail_frame_bytes))
            source_pair(c,draw,hp::Family::encounter);
        return;
    }
    const bool advance=dialogue_advance_sprite(sp,sprite);
    // The slot list owns its continuation sprite. It is not interactive
    // geometry for a menu pointer roster or a window-edge HUD image.
    if(advance && memory_card_advance(sp))return;
    // The item-sheet Page key is not a hit target. A keyboard canvas can
    // replace this primitive after observation, so it must never reserve an
    // ordinal in the interactive roster. Keep the same proof across devices.
    const bool page_hint=kind==0 && sprite==at1_item_sheet::page_sprite &&
        pg::active.identity.owner==unsigned(at1_desktop_pointer::Owner::items) &&
        at1_item_sheet::page_hint(c.r[29].d[0]);
    // Each menu row draws the same type-25 backing plate. Its stretched
    // middle is visible in both layouts, including when the outer cap clips.
    const bool main_menu=pg::active.identity.owner==unsigned(at1_desktop_pointer::Owner::main_menu);
    const bool row_body=menu_plate && kind==1 && sprite==0x412234;
    if(pg::active && pg::active.identity.source==draw.frame && !page_hint && (!main_menu || row_body)) {
        const auto ordinal=pg::issue();
        // 1163B0 saves the row loop's $s1 at list_sp+8. The type-1 writer
        // and widget have 160- and 2224-byte frames below that list.
        if(main_menu && ld32(sp+160+2224+8)!=ordinal) {pg::reject();return;}
        if(ordinal>=hp::capacity) {pg::reject();draw.hud.reset();return;}
        source_pair(c,draw,hp::Family::pointer_group);
        if(!draw.hud) {pg::reject();return;}
        for(auto *v:{&draw.hud->first,&draw.hud->second}) {
            v->owner=pg::active.identity.owner;v->reserved=ordinal;
            v->epoch=pg::active.packet_epoch;v->scene_invocation=pg::active.identity.serial;
        }
    }
    const bool panel=wide && kind!=3 && kind!=7 ? observed.placement==Panel::battle : at1_battle_hud::panel(sp,sprite);
    if(panel || advance) {
        const auto family=panel ? hp::Family::party : hp::Family::dialogue_advance;
        if(draw.hud)draw.hud->first.family=draw.hud->second.family=family;
        else source_pair(c,draw,family);
    }
    if(kind==0 || kind==3)portrait_draw(c,kind,draw);
    if(kind==0 || kind==1)at1_battle_hud::record_party_sprite(c,kind==1,draw);
    if(kind==6)at1_battle_hud::record_burst_fill(c,draw);
    if(wide && at1_battle_hud::place_burst_gauge(c,kind,sprite,draw) && draw.hud) {
        for(unsigned i=0;i<2;++i) {
            auto &proof=i ? draw.hud->second : draw.hud->first;
            proof.original=proof.actual=at1_ui_screen::xyz(draw.vertices[i]);
        }
    }
}
void Patch::result_leaf_aperture(const Cpu &c,screen_source::Primitive &draw) noexcept {
    if(draw.projection!=screen_source::Projection::scene || draw.count!=2 ||
       draw.vertices[1].x<=(1728u+640u)*16u)return;
    const auto sp=c.r[29].w[0],ra=c.r[31].w[0];
    // These two leaf writers publish directly, so they do not pass through
    // screen_draw: Type 15 glyphs and the clipped Type 3 item-row divider.
    if((ra==0x1324e0 && result_pane_text(c,4464)) ||
       (ra==0x116940 && stack_fits(sp,2344) && ld64(sp+64)==ra &&
        result_pane_text(c,2336)))
        draw.projection=screen_source::Projection::source_right_edge;
}

void Patch::hud_number_draw(const Cpu &c,screen_source::Draw &draw) noexcept {
    const auto sp=c.r[29].w[0];
    const bool battle=at1_battle_hud::number(sp);
    if(result_pane_text(c,6608)) draw.projection=screen_source::Projection::source_right_edge;
    if (compose_ui() && (battle || centered_number(sp))) frame_ui_+=2;
    if (battle) source_pair(c,draw,::at1::hud_source::Family::party);
}
void Patch::hud_bar_draw(const Cpu &c,screen_source::Draw &draw) noexcept {
    const auto sp=c.r[29].w[0];
    const bool battle=at1_battle_hud::bar(sp);
    if (compose_ui() && (battle || centered_bar(sp))) frame_ui_+=2;
    if (battle) source_pair(c,draw,::at1::hud_source::Family::party);
}

void Patch::begin_shop_capture(std::uint32_t owner) noexcept {
    shop_endpoints_={};shop_owner_=owner;shop_epoch_=active_frame_;
    shop_recording_=shop_rows_=0;shop_failed_=false;
    if(!compose_ui()||!owner||!stack_fits(owner,73584)){shop_owner_=0;shop_failed_=true;}
}
bool Patch::consume_shop_row(std::uint32_t descriptor,std::uint32_t x,std::uint32_t y,
                             std::uint32_t width,std::uint32_t height) noexcept {
    const auto pairs=shop_endpoints_;shop_endpoints_={};
    const auto recording=shop_recording_;shop_recording_=0;
    auto fail=[&]{shop_failed_=true;return false;};
    constexpr unsigned first=0x429510+72*48,atlas=0x411570;
    if(!compose_ui()||shop_failed_||!shop_owner_||shop_epoch_!=active_frame_ ||
       recording!=descriptor||descriptor<first||descriptor>=first+5*48||(descriptor-first)%48 ||
       width!=271*16||height!=44*16||x>65535-width||y>65535-height)return fail();
    const auto bit=1u<<((descriptor-first)/48);if(shop_rows_&bit)return fail();
    const unsigned left=ld16(atlas+10)*16,right=ld16(atlas+50)*16;
    const unsigned top=ld16(atlas+12)*16,bottom=ld16(atlas+132)*16;
    if(!left||!right||!top||!bottom||left+right>=width||top+bottom>=height)return fail();
    const unsigned xs[]{x,x+left,x+width-right,x+width},ys[]{y,y+top,y+height-bottom,y+height};
    for(unsigned part=0;part<9;++part){
        if (!pairs[part].matches(xs[part%3],ys[part/3],xs[part%3+1],ys[part/3+1])) return fail();
    }
    shop_rows_|=bit;return true;
}
bool Patch::consume_shop_draw(std::uint32_t owner,unsigned selected_row) noexcept {
    const bool complete=compose_ui()&&!shop_failed_&&shop_owner_==owner&&shop_owner_&&
        shop_epoch_==active_frame_&&selected_row<5&&shop_rows_==(1u<<selected_row)&&!shop_recording_;
    begin_shop_capture(0);return complete;
}

void Patch::begin_party_capture(std::uint32_t grid) noexcept {
    party_endpoints_={};party_grid_=grid;party_recording_=party_frames_=party_sealed_=0;party_failed_=false;
    if(!grid||(grid&15)||grid>kRamSize-53056){party_grid_=0;party_failed_=true;}
}
bool Patch::consume_party_frame(std::uint32_t card,std::uint32_t x,std::uint32_t y,
                                std::uint32_t width,std::uint32_t height) noexcept {
    const auto pairs=party_endpoints_;party_endpoints_={};
    const auto recording=party_recording_;party_recording_=0;
    auto fail=[&]{party_failed_=true;return false;};
    if(!compose_ui()||party_failed_||!party_grid_||recording!=card||card<party_grid_+16||
       (card-party_grid_-16)%5360||(card-party_grid_-16)/5360>=8||
       width!=192*16||height!=94*16||x>65535-width||y>65535-height)return fail();
    const unsigned index=(card-party_grid_-16)/5360,bit=1u<<index;
    if(party_frames_&bit)return fail();
    constexpr unsigned atlas=0x411020;
    const unsigned left=ld16(atlas+10)*16,right=ld16(atlas+50)*16;
    const unsigned top=ld16(atlas+12)*16,bottom=ld16(atlas+132)*16;
    const int shadowx=static_cast<std::int16_t>(ld16(atlas+196))*16,shadowy=static_cast<std::int16_t>(ld16(atlas+198))*16;
    if(!left||!right||!top||!bottom||left+right>=width||top+bottom>=height||
       std::int64_t(x)-shadowx<0||std::int64_t(y)-shadowy<0||
       std::int64_t(x)+width+shadowx>65535||std::int64_t(y)+height+shadowy>65535||
       std::int64_t(width)+2*shadowx<=0||std::int64_t(height)+2*shadowy<=0)return fail();
    const unsigned xs[]{x,x+left,x+width-right,x+width},ys[]{y,y+top,y+height-bottom,y+height};
    for(unsigned part=0;part<10;++part){
        if(part==4){if(pairs[part].count)return fail();continue;} // original type14 suppresses centre
        unsigned x0,y0,x1,y1;
        if(part==9){x0=std::int64_t(x)-shadowx;y0=std::int64_t(y)-shadowy;x1=std::int64_t(x)+width+shadowx;y1=std::int64_t(y)+height+shadowy;}
        else {x0=xs[part%3];x1=xs[part%3+1];y0=ys[part/3];y1=ys[part/3+1];}
        if (!pairs[part].matches(x0,y0,x1,y1)) return fail();
    }
    party_frames_|=bit;return true;
}
bool Patch::seal_party_card(const Cpu&c) noexcept {
    const auto sp=c.r[29].w[0],card=c.r[17].w[0];
    auto fail=[&]{party_failed_=true;return false;};
    if(!compose_ui()||party_failed_||!party_grid_||!stack_fits(sp,280)||
       ld32(sp+192)!=0x2c18f4||ld32(sp+248)!=0x2c22d4||ld32(sp+272)!=0x327d34||
       card<party_grid_+16||(card-party_grid_-16)%5360||(card-party_grid_-16)/5360>=8)return fail();
    if (!valid_target_card(card)) return fail();
    const auto bit=1u<<((card-party_grid_-16)/5360);
    if(!(party_frames_&bit)||(party_sealed_&bit)||party_recording_)return fail();
    party_sealed_|=bit;return true;
}
bool Patch::consume_party_grid(std::uint32_t grid,std::uint32_t visible_mask) noexcept {
    const bool result=compose_ui()&&!party_failed_&&grid==party_grid_&&visible_mask&&
        !(visible_mask&~255u)&&party_frames_==visible_mask&&party_sealed_==visible_mask&&!party_recording_;
    begin_party_capture(0);return result;
}

void Patch::begin_list_capture() noexcept { list_endpoints_={}; }

bool Patch::consume_list_row(std::uint32_t atlas, std::uint32_t x,
                            std::uint32_t y, std::uint32_t width, std::uint32_t height) noexcept {
    const bool match=compose_ui() && atlas>=0x411480 && atlas<=0x411520 && (atlas-0x411480)%80==0 &&
        strip_matches(&list_endpoints_[(atlas-0x411480)/80*3],atlas,x,y,width,height);
    begin_list_capture(); // a duplicate/partial draw cannot reuse stale endpoints
    return match;
}

std::uint64_t Patch::text_xyz(std::uint64_t xyz) noexcept {
    if (!compose_ui()) return xyz;
    ++frame_ui_;
    return wide_gs_xyz(xyz);
}

void Patch::observe_text_cache_miss(const Cpu &c,unsigned vertices) noexcept {
    const auto stack = std::uint64_t(c.r[29].w[0]);
    // Saved caller at +48 belongs to 13288c's exact 64-byte frame. Only the
    // font-cache-miss call (not arbitrary coloured-rectangle users) is covered.
    if (!compose_ui() || stack > kRamSize-64 || (stack & 15) ||
        ld32(std::uint32_t(stack+48)) != 0x1320ac ||
        c.r[18].w[0] != 0x58ded0 || c.r[19].w[0] != 0x58dee0) return;
    frame_ui_+=vertices;
}

void Patch::movie_packet() noexcept {
    movie_observed_ = true; // source observation is independent of the geometry patch
    if (enabled_ && active_frame_) ++frame_movies_;
}

Patch &session() noexcept { static Patch instance; return instance; }
} // namespace ps2::at1_widescreen



