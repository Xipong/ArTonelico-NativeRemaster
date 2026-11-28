#pragma once

#include "../../engine/include/at1/effect_recipe_compiler.hpp"
#include "at1_authored_effect_ingress.hpp"
#include "at1_hse_actor_session.hpp"
#include "at1_hse_source_calls.hpp"
#include "at1_native_effect_assets.hpp"
#include "at1_scene_source.hpp"
#include "at1_geometry.hpp"
#include "ps2/memory.hpp"

#include <cstring>
#include <type_traits>
#include <unordered_map>

namespace ps2::at1_effect_recipe_binding {
namespace recipe = ::at1::effect_recipe;
namespace model = ::at1::effect_author;
namespace assets = at1_native_effect_assets;

struct SceneClip {
    model::ClipTransform chart;
    // From the scene owner. nullopt means *known* no extra inherited scissor.
    // If the scene owner does not know its clip, do not call the binding.
    std::optional<model::Scissor> inherited;
};

enum class Refusal {
    none, call, actor, wave, scene, surface_layout, projection, hse_owner,
    hse_payload, image, recipe, allocation, mode5, plain, layered, opacity, horizontal_wave=wave, mode17=wave
};

template<class Input> struct BoundInput {
    model::Group group;
    Input input;
    ::at1::effect_projection::Matrix projection;
    // For a later owner of the ordered EE writes, not a lifetime handle.
    std::uint32_t effect_address;
    // +120 is shifted by the original HSE author into texture-coordinate
    // staging. The full +122 word is the loader's resource ID; the recipe's
    // legacy color_mask field carries only its low byte, not a material mask.
    std::uint16_t hse_texture_word, hse_resource_id;
    // This is a geometry/resource result, NOT a render admission receipt.
    // It leaves the per-part TEX/CLUT selector and indexed alpha policy,
    // exact sampling & fixed-function TEST/blend/depth state, and any scene
    // target/write-mask/allocator effects to their respective owners. Group
    // materials describe native draw policy, not exact retail TEST state.
};

template<class Input> struct BoundResult {
    std::optional<BoundInput<Input>> value;
    Refusal refusal{};
};
using Bound = BoundInput<recipe::WaveInput>;
using Result = BoundResult<recipe::WaveInput>;
using Mode5Result = BoundResult<recipe::Mode5Input>;
using PlainResult = BoundResult<recipe::PlainInput>;
using LayeredResult = BoundResult<recipe::LayeredInput>;

namespace detail {
inline std::span<const std::uint8_t> ram(std::uint64_t address, std::size_t size) noexcept {
    if (!address || address >= kRamSize || size > kRamSize-address) return {};
    return {PS2_RAM+address,size};
}

template<class T> inline T read(std::uint64_t address) noexcept {
    const auto src=ram(address,sizeof(T));
    return src.empty() ? T{} : recipe::detail::le<T>(src,0);
}

template<std::size_t N> inline bool copy(std::uint64_t address, std::array<std::uint8_t,N> &dst) noexcept {
    const auto src=ram(address,N);
    if (src.empty()) return false;
    std::memcpy(dst.data(),src.data(),N);
    return true;
}

inline constexpr std::uint32_t hse_registry=0x00c265e0;
inline std::uint32_t hse_owner(std::uint32_t table,std::uint16_t resource) noexcept {
    if (!table || (table&15) || resource>=414) return 0;
    std::uint32_t owner=0;
    for (unsigned i=0;i<32;++i) {
        const auto slot=hse_registry+20*i;
        if (read<std::uint32_t>(slot+4)!=table) continue;
        if (owner || read<std::uint16_t>(slot)!=resource) return 0;
        owner=slot;
    }
    return owner;
}

// Source lifetimes follow the effect constructors, actor resets and resource
// releases in field and battle. The 20 field slots also retain their original
// cel identity proof from the owner link published by 0x175168.
class HseMotionActors {
    using Event=at1_authored_effect_ingress::HseMotionEvent;
    static constexpr std::uint32_t pool_slot=0x0060bba0, effect_offset=0x6fb90;
    static constexpr unsigned count=20, effect_size=264, owner_size=4224;
    struct Binding {
        std::uint32_t effect{},owner{},actor{},table{},registry{};
        std::uint16_t resource{};
        friend bool operator==(const Binding &,const Binding &)=default;
    };
    struct NoDrawReceipt { ::at1::hse_owner_epoch::Ticket actor{}; std::uint64_t draw_sequence{}; };
    ::at1::hse_actor_session::Session<NoDrawReceipt,count> lifetime_;
    std::array<Binding,count> active_{};
    struct Instance { Binding binding;std::uint64_t generation{}; };
    std::unordered_map<std::uint32_t,Instance> instances_;
    std::uint64_t machine_{},next_instance_{};

    void clear() noexcept { lifetime_.clear_ownership(); active_={};instances_.clear(); }
    void retire(unsigned i) noexcept {
        if(active_[i].effect)instances_.erase(active_[i].effect);
        lifetime_.retire(i+1);active_[i]={};
    }
    static std::optional<unsigned> index(std::uint64_t effect) noexcept {
        const auto pool=read<std::uint32_t>(pool_slot);
        const auto start=std::uint64_t(pool)+effect_offset;
        if (!pool || effect<start || effect>=start+count*effect_size ||
            (effect-start)%effect_size || ram(effect,effect_size).empty()) return {};
        return static_cast<unsigned>((effect-start)/effect_size);
    }
    static Binding binding(std::uint32_t effect,std::uint32_t owner,
                           std::uint32_t resolved_registry=0) noexcept {
        const auto pool=read<std::uint32_t>(pool_slot);
        if (!pool || owner<pool || (owner-pool)%owner_size || (owner-pool)/owner_size>=100 ||
            ram(owner,owner_size).empty() || read<std::uint8_t>(owner+26)!=1 ||
            !(read<std::uint64_t>(owner+4208)&(1ull<<40)) || read<std::uint32_t>(owner+3812)!=effect ||
            !(read<std::uint64_t>(effect+256)&256)) return {};
        const auto actor=owner+32;
        if (read<std::uint32_t>(effect+8)!=actor) return {};
        const auto table=read<std::uint32_t>(actor+8);
        const auto resource=read<std::uint16_t>(actor+122);
        const auto registry=resolved_registry ? resolved_registry : hse_owner(table,resource);
        if (!registry) return {};
        return {effect,owner,actor,table,registry,resource};
    }
public:
    bool synchronize(std::uint64_t machine) noexcept {
        if (machine!=machine_) { clear(); machine_=machine; }
        return machine!=0;
    }
    void observe(const Cpu &c,Event event) noexcept {
        if (!machine_) return;
        const auto arg=c.r[4].d[0];
        switch (event) {
        case Event::commit: {
            // 0x17522c, after the active-bit store. The inactive and full
            // pool branches jump past this point, not to this callback.
            const auto effect=c.r[14].d[0], owner=c.r[16].d[0];
            const auto i=index(effect);
            if (!i) return;
            retire(*i);
            if (owner>=kRamSize) return;
            const auto b=binding(static_cast<std::uint32_t>(effect),static_cast<std::uint32_t>(owner));
            if (b.registry && lifetime_.complete_reset(lifetime_.begin_reset(*i+1))) active_[*i]=b;
            return;
        }
        case Event::effect_reset:
            if (const auto i=index(arg)) retire(*i);
            if(arg<kRamSize)instances_.erase(static_cast<std::uint32_t>(arg));
            return;
        case Event::owner_retire:
            for (unsigned i=0;i<count;++i) if (arg && active_[i].owner==arg) retire(i);
            std::erase_if(instances_,[&](const auto &entry){return arg && entry.second.binding.owner==arg;});
            return;
        case Event::pool_reset: clear(); return;
        case Event::actor_reset: {
            if (arg>=kRamSize || !::at1::hse_source_calls::reset_entry({PS2_RAM,kRamSize},
                {c.r[4].w[0],c.r[29].w[0],c.r[31].d[0]})) return;
            for (unsigned i=0;i<count;++i) if (active_[i].actor==arg) retire(i);
            std::erase_if(instances_,[&](const auto &entry){return entry.second.binding.actor==arg;});
            return;
        }
        case Event::resource_release:
            // 0x12a528 only frees the backing spans for non-positive refs.
            if (arg<hse_registry || arg>=hse_registry+20*32 || read<std::int16_t>(arg+2)>0) return;
            [[fallthrough]];
        case Event::resource_reset:
            for (unsigned i=0;i<count;++i) if (arg && active_[i].registry==arg) retire(i);
            std::erase_if(instances_,[&](const auto &entry){return arg && entry.second.binding.registry==arg;});
            return;
        }
    }
    std::uint64_t identity(std::uint32_t effect,std::uint32_t actor,std::uint32_t owner,
                           std::uint32_t registry) {
        if(!machine_ || ram(effect,effect_size).empty() || ram(actor,160).empty() || !owner ||
           read<std::uint32_t>(effect+8)!=actor ||
           !(read<std::uint64_t>(effect+256)&256))return 0;
        const Binding current{effect,owner,actor,read<std::uint32_t>(actor+8),registry,read<std::uint16_t>(actor+122)};
        auto &instance=instances_[effect];
        if(instance.binding!=current || !instance.generation) {
            if(next_instance_==UINT64_MAX)return 0;
            instance={current,++next_instance_};
        }
        return instance.generation;
    }
    recipe::Source::HseMotion current(std::uint32_t effect,std::uint32_t actor,std::uint32_t table,
                                      std::uint16_t resource,std::uint32_t resolved_registry) noexcept {
        if (!machine_) return {};
        const auto i=index(effect);
        if (!i || !active_[*i].registry) return {};
        const auto &b=active_[*i];
        // A snapshot in this synchronous bind already resolved this table and
        // resource. Still compare the live pool link and actor fields below.
        if (b.effect!=effect || b.actor!=actor || b.table!=table || b.resource!=resource ||
            binding(effect,b.owner,resolved_registry)!=b) { retire(*i); return {}; }
        return {lifetime_.current(*i+1).epoch,resource};
    }
};

struct Resources {
    using Pose=::at1::hse_source::Pose;
    using Slots=std::array<std::int16_t,32>;
    struct Descriptor {
        std::uint32_t commands{},counts{},parts{};
        std::uint8_t cels{},groups{};
    };
    struct Relocation {
        std::array<std::uint32_t,127> parts{};
        std::array<std::uint8_t,127> counts{};
    };
    struct HseAsset {
        std::vector<std::uint8_t> source;
        unsigned counts_at{},parts_at{},cels{},groups{};
        // This is part of the existing immutable source lease. Image slots
        // select material variants; a cel is decoded once on first use.
        mutable std::map<Slots,std::vector<std::shared_ptr<const Pose>>> poses;
        mutable std::weak_ptr<const Relocation> validated_row;
        std::shared_ptr<const Pose> select(unsigned cel,const Slots &slots) const {
            if(cel>=cels)return {};
            auto &variants=poses[slots];
            if(variants.empty())variants.resize(cels);
            if(!variants[cel]) {
                auto selected=::at1::hse_source::pose(source,cel,slots);
                if(!selected)return {};
                variants[cel]=std::make_shared<const Pose>(std::move(*selected));
            }
            return variants[cel];
        }
    };
    const assets::Session &session;
    std::uint32_t table;
    std::int16_t animation;
    std::uint16_t resource_id;
    std::shared_ptr<const HseAsset> hse;
    Refusal refusal{};

    bool snapshot_hse(std::uint32_t owner) {
        // The loader's descriptor, relocation row and immutable HSE allocation
        // use the same selective write/free owner as Qmap and HiP. Warm draws
        // only acquire their existing leases and select a cel; source scans,
        // byte copies and part decoding occur after actual resource changes.
        at1_geometry::observe_world_resources();
        auto &resources=at1_geometry::world_resources;
        const auto n=read<std::uint16_t>(owner+16);
        const auto arena=read<std::uint32_t>(owner+8), allocations=read<std::uint32_t>(owner+12);
        if (animation<0 || animation>=n || n>49 || (arena&15) || (allocations&15) ||
            ram(table,n*20u).empty() || ram(arena,n*648u).empty() || ram(allocations,n*4u).empty()) return false;
        const auto descriptor=table+20u*animation,row=arena+648u*animation;
        const auto start=read<std::uint32_t>(std::uint64_t(allocations)+4u*animation);
        const auto desc=resources.get_object<Descriptor>(descriptor,20,[&]{return ram(descriptor,20);},
            [](Descriptor &out,std::span<const std::uint8_t> src) {
                out={recipe::detail::le<std::uint32_t>(src,4),recipe::detail::le<std::uint32_t>(src,12),
                    recipe::detail::le<std::uint32_t>(src,16),src[0],src[8]};return true;
            });
        if (!desc || !start || (start&15) || desc->commands!=std::uint64_t(start)+12 ||
            desc->counts!=row+516 || desc->parts!=row+4) return false;
        refusal=Refusal::hse_payload;
        hse=resources.find_object<HseAsset>(start);
        if(!hse) {
            const auto head=ram(start,12);
            if (head.empty() || head[0]!='H' || head[1]!='S' || head[2]!='E') return false;
            const auto cels=head[3],groups=head[4];
            const auto commands=recipe::detail::le<std::uint16_t>(head,8);
            if(!cels || !groups || groups>127 || commands>128 || cels>commands)return false;
            const auto aligned=[](unsigned v){return (v+3)&~3u;};
            const unsigned counts_at=12+aligned(commands*10),parts_at=counts_at+aligned(groups);
            const auto counts=ram(std::uint64_t(start)+counts_at,groups);
            if(counts.empty())return false;
            unsigned total{};
            for(const auto count:counts) {if(count>127)return false;total+=count;}
            const unsigned bytes=parts_at+28u*total;
            hse=resources.get_object<HseAsset>(start,bytes,[&]{return ram(start,bytes);},
                [&](HseAsset &out,std::span<const std::uint8_t> src) {
                    out.source.assign(src.begin(),src.end());out.counts_at=counts_at;out.parts_at=parts_at;
                    out.cels=cels;out.groups=groups;return true;
                });
            if(!hse)return false;
        }
        if(desc->cels!=hse->cels || desc->groups!=hse->groups)return false;
        const auto relocated=resources.get_object<Relocation>(row,648,[&]{return ram(row,648);},
            [](Relocation &out,std::span<const std::uint8_t> src) {
                for(unsigned i=0;i<127;++i) {
                    out.parts[i]=recipe::detail::le<std::uint32_t>(src,4+4*i);out.counts[i]=src[516+i];
                }
                return true;
            });
        if(!relocated)return false;
        if(hse->validated_row.lock()!=relocated) {
            unsigned total{};
            for(unsigned i=0;i<hse->groups;++i) {
                const auto count=hse->source[hse->counts_at+i];
                if(relocated->counts[i]!=count || relocated->parts[i]!=std::uint64_t(start)+hse->parts_at+28u*total)return false;
                total+=count;
            }
            hse->validated_row=relocated;
        }
        refusal=Refusal::none;return true;
    }

    static std::shared_ptr<const Pose> pose(void *p,const recipe::Actor &a) {
        auto &r=*static_cast<Resources *>(p);
        if (a.animation_table==r.table && a.animation==r.animation && a.cel>=0 && r.hse) {
            if(auto selected=r.hse->select(a.cel,a.image_slots))return selected;
        }
        r.refusal=Refusal::hse_payload;return {};
    }
    static assets::Image image(void *p,std::uint16_t ordinal) {
        auto &r=*static_cast<Resources *>(p);
        if (const auto lease=r.session.lookup(assets::ImageId{ordinal})) return lease->image;
        r.refusal=Refusal::image;
        return {};
    }
};
// Only at the executable-pinned dispatcher hooks. There
// must be no yielding, guest mutation or deferred RAM lookup while binding.
// c.pc is not authoritative for an AOT label; use the hook, call ABI and
// stack-saved caller. These retail callers establish the raw camera, source
// model/billboard basis and context before dispatch (0x1db8b8 / 0x130414).
enum class Author { wave, mode5, plain, layered };
template<Author Kind> inline auto bind_author(const Cpu &c, SceneClip scene, const assets::Session &session,
                                             HseMotionActors *motion=nullptr) noexcept {
    using Input = std::conditional_t<Kind==Author::mode5,recipe::Mode5Input,
        std::conditional_t<Kind==Author::plain,recipe::PlainInput,
        std::conditional_t<Kind==Author::layered,recipe::LayeredInput,recipe::WaveInput>>>;
    using Output = BoundResult<Input>;
    using recipe::detail::le;
    const auto reject=[](Refusal reason) -> Output { return {{},reason}; };
    // Mode 5/layered set a0=s0 in their JAL delay slot. The direct call's
    // a0 is the actor, while s0 still owns the effect. Only the wave hook
    // arrives with a0/a1 prepared as effect/axis.
    const auto effect=c.r[Kind==Author::wave ? 4 : 16].w[0], gp=c.r[28].w[0], sp=c.r[29].w[0];
    if ((Kind==Author::wave && (c.r[4].d[0]!=effect || c.r[5].d[0]>1)) || c.r[16].d[0]!=effect ||
        c.r[28].d[0]!=gp || c.r[29].d[0]!=sp || (effect&7) || (sp&15)) return reject(Refusal::call);
    const auto caller=detail::read<std::uint64_t>(std::uint64_t(sp)+8);
    if (caller!=0x1db8e8 && caller!=0x130448) return reject(Refusal::call);

    std::array<std::uint8_t,264> effect_bytes{};
    std::array<std::uint8_t,160> actor_bytes{};
    if (!detail::copy(effect,effect_bytes)) return reject(Refusal::call);
    const auto actor=le<std::uint32_t>(effect_bytes,8);
    if ((actor&7) || !detail::copy(actor,actor_bytes)) return reject(Refusal::actor);
    auto input=[&] {
        if constexpr (Kind==Author::mode5) return recipe::read_mode5(effect_bytes,actor_bytes);
        else if constexpr (Kind==Author::plain) return recipe::read_plain(effect_bytes,actor_bytes);
        else if constexpr (Kind==Author::layered) return recipe::read_layered(effect_bytes,actor_bytes);
        else return recipe::read_wave(effect_bytes,actor_bytes);
    }();
    if (!input) return reject(Kind==Author::mode5 ? Refusal::mode5 : Kind==Author::plain ? Refusal::plain :
        Kind==Author::layered ? Refusal::layered : Refusal::wave);
    if constexpr (Kind==Author::plain || Kind==Author::layered) {
        // The source owner at 0x10df5c publishes its palette alpha policy
        // here. The ordinary surface and direct-HSE shortcuts inherit it;
        // they do not configure TEXA themselves. This is game-authored
        // state, never reconstructed from a GIF stream or GS register.
        constexpr auto opacity=0x00c26520u;
        if (detail::read<std::uint32_t>(opacity)!=128 || detail::read<std::uint32_t>(opacity+4)!=128 ||
            detail::read<std::uint32_t>(opacity+8)!=1) return reject(Refusal::opacity);
    }
    if constexpr (Kind==Author::wave) {
        if (c.r[5].d[0]!=unsigned(recipe::horizontal_wave_mode(input->mode,input->subtype)))
            return reject(Refusal::call);
    } else if constexpr (Kind==Author::plain) {
        if (!recipe::detail::bit(input->flags,10) || c.r[4].d[0]!=actor || c.r[5].d[0]!=1 ||
            c.r[6].d[0] || c.r[8].d[0] || c.r[7].sd[0]!=input->rotation_phase ||
            (input->mode!=0 && recipe::detail::bit(input->flags,13) && input->actor.material.rgba[3]!=128))
            return reject(Refusal::call);
    }

    std::array<std::uint8_t,18> globals{};
    if (gp<=26616 || !detail::copy(gp-26616,globals) ||
        !globals[0] || !scene.chart.width || !scene.chart.height) return reject(Refusal::scene);
    if (globals[1]!=unsigned(recipe::detail::bit(input->flags,9)) ||
        le<std::uint16_t>(globals,2)!=256 || le<std::uint16_t>(globals,4)!=256 ||
        globals[6]!=8 || globals[7]!=8) return reject(Refusal::surface_layout);
    auto clip=scene.inherited;
    if (le<std::int16_t>(globals,8)) {
        // 0x17ae20 / 0x179c84 program this box instead of inheriting it.
        clip=model::Scissor{le<std::int16_t>(globals,10),le<std::int16_t>(globals,12),
                            le<std::int16_t>(globals,14),le<std::int16_t>(globals,16)};
    }
    if (clip && (clip->left<0 || clip->top<0 || clip->right>2047 || clip->bottom>2047 ||
                 clip->left>clip->right || clip->top>clip->bottom)) return reject(Refusal::scene);
    ::at1::effect_projection::Matrix matrix{};
    for (unsigned col=0;col<4;++col) for (unsigned row=0;row<4;++row) {
        matrix[col][row]=detail::read<float>(0x00d01850u+208+16*col+4*row);
        if (!std::isfinite(matrix[col][row])) return reject(Refusal::projection);
    }
    try {
        const auto plan=[&] {
            if constexpr (Kind==Author::mode5) return recipe::plan_mode5(*input,true);
            else if constexpr (Kind==Author::plain) return recipe::plan_plain(*input,true);
            else if constexpr (Kind==Author::layered) return recipe::plan_layered(*input,true);
            else return recipe::plan_wave(*input,true);
        }();
        if (!plan) return reject(Refusal::recipe);
        const auto resource_id=le<std::uint16_t>(actor_bytes,122);
        detail::Resources res{session,input->actor.animation_table,input->actor.animation,
                              resource_id,{},Refusal::hse_owner};
        const bool direct_hse=[&] {
            if constexpr (Kind==Author::plain || Kind==Author::layered) {
                for (const auto *gen:{&plan->leading,&plan->middle,&plan->trailing})
                    if (std::ranges::any_of(gen->draws,[](const auto &draw){return draw.direct_hse;})) return true;
            }
            return false;
        }();
        const bool painted=[&] {
            if constexpr (Kind==Author::mode5) return plan->leading.paint || plan->trailing.paint;
            else return plan->leading.paint || plan->middle.paint || plan->trailing.paint;
        }();
        std::uint32_t resolved_registry=0;
        if ((painted || direct_hse) && input->actor.animation>=0) {
            resolved_registry=detail::hse_owner(res.table,res.resource_id);
            if (!resolved_registry || !res.snapshot_hse(resolved_registry)) return reject(res.refusal);
        }
        res.refusal=Refusal::none;
        recipe::Source source{scene.chart,true,clip,matrix,&res,detail::Resources::pose,detail::Resources::image};
        source.inherited_scissor=scene.inherited;
        {
            recipe::Source::HseProjection::World world;
            constexpr auto context=0x00d01850u;
            const auto owner=detail::read<std::uint32_t>(sp);
            const auto read_matrix=[&](std::uint32_t address,auto &out) {
                if(detail::ram(address,64).empty())return false;
                for(unsigned col=0;col<4;++col)for(unsigned row=0;row<4;++row) {
                    const auto value=detail::read<float>(address+16*col+4*row);
                    if(!std::isfinite(value))return false;
                    out[col][row]=value;
                }
                return true;
            };
            if(c.r[17].d[0]!=context || !read_matrix(context+80,world.view) ||
               !read_matrix(context+144,world.projection))return reject(Refusal::projection);
            for(unsigned i=0;i<4;++i)world.model[i][i]=1;
            world.billboard=true;
            std::uint32_t anchor{};
            if(caller==0x1db8e8) {
                // 1db56c builds identity camera-local axes and V*owner+48;
                // no inverse/fitted chart is needed to recover its source.
                if(detail::ram(owner,2064).empty() || detail::read<std::uint32_t>(owner+180)!=effect)
                    return reject(Refusal::projection);
                anchor=owner+48;
            } else {
                // 1302e4's two authored billboard kinds preserve their exact
                // basis and choose the live world anchor before V*anchor.
                if(detail::ram(owner,4224).empty() || detail::read<std::uint32_t>(owner+3812)!=effect)
                    return reject(Refusal::projection);
                const auto kind=detail::read<std::uint8_t>(owner+26);
                if(kind!=1 && kind!=4)return reject(Refusal::projection);
                anchor=owner+(kind==1 ? 64 : 48);
                for(unsigned col=0;col<3;++col)for(unsigned row=0;row<4;++row)
                    world.model[col][row]=detail::read<float>(context+336+16*col+4*row);
            }
            for(unsigned row=0;row<3;++row)world.model[3][row]=detail::read<float>(anchor+4*row);
            if(!std::ranges::all_of(world.model,[](const auto &col) {
                return std::ranges::all_of(col,[](float value){return std::isfinite(value);});
            }))return reject(Refusal::projection);
            source.world=world;
        }
        if (direct_hse) {
            if (motion) source.hse_motion=motion->current(effect,actor,res.table,res.resource_id,resolved_registry);
            constexpr auto context=0x00d01850u;
            std::array<std::uint8_t,64> stored{};
            if (!detail::copy(context+208,stored) || detail::ram(context+1156,4).empty())
                return reject(Refusal::projection);
            recipe::Source::HseProjection projection{};
            for (unsigned col=0;col<4;++col) for (unsigned row=0;row<4;++row) {
                const auto coefficient=le<float>(stored,16*col+4*row);
                if (!std::isfinite(coefficient)) return reject(Refusal::projection);
                projection.matrix[col][row]=coefficient;
            }
            projection.sprites=detail::read<std::uint32_t>(context+1156)!=0;
            projection.world=source.world;
            source.hse_projection=projection;
        }
        auto group=recipe::Compiler::compile(*plan,source);
        if (!group) return reject(res.refusal==Refusal::none ? Refusal::recipe : res.refusal);
        group->owner=effect;
        group->lifetime=scene_source::world_epoch.load(std::memory_order_relaxed);
        group->generation=motion ? motion->identity(effect,actor,detail::read<std::uint32_t>(sp),resolved_registry) : 0;
        // A recipe may deduplicate the atlas across several surfaces. Bind its immutable
        // revision once per distinct image, not once per painted part or output slot.
        for (auto &image : group->images) {
            const auto lease=session.lookup(assets::ImageId{image.ordinal});
            const auto *indexed=std::get_if<model::Image::Indexed>(&image.pixels);
            if (!lease || !indexed || *indexed!=lease->image || !lease->generation) return reject(Refusal::image);
            image.generation=lease->generation;
        }
        return Output{BoundInput<Input>{std::move(*group),*input,matrix,effect,le<std::uint16_t>(actor_bytes,120),resource_id},Refusal::none};
    } catch (...) {
        return reject(Refusal::allocation);
    }
}
} // namespace detail

inline Result bind_wave(const Cpu &c, SceneClip scene, const assets::Session &session,
                        detail::HseMotionActors *motion=nullptr) noexcept {
    return detail::bind_author<detail::Author::wave>(c,scene,session,motion);
}

inline Result bind_horizontal_wave(const Cpu &c, SceneClip scene, const assets::Session &session) noexcept {
    const auto effect=std::uint64_t(c.r[4].w[0]);
    if (!recipe::horizontal_wave_mode(detail::read<std::uint32_t>(effect+20),detail::read<std::uint32_t>(effect+24)))
        return {{},Refusal::horizontal_wave};
    return bind_wave(c,std::move(scene),session);
}

// Compatibility for the existing single-mode diagnostic consumer.
inline Result bind_mode17(const Cpu &c, SceneClip scene, const assets::Session &session) noexcept {
    if (detail::read<std::uint32_t>(std::uint64_t(c.r[4].w[0])+20)!=17)
        return {{},Refusal::mode17};
    return bind_horizontal_wave(c,std::move(scene),session);
}

inline Mode5Result bind_mode5(const Cpu &c, SceneClip scene, const assets::Session &session,
                             detail::HseMotionActors *motion=nullptr) noexcept {
    return detail::bind_author<detail::Author::mode5>(c,scene,session,motion);
}

inline PlainResult bind_plain(const Cpu &c, SceneClip scene, const assets::Session &session,
                             detail::HseMotionActors *motion=nullptr) noexcept {
    return detail::bind_author<detail::Author::plain>(c,scene,session,motion);
}
inline LayeredResult bind_layered(const Cpu &c, SceneClip scene, const assets::Session &session,
                                 detail::HseMotionActors *motion=nullptr) noexcept {
    return detail::bind_author<detail::Author::layered>(c,scene,session,motion);
}
} // namespace ps2::at1_effect_recipe_binding
