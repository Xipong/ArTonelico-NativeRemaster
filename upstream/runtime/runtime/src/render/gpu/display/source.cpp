#include "source.hpp"

namespace ps2::renderer::gpu::detail {

inline const char *const kEntryPoints[2] = {"scene_draw", "scene_canvas"};

std::uint64_t g_dispatches[kPipelines] = {};

std::uint64_t g_submits = 0;

std::uint64_t g_mip_setups = 0;

std::uint64_t g_mip_shapes = 0;

std::uint64_t g_filter_setups = 0;

std::uint64_t g_filter_shapes = 0;

struct SourceCommands g_commands;

std::vector<std::array<std::uint32_t, kParamStride / 4>> g_param_records;

std::vector<std::uint32_t> g_arena;

std::uint32_t g_setup_serials = 0;

struct Batch g_batch;

struct SetupCache {
    std::uint32_t generation = ~0u, serial = 0;
    std::uint64_t color_resource{},depth_resource{};
    std::uint64_t attr = ~0ull;
    std::uint32_t setup[kSetupWords] = {};
    std::uint32_t mip[kMipWords] = {};
    std::uint32_t mip_top = 0;  // the highest mip level a pixel of this setup can read (make_mip); 0: only the base texture
    std::uint32_t flags = 0;
    std::uint64_t key = 0;
};

struct SetupCache g_setup_cache;

std::uint32_t z_max(std::uint32_t psm) {
    switch (psm) {
    case PSMZ24: return 0xFFFFFFu;
    case PSMZ16: case PSMZ16S: return 0xFFFFu;
    default: return 0xFFFFFFFFu;
    }
}

std::uint32_t f2u(float f) {
    std::uint32_t v;
    std::memcpy(&v, &f, 4);
    return v;
}

std::uint32_t push_params(const std::initializer_list<std::uint32_t> values) {
    std::array<std::uint32_t, kParamStride / 4> record{};
    std::size_t i = 0;
    for (std::uint32_t v : values) record[i++] = v;
    g_param_records.push_back(record);
    return static_cast<std::uint32_t>(g_param_records.size() - 1);
}

class OutlineAtlas g_outline_atlas;

std::uint64_t g_serial = 1;

at1::hd::Consumer g_hd;

at1::hd::Consumer g_battle_probe;

namespace battle_numbers = ::at1::battle_numbers;

bool source_material_trace() {
    static const bool enabled = os::env("PS2_AT1_SOURCE_TRACE")=="1";
    return enabled;
}

// Original HUD snapshots need upload/write coherence, but must not turn every
// ordinary GS batch into a replacement/source-catalogue planning job.

bool hd_material_tracking() {
    return g_hd.enabled() || source_material_trace() || battle::active;
}

bool battle_material_trace() {
    static const bool enabled = os::env("PS2_AT1_BATTLE_MATERIAL_TRACE")=="1";
    return enabled;
}

void hd_bind_sources() {
    // No extra shadow/scan for ordinary no-pack or GS-key-only configurations.
    g_hd.bind_sources(source_material_trace() || g_hd.source_keys()?at1::resources::source_catalog.lease():nullptr);
    if (battle::battle_resource_served)
        g_battle_probe.bind_sources(battle::sources.lease());
}

at1::hd::Request hd_request(const State &st,std::uint64_t attr) {
    const auto &c=st.ctx[(attr>>9)&1u];
    // Preserve the actual TEX1 even when a diagnostic PS2_MIPMAP=0 masks it.
    return {c.tex0,st.texa,c.clamp,((c.tex1>>2)&7u)!=0 && ((c.tex1>>6)&7u)>=2};
}

bool hd_same(const at1::hd::Request &a,const at1::hd::Request &b) {
    return a.tex0==b.tex0 && a.texa==b.texa && a.clamp==b.clamp && a.mipmapped==b.mipmapped;
}

std::array<std::uint64_t, battle::slots.size()> g_battle_hits{};

std::array<std::uint64_t, battle::slots.size()> g_battle_misses{};

hw::SceneReplacement hd_replacement(const std::shared_ptr<const at1::hd::Image> &image,
                                    unsigned x,unsigned y,unsigned width,unsigned height) {
    const auto format=at1::hd::art_descriptor_format(image->art_profile,image->format);
    return {image,{image->width,image->height,x,y,width,height,format}};
}

std::shared_ptr<const at1::hd::Image> battle_caption_image(
        const std::shared_ptr<const battle::Materials> &owner,unsigned slot,
        const at1::native_ui::Canvas &canvas) {
    static std::weak_ptr<const battle::Materials> previous;
    static std::array<std::shared_ptr<const at1::hd::Image>,battle::slots.size()> images;
    if (previous.lock()!=owner) {
        previous=owner;
        images={};
    }
    auto &image=images[slot];
    if (!image) {
        auto prepared=std::make_shared<at1::hd::Image>();
        prepared->width=canvas.width*canvas.raster_scale;
        prepared->height=canvas.height*canvas.raster_scale;
        prepared->format=4;
        if (slot>=battle::names && slot<battle::headings)
            prepared->art_profile=at1::hd::ArtProfile::painted2d;
        prepared->blocks=at1::hd::BlockPayload(
            std::shared_ptr<const std::vector<std::uint32_t>>(owner,&canvas.pixels()));
        image=std::move(prepared);
    }
    return image;
}

const ::at1::battle_text::Formats &battle_number_formats() {
    static const auto formats = [] {
        try {
            const auto path = os::env("PS2_AT1_BATTLE_TEXT");
            if (!path.empty()) return ::at1::battle_text::load_runtime(os::path(path)).formats;
        } catch (const std::exception &e) {
            std::fprintf(stderr, "[at1-battle-numbers] using default formats: %s\n", e.what());
        }
        return ::at1::battle_text::Formats{};
    }();
    return formats;
}

// The complete typed row owns its resource; no remembered source values or
// GS primitive search participates in admission.

bool compose_battle_numbers(const battle_numbers::Draw &draw,const owned_image::Image &atlas,
                            const owned_image::Palette &palette,at1::native_ui::Canvas &canvas) {
    const auto &row=draw.row;
    canvas.x=row.current.x/16; canvas.y=row.current.y/16;
    canvas.width=row.width(); canvas.height=row.height();
    canvas.rgba.resize(std::size_t(canvas.width)*canvas.height);
    const auto slot=row.kind==battle_numbers::Kind::burst ? ::at1::battle_text::burst_format : ::at1::battle_text::stats_format;
    const auto &format=battle_number_formats()[slot];
    if (!battle_numbers::paint_display(row,format ? &*format : nullptr,
            [&](unsigned x,unsigned y){return palette.entries[atlas.sample(y*atlas.width+x)];},canvas.rgba)) return false;
    // TFX=MODULATE with TCC=1, exactly the admitted original numeric material.
    const auto rgba=draw.tint;
    for (auto &pixel:canvas.rgba) {
        std::uint32_t tinted=0;
        for (unsigned shift=0;shift<32;shift+=8)
            tinted|=std::min(255u,((pixel>>shift)&255u)*((rgba>>shift)&255u)/128u)<<shift;
        pixel=tinted;
    }
    // The source draws the percent sign first and the final digit last.
    const auto last=row.kind==battle_numbers::Kind::burst ? row.current.number.size-1 : row.glyphs()-1;
    const auto glyph=battle_numbers::glyph(row.kind,row.scalar(last));
    canvas.source_paint=at1::native_ui::SourcePaint{
        row.x(last),row.current.y,row.x(last)+int(glyph.width*16),row.current.y+int(glyph.height*16),
        0,rgba>>24,row.end_x()>16*640};
    if (draw.wide && row.placement.frame==draw.frame && row.placement.epoch==draw.epoch &&
        at1::hud_source::enabled.load(std::memory_order_acquire))
        if (const auto origin=battle_numbers::percent_origin(row))
            if (!(origin->x&15) && !(origin->y&15)) canvas.wide_origin=std::array{origin->x/16,origin->y/16};
    return true;
}

bool trace_number(std::uint64_t frame) {
    static const auto spec=os::env("PS2_AT1_BATTLE_NUMBERS_TRACE");
    if (spec.empty()) return false;
    static unsigned reports=0;
    if (reports>=256) return false;
    const auto selected=[&] {
        if (spec=="1") return true;
        // Optional exact frames separated by commas, for reproducible private
        // captures without retaining an unbounded stream of game values.
        const char *at=spec.data(), *end=at+spec.size();
        bool matched=false;
        while (at!=end) {
            std::uint64_t value=0;
            const auto [next,error]=std::from_chars(at,end,value);
            if (error!=std::errc{} || (next!=end && *next!=',')) return false;
            matched=matched || value==frame;
            at=next==end ? next : next+1;
        }
        return matched;
    }();
    if (selected) ++reports;
    return selected;
}

std::uint32_t g_source_messages=0;

void plan_hd(std::uint32_t prims) try {
    if (!hd_material_tracking()) return;
    auto &b=g_batch;
    if (b.material_evidence.size()!=b.materials.size()) return;
    const auto captions = battle::active ? battle::materials.lease() : nullptr;
    const bool trace_source = source_material_trace() && g_source_messages<16;
    if (!captions && !g_hd.enabled() && !trace_source) return;
    hd_bind_sources();

    bool replaced=false;
    for (std::size_t i=0;i<b.materials.size();++i) {
        auto &material=b.materials[i];
        const auto &evidence=b.material_evidence[i];
        if (!material.raster.textured()) continue;
        const auto slot = captions ? evidence.caption : battle::no_caption;
        const auto *canvas = captions ? captions->find(slot) : nullptr;
        const auto &r=evidence.request;
        const auto &native=material.image;
        if (!native) continue;
        if(canvas) {
            // Match the complete original base image even if the draw uses
            // restricted CLAMP. Original wrapping/filtering stays in the draw.
            auto source_request=r;
            source_request.clamp=0;
            const auto source=g_battle_probe.source_match_native(source_request,*native);
            if(source.status==at1::hd::SourceMatch::Status::unique_package_content &&
               battle::owns(slot,*source.asset)) {
                const auto &rect=battle::slots[slot];
                material.replacement=hd_replacement(battle_caption_image(captions,slot,*canvas),
                    rect.x,rect.y,rect.width,rect.height);
                if(battle_material_trace() && ++g_battle_hits[slot]==1)
                    std::fprintf(stderr,"[at1-battle-material] prepared slot=%u frame=%llu evidence=%s tex0=%016llx\n",
                        slot,static_cast<unsigned long long>(render_source_frame()),source.asset->original_name.c_str(),
                        static_cast<unsigned long long>(r.tex0));
                continue;
            }
            if(battle_material_trace() && ++g_battle_misses[slot]==1)
                std::fprintf(stderr,"[at1-battle-material] unresolved slot=%u frame=%llu tex0=%016llx\n",
                    slot,static_cast<unsigned long long>(render_source_frame()),static_cast<unsigned long long>(r.tex0));
        }
        if (trace_source && g_source_messages<16) {
            const auto source=g_hd.source_match_native(r,*native);
            if (source.status==at1::hd::SourceMatch::Status::unique_package_content) {
                ++g_source_messages;
                std::fprintf(stderr,"[native-source] evidence=unique-package-content asset=%s container=%s original=%s picture=%u tex0=%016llx direct2d=0\n",
                    source.asset->asset_id.c_str(),source.asset->container.c_str(),source.asset->original_name.c_str(),source.picture,
                    static_cast<unsigned long long>(r.tex0));
            }
        }
        if (!g_hd.may_replace(r.tex0)) continue;
        const auto im=g_hd.lookup_native(r,native);
        if (!im) continue;
        const auto sr=ps2::renderer::gpu::replacement::source_region(r.tex0,r.clamp);
        const auto sw=sr.width?sr.width:1u<<((r.tex0>>26)&15u), sh=sr.height?sr.height:1u<<((r.tex0>>30)&15u);
        // Fractional tap wrap on the HD grid needs integral source->HD scale.
        // Reject instead of coercing a partial/odd-sized replacement.
        if (im->width<sw || im->height<sh || im->width%sw || im->height%sh) { g_hd.refuse(); continue; }
        material.replacement=hd_replacement(im,sr.x,sr.y,sw,sh);
        replaced=true;
    }
    if (replaced) {
        std::uint64_t draws=0;
        for (std::uint32_t i=0;i<prims;++i) {
            const auto &image=b.materials[b.prims[i*kPrimWords]].replacement.image;
            draws+=image && image->source.layer!=at1::hd::OverrideLayer::none;
        }
        g_hd.count_draw(draws);
    }
} catch (const std::bad_alloc &) {
    g_hd.refuse();
}

bool scene_requires_mip_selection(std::span<const hw::SceneMaterial> materials) {
    for (const auto &material : materials) {
        const auto mip = material.mip_policy;
        if (!material.raster.textured() || !mip) continue;
        const auto mag = (mip >> 4) & 1u;
        if (mag != material.raster.magnifies_linearly()) return true;
        const auto k = (mip >> 16) & 0xfffu; // signed 7.4
        if ((mip & 1u) && (k == 0 || (k & 0x800u))) continue;
        const auto max_level = (mip >> 1) & 7u;
        const auto min = (mip >> 5) & 7u;
        if ((max_level != 0 && min >= 2) || mag != (min == 1 || min >= 4)) return true;
    }
    return false;
}

void reset_batch() {
    Batch &b = g_batch;
    b.prims.clear();
    b.portrait_count = 0;
    b.pointer_count=0;b.pointer_overflow=false;
    b.party_count = 0;
    b.actor_tip={};
    b.party_overflow = false;
    b.portrait_overflow = false;
    b.materials.clear();
    b.last_source = {};
    b.material_evidence.clear();
    b.any_mip = false;
    b.setup_serial = 0;
    b.key = ~0ull;
    b.minx = b.miny = 1 << 30;
    b.maxx = b.maxy = -1;
}

hw::SceneBatch scene_input(const Batch &b,const std::uint32_t *shapes,std::uint32_t count) {
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    hw::SceneBatch result{};
    result.prims=shapes;result.prim_count=count;
    result.materials=b.materials;
    result.width=b.width;result.height=b.height;
    result.color_format=b.color_format;result.depth_format=b.depth_format;
    result.zte=b.zte;result.zwrite=b.zwrite;
    result.minx=b.minx;result.miny=b.miny;result.maxx=b.maxx;result.maxy=b.maxy;
    result.frame=render_source_frame();
    return result;
}

void record_scene_input(const Batch &b,hw::SceneBatch batch) {
    batch.input_source=ps2::renderer::input_source_frame();
    batch.color_resource=b.color_resource;batch.depth_resource=b.depth_resource;
    batch.audit_wide=batch.wide_only && scene_audit_includes(batch.frame);
    const bool mip_selection=b.any_mip && scene_requires_mip_selection(b.materials);
    hw::scene_batch(batch,mip_selection);
}

void flush_all() {
    Batch &b = g_batch;
    if (b.prims.empty()) {
        b.key = ~0ull;
        return;
    }
    const auto prims = static_cast<std::uint32_t>(b.prims.size() / kPrimWords);
    if (g_pc_scene) {
        plan_hd(prims);
        auto lb=scene_input(b,b.prims.data(),prims);
        lb.portraits={b.portraits.data(),b.portrait_count};
        lb.portrait_ordinals_valid=!b.portrait_overflow;
        lb.pointer_parts={b.pointer_parts.data(),b.pointer_count};
        lb.pointer_ordinals_valid=!b.pointer_overflow;
        lb.party={b.party.data(),b.party_count};
        lb.party_ordinals_valid=!b.party_overflow;
        if (b.actor_tip.serial) {
            lb.actor_tip_ordinal=b.actor_tip.ordinal;
            lb.actor_tip_source=b.actor_tip.source;
            lb.actor_tip_serial=b.actor_tip.serial;
            lb.actor_tip_slot=b.actor_tip.slot;
        }
        record_scene_input(b,lb);
    }
    // Retain the command frontier used by the ordered native scene and diagnostics.
    g_commands.add(kSceneDraw);
    reset_batch();
}

At1VkDescriptorSet make_group(At1VkBuffer params, At1VkBuffer data) {
    At1VkDescriptorSetEntry entries[3]{AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
    entries[0].binding=2;entries[0].buffer=params;entries[0].size=kParamStride;
    entries[1].binding=3;entries[1].buffer=data;entries[1].size=AT1_VK_WHOLE_SIZE;
    At1VkDescriptorSetDescriptor descriptor=AT1_VK_DESCRIPTOR_SET_DESCRIPTOR_INIT;
    entries[2].binding=6;entries[2].buffer=g_cache;entries[2].size=AT1_VK_WHOLE_SIZE;
    descriptor.layout=g_layout;descriptor.entryCount=3;descriptor.entries=entries;
    return at1VkDeviceCreateDescriptorSet(g_device,&descriptor);
}

void ensure_capacity() {
    const auto grow=[](At1VkBuffer &buffer,std::uint64_t &size,std::uint64_t bytes,At1VkBufferUsage usage) {
        if (bytes<=size) return false;
        const auto capacity=std::max(size*2,bytes);
        const auto next=make_buffer(capacity,usage|At1VkBufferUsage_CopyDst);
        if (const auto previous=std::exchange(buffer,next)) at1VkBufferRelease(previous);
        size=capacity;
        return true;
    };
    constexpr std::uint64_t block=4u<<20;
    const auto data_bytes=(std::max<std::uint64_t>(g_arena.size()*4,16)+block-1)&~(block-1);
    const auto param_bytes=std::max<std::uint64_t>(g_param_records.size()*kParamStride,64*1024);
    const bool data_changed=grow(g_data,g_data_size,data_bytes,At1VkBufferUsage_Storage);
    const bool params_changed=grow(g_params,g_params_size,param_bytes,At1VkBufferUsage_Uniform);
    if (!data_changed && !params_changed && g_group) return;
    const auto next=make_group(g_params,g_data);
    if (!next) initialization_failure("Cannot bind native canvas buffers");
    if (const auto previous=std::exchange(g_group,next)) at1VkDescriptorSetRelease(previous);
}

// Match native_mip_pick and its conditional second tap. A varying LOD can
// reach the authored ceiling. A fixed LOD reaches only its active taps.

std::uint32_t mip_top_of(const std::uint32_t *mip) {
    if (!mip[0]) return 0;
    const std::uint32_t mxl = std::min((mip[0] >> 1) & 7u, 6u), mmin = (mip[0] >> 5) & 7u;
    if (mxl == 0 || mmin < 2) return 0;
    if (mip[0] & 1u) {
        const auto k = static_cast<int>(((mip[0] >> 16) & 0xfffu) ^ 0x800u) - 0x800;
        if (k <= 0) return 0;
        const unsigned rounding = (mmin & 1u) ? 15u : 8u;
        return std::min((unsigned(k) + rounding) / 16u, mxl);
    }
    return mxl;
}

std::uint32_t scissor_pair(std::uint64_t pair) {
    return static_cast<std::uint32_t>(pair)&0x07ff07ffu;
}

std::uint32_t make_setup(const MaterialState &st, std::uint64_t attr, std::uint32_t *w, const Context *material) {
    const Context &c = material ? *material : st.ctx[(attr >> 9) & 1u];
    std::uint32_t flags = 0;
    if (attr & 0x8u) flags |= 1u;
    if (attr & 0x10u) flags |= 2u;
    if (attr & 0x20u) flags |= 4u;
    if (attr & 0x40u) flags |= 8u;
    if (attr & 0x100u) flags |= 16u;
    if ((c.zbuf >> 32) & 1u) flags |= 32u;
    if (c.test & 1u) flags |= 64u;
    if ((c.test >> 14) & 1u) flags |= 128u;
    if ((c.test >> 15) & 1u) flags |= 256u;
    if ((c.test >> 16) & 1u) flags |= 512u;
    if (st.pabe & 1u) flags |= 1024u;
    if (st.colclamp & 1u) flags |= 2048u;
    if (c.fba & 1u) flags |= 4096u;
    if ((c.tex0 >> 34) & 1u) flags |= 8192u;
    if ((c.tex1 >> 5) & 1u) flags |= 16384u;
    if ((st.texa >> 15) & 1u) flags |= 32768u;
    if (st.dthe & 1u) flags |= 65536u;
    const std::uint32_t zpsm = 0x30u | (static_cast<std::uint32_t>(c.zbuf >> 24) & 0xFu);
    using Raster = hw::SceneRasterState;
    w[Raster::draw_flags] = flags;
    w[1] = 0;
    w[Raster::target_width] = c.native_width;
    w[Raster::color_psm] = static_cast<std::uint32_t>(c.frame >> 24) & 0x3Fu;
    w[Raster::color_write_mask] = static_cast<std::uint32_t>(c.frame >> 32);
    w[5] = 0;
    w[Raster::depth_psm] = zpsm;
    w[Raster::test_blend_sample_modes] = (static_cast<std::uint32_t>(c.test >> 1) & 7u) | ((static_cast<std::uint32_t>(c.test >> 12) & 3u) << 4) |
           ((static_cast<std::uint32_t>(c.test >> 17) & 3u) << 8) | ((static_cast<std::uint32_t>(c.alpha) & 0xFFu) << 12) |
           ((static_cast<std::uint32_t>(c.tex0 >> 35) & 3u) << 20) | ((static_cast<std::uint32_t>(c.clamp) & 0xFu) << 24) |
           ((static_cast<std::uint32_t>(st.scanmsk) & 3u) << 28);
    w[Raster::alpha_reference_dither] = static_cast<std::uint32_t>(c.test >> 4) & 0xFFu;
    w[Raster::blend_fixed_alpha_dither] = static_cast<std::uint32_t>(c.alpha >> 32) & 0xFFu;
    // The native material keeps all sixteen signed DIMX cells with the
    // original AREF/FIX bytes. Each register nibble contributes three bits.
    if (st.dthe & 1u)
        for (unsigned cell=0;cell<16;++cell)
            w[Raster::alpha_reference_dither+cell/8] |= std::uint32_t((st.dimx>>(cell*4))&7u) << (8+(cell%8)*3);
    w[Raster::scissor_x] = scissor_pair(c.scissor);
    w[Raster::scissor_y] = scissor_pair(c.scissor>>32);
    w[12] = w[13] = 0;
    w[Raster::texture_psm] = static_cast<std::uint32_t>(c.tex0 >> 20) & 0x3Fu;
    w[Raster::texture_log2_extent] = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 26) & 0xFu, 10u) | (std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex0 >> 30) & 0xFu, 10u) << 8);
    w[Raster::palette_offset] = static_cast<std::uint32_t>(c.tex0 >> 51) & 0xFu;
    w[Raster::palette_flags] = static_cast<std::uint32_t>(c.tex0 >> 56) & 0x1Fu;
    w[Raster::wrap_x] = (static_cast<std::uint32_t>(c.clamp >> 4) & 0x3FFu) | ((static_cast<std::uint32_t>(c.clamp >> 14) & 0x3FFu) << 16);
    w[Raster::wrap_y] = (static_cast<std::uint32_t>(c.clamp >> 24) & 0x3FFu) | ((static_cast<std::uint32_t>(c.clamp >> 34) & 0x3FFu) << 16);
    w[Raster::texture_alpha] = (static_cast<std::uint32_t>(st.texa) & 0xFFu) | ((static_cast<std::uint32_t>(st.texa >> 32) & 0xFFu) << 8);
    w[Raster::fog_rgb] = static_cast<std::uint32_t>(st.fogcol) & 0xFFFFFFu;
    w[22] = 0;
    w[Raster::maximum_depth] = z_max(zpsm);
    w[Raster::texture_color_mask] = 0xFFFFFFFFu;
    return flags;
}

// Mipmap sampling policy; all level images have explicit immutable source owners.

std::uint32_t make_mip(const MaterialState &st, std::uint64_t attr, std::uint32_t *m, const Context *material) {
    std::fill(m, m + kMipWords, 0u);
    if (!(attr & 0x10u)) return 0;
    const Context &c = material ? *material : st.ctx[(attr >> 9) & 1u];
    const std::uint32_t lcm = c.tex1 & 1u, mxl = std::min<std::uint32_t>(static_cast<std::uint32_t>(c.tex1 >> 2) & 7u, 6u), mmag = static_cast<std::uint32_t>(c.tex1 >> 5) & 1u;
    const std::uint32_t mmin = static_cast<std::uint32_t>(c.tex1 >> 6) & 7u, l = static_cast<std::uint32_t>(c.tex1 >> 19) & 3u, kraw = static_cast<std::uint32_t>(c.tex1 >> 32) & 0xFFFu;
    const bool min_linear = mmin == 1 || mmin >= 4, levels = mxl > 0 && mmin >= 2;
    if (mmag == (min_linear ? 1u : 0u) && !levels) return 0;
    m[0] = 0x80000000u | lcm | (mxl << 1) | (mmag << 4) | (mmin << 5) | (l << 8) | (kraw << 16);
    return mip_top_of(m);
}

void attrs(std::uint32_t *rec, int n, const Vertex &v, bool fst, const Vertex *color) {
    const Vertex &c = color ? *color : v;
    rec[12 + n] = c.r | (static_cast<std::uint32_t>(c.g) << 8) | (static_cast<std::uint32_t>(c.b) << 16) | (static_cast<std::uint32_t>(c.a) << 24);
    rec[15 + n * 3] = f2u(fst ? static_cast<float>(v.u) : v.s);
    rec[16 + n * 3] = f2u(fst ? static_cast<float>(v.v) : v.t);
    rec[17 + n * 3] = f2u(fst ? 1.0f : v.q);
    rec[11] |= static_cast<std::uint32_t>(v.f) << (8 * n);
}

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

bool dialogue_scope(at1::dialogue_scene::Edge edge,const at1::dialogue_scene::Ticket &ticket) {
    using at1::dialogue_scene::Edge;
    if (edge==Edge::cancel || !initialized || !g_device || !g_pc_scene) {
        hw::scene_dialogue_cancel();
        return false;
    }
    flush_all();
    if (edge==Edge::begin)return hw::scene_dialogue_begin(ticket);
    return bool(hw::scene_dialogue_end(ticket,g_param_records,edge==Edge::finish_empty_body));
}

} // namespace ps2::renderer::gpu

namespace ps2::renderer::gpu::detail {

bool draw_hud_caption(const at1::native_ui::CanvasTarget &,const at1::native_ui::Canvas &,const char **);

// A glyph allocation is immutable once published. Use its owner identity, not
// a repeated content scan. The existing GPU cache ring already pins entries
// through the command serial and queues dirty writes after the preceding job.

bool resident_ink_stream(const at1::native_ui::Canvas &canvas,std::vector<std::uint32_t> &words) {
    const auto resolve=[](const std::shared_ptr<const at1::native_ui::HighGlyph> &tile,unsigned &offset) {
        return g_outline_atlas.resolve(tile,g_serial,offset);
    };
    if(at1::native_ui::make_ink_stream(canvas,resolve,words))return true;
    // Ring pressure can only retire older GPU reads at a submit boundary.
    // Re-resolve every glyph after that boundary; no stale atlas offset and
    // no dense/legacy draw on a miss.
    flush_all();submit();
    return at1::native_ui::make_ink_stream(canvas,resolve,words);
}

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

bool draw_native_ui(const at1::native_ui::CanvasTarget &target, const at1::native_ui::Canvas &canvas, const char **reason) {
    if (reason) *reason = nullptr;
    const auto refuse = [&](const char *why) { if (reason) *reason = why; return false; };
    // Validate before mutating the native submit arena.
    // Refusal changes no arena, batch, CLUT, target or presentation state.
    if (!initialized) return refuse("renderer-not-initialized");
    if (!g_device || !g_pc_scene) return refuse("native-ui-pipeline-unavailable");
    if (const char *why=target.refusal(canvas))return refuse(why);
    if(at1::hud_source::window_pair())return draw_hud_caption(target,canvas,reason);
    if(!target.intersects(canvas))return true;
    std::vector<std::uint32_t> glyph_words;
    bool direct_high=false;
    unsigned chrome_offset=0;
    if(canvas.ink) {
        if(!canvas.ink_opacity)return true;
    } else if (canvas.glyph_mode) {
        if (!canvas.glyph_opacity || (canvas.glyphs.empty() && canvas.chrome.empty())) return true;
        try {
            if (!at1::native_ui::make_glyph_stream(canvas, glyph_words)) return refuse("glyph-stream-invalid");
            direct_high=at1::native_ui::direct_high_coverage(canvas);
            chrome_offset=at1::native_ui::append_chrome(canvas.chrome,canvas.height,glyph_words);
            if(chrome_offset)glyph_words[3]=128; // Fade the complete panel once after compositing.
        }
        catch (const std::bad_alloc &) { return refuse("native-ui-allocation"); }
    } else {
        // Source-over with zero alpha changes no lane, including CT32 alpha
        // and CT24's physical high byte. Admission already checked opacity.
        if (canvas.caption ? canvas.caption->max_alpha*(canvas.tint>>24)/128==0 :
            std::none_of(canvas.rgba.begin(), canvas.rgba.end(),
                        [](auto pixel) { return pixel >> 24; })) return true;
    }
    const auto x = canvas.x;
    const auto width = canvas.width;
    flush_all(); // retire preceding uploads/batch BEFORE our independent canvas
    if(canvas.ink) {
        try {if(!resident_ink_stream(canvas,glyph_words))return refuse("resident-ink-atlas-capacity");}
        catch(const std::bad_alloc &){return refuse("resident-ink-allocation");}
    }
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    const auto scene = hw::scene_canvas(target,canvas,
        static_cast<std::uint32_t>(g_param_records.size()*kParamStride));
    if (!scene.logical_w) return refuse("native-canvas-target-unavailable");

    const auto count=width*canvas.height;
    const auto &payload=canvas.ink || canvas.glyph_mode ? glyph_words : canvas.pixels();
    const auto pixels=static_cast<std::uint32_t>(g_arena.size());
    g_arena.insert(g_arena.end(),payload.begin(),payload.end());
    g_arena.push_back(0); // Keep the trailing word available to the canvas shader.
    push_params({0, 0, std::uint32_t(x), std::uint32_t(canvas.y),
        width, canvas.height, pixels, target.left, target.right, target.top, target.bottom, target.preserve_alpha,
        canvas.raster_scale, canvas.ink ? 9u : direct_high ? 6u : at1::native_ui::high_glyphs(canvas) ? 4u : canvas.glyph_mode ? 2u : unsigned(canvas.tint!=at1::native_ui::neutral_tint), count, canvas.width, std::uint32_t(canvas.x),
        scene.logical_w, scene.logical_h, scene.x, scene.y, scene.width, scene.height, hw::scene_x_projection(scene.x_scale),
        0,scene.source_x,scene.source_y,std::uint32_t(scene.logical_w!=0),chrome_offset,canvas.glyph_opacity,
        scene.physical_w,scene.physical_h,canvas.tint});
    g_commands.add(kNativeUi);
    return true;
}

} // namespace ps2::renderer::gpu

namespace ps2::renderer::gpu::detail {

struct BattleNumberAtlas {
    std::shared_ptr<const owned_image::Image> image;
    std::shared_ptr<const owned_image::Palette> palette;
};

std::optional<BattleNumberAtlas> battle_number_atlas(const at1::hud_source::TextureSource &source) {
    const auto &key=source.palette.image;
    const auto image=g_native_images.find({source.image.object,source.image.part,source.image.bank});
    const auto clut=g_native_images.find({key.object,key.part,key.bank});
    if (!image || !clut || image->width!=256 || image->height!=128 ||
        (image->format!=PSMT8 && image->format!=PSMT8H) || clut->format!=PSMCT32) return {};
    const auto palette=native_palette_view(clut,source.palette);
    if (!palette) return {};
    return BattleNumberAtlas{image,palette};
}

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

bool draw_battle_numbers(const at1::native_ui::CanvasTarget &target, const at1::battle_numbers::Draw &draw, const char **reason) {
    if (reason) *reason=nullptr;
    const auto refuse=[&](const char *why){if(reason)*reason=why;return false;};
    if (!at1::battle_numbers::valid(draw)) return refuse("invalid-number-owner");
    if (draw.frame!=renderer::input_source_frame() || draw.epoch!=at1::hud_source::epoch.load(std::memory_order_acquire))
        return refuse("number-frame-or-epoch");
    if (at1::hud_source::window_pair()) return refuse("number-transfer-active");
    const auto atlas=battle_number_atlas(draw.texture);
    if (!atlas) return refuse("number-source-content");
    at1::native_ui::Canvas canvas;
    try {
        if (!compose_battle_numbers(draw,*atlas->image,*atlas->palette,canvas)) return refuse("number-canvas");
        canvas.visual_owner={at1::native_ui::VisualProducer::battle_numbers,draw.source_owner,draw.party_ordinal};
    } catch (const std::bad_alloc &) { return refuse("number-allocation"); }
    // Every fallible source check is complete. The ordinary native canvas
    // owner copies pixels to its submit arena before this call returns.
    const auto &ticket=draw.party;
    const at1::hud_source::PartyCanvas part{ticket,draw.party_ordinal,draw.row.kind==at1::battle_numbers::Kind::stats};
    const bool party=ticket.invocation && ticket.frame==draw.frame && ticket.epoch==draw.epoch;
    const at1::hud_source::PartyCanvasScope scoped_party(party?&part:nullptr);
    if (!draw_native_ui(target,canvas,reason)) return false;
    if (trace_number(draw.frame-1)) {
        const auto a=draw.row.current.number.text(),b=draw.row.maximum.number.text();
        std::fprintf(stderr,"[at1-battle-numbers] frame=%llu native=%.*s%c%.*s at=%d,%d glyphs=%u\n",
            static_cast<unsigned long long>(draw.frame-1),int(a.size()),a.data(),
            draw.row.kind==at1::battle_numbers::Kind::burst?'%':'/',int(b.size()),b.data(),
            canvas.x,canvas.y,draw.row.glyphs());
    }
    return true;
}

} // namespace ps2::renderer::gpu

namespace ps2::renderer::gpu {
using namespace detail;

// Material provenance is a property of the real primitive and its
// effective setup, not whether the canonical tile raster has any samples.
// Call after prior conflicting uploads/draws have been ordered in either route.

void mark_scene_static_material(const std::uint32_t *setup,std::uint32_t *rec,
                                       int count,bool owned=false) {
    if (!g_pc_scene || !owned) return;
    const auto flags=setup[0];
    if ((rec[1]&255u)==0 && (flags&(2u|8u|64u|512u|16384u))==(2u|512u|16384u) &&
        ((setup[7]>>8)&2u) && (setup[14]<=2 || setup[14]==0x0au))rec[1]|=hw::kSceneStaticTexture;
    std::array<std::uint32_t,2> bounds{};
    if(count>=2 && (native_sprite_sampling::unit_texel_centers(setup,rec,bounds) ||
        native_sprite_sampling::doubled_point_texel_centers(setup,rec,bounds)))rec[1]|=hw::kSceneStaticSprite;
}

unsigned scene_battle_caption(const at1::hd::Request &request,
                                     const std::uint32_t *setup,const Vertex *v,int count,
                                     unsigned primitive) {
    return primitive==6 && (setup[0]&(2u|16u))==(2u|16u) && count>=2
        ? battle::caption(request.tex0,v[0].u,v[0].v,v[1].u,v[1].v) : battle::no_caption;
}

void append_scene_material(Batch &batch, const std::uint32_t *raster,
                                                const std::uint32_t *mipmaps,
                                                const SpriteImageMaterial &source) {
    auto &material = batch.materials.emplace_back();
    std::copy_n(raster, kSetupWords, material.raster.data());
    material.mip_policy = mipmaps[0];
    material.image = source.texture;
    material.surface = source.surface;
    material.sample_u = source.sample_u;
    material.raster_band = source.raster_band;
    batch.last_source = source;
    batch.any_mip |= material.mip_policy != 0;
}

void record_sprite_proof(Batch &batch,const Vertex *vertices,bool pointer_only=false) {
    namespace hud=at1::hud_source;
    const auto *proof=hud::active_pair;
    if (!proof) return;
    const auto &source=proof->first;
    const auto family=source.family;
    if (pointer_only && family!=hud::Family::pointer_group) return;
    const auto xyz=[](const Vertex &v) {return std::uint64_t(v.x)|(std::uint64_t(v.y)<<16)|(std::uint64_t(v.z)<<32);};
    if (xyz(vertices[0])!=source.actual || xyz(vertices[1])!=proof->second.actual || !hud::current(*proof)) return;
    const auto ordinal=std::uint32_t(batch.prims.size()/kPrimWords);
    if (family==hud::Family::pointer_group) {
        if (batch.pointer_count==batch.pointer_parts.size()) batch.pointer_overflow=true;
        else batch.pointer_parts[batch.pointer_count++]={ordinal,source};
    } else if (hud::portrait_family(family)) {
        if (!source.portrait.invocation) return;
        if (batch.portrait_count==batch.portraits.size()) batch.portrait_overflow=true;
        else batch.portraits[batch.portrait_count++]={ordinal,source};
    } else if (hud::scene_party(family)) {
        if (batch.party_count==batch.party.size()) batch.party_overflow=true;
        else batch.party[batch.party_count++]={ordinal,{{source.scene_invocation,source.frame,source.epoch,source.display},
            source.reserved,hud::scene_party_card(family)}};
    } else if (hud::scene_dialogue_tip(family)) {
        batch.actor_tip={source.frame,source.scene_invocation,source.owner,ordinal};
    }
}

// Preserve real source geometry before the fixed GS scissor discards it.
// It shares the material resolver and immutable command ordering, retaining
// source-owned images and explicit surface identities throughout the draw.

bool draw_native_unclipped(const State &st, std::uint64_t attr, const SetupCache &cache,
                           std::uint32_t (&record)[kPrimWords],
                           const std::uint32_t *s,const Vertex *vertices,int vertex_count,
                           const SpriteImageMaterial &source_image) {
    if (!g_pc_scene) return false;
    const char *refusal = nullptr;
    if (!hw::scene_unclipped_visible(s,record,0,&refusal)) {
        const auto frame = render_source_frame();
        if (scene_audit_includes(frame))
            hw::scene_audit_wide_refusal(hw::WideRefusal::visibility,refusal,frame,
                static_cast<std::uint32_t>(g_commands.size()),
                {st.ctx[(attr>>9)&1u].native_color,st.ctx[(attr>>9)&1u].native_depth,
                 s[3],s[6],st.ctx[(attr>>9)&1u].native_width,st.ctx[(attr>>9)&1u].native_height});
        return false;
    }
    auto &b=g_batch;
    flush_all();

    const auto &target=st.ctx[(attr>>9)&1u];
    b.width=target.native_width;b.height=target.native_height;
    b.color_format=s[3];b.depth_format=s[6];
    b.color_resource=target.native_color;b.depth_resource=target.native_depth;
    b.zte=(s[0]&512u)!=0; b.zwrite=b.zte && !(s[0]&32u);
    // Material hazards conservatively cover the source target. These bounds
    // are planner metadata only; native vertex/scissor selection uses raw XY.
    b.minx=b.miny=0; b.maxx=int(b.width)-1; b.maxy=int(b.height)-1;
    append_scene_material(b,s,cache.mip,source_image);
    if (hd_material_tracking()) {
        const auto request=hd_request(st,attr);
        const auto caption=battle::active
            ? scene_battle_caption(request,s,vertices,vertex_count,unsigned(st.prim&7u))
            : battle::no_caption;
        b.material_evidence.push_back({request,caption});
    }
    mark_scene_static_material(s,record,vertex_count,bool(source_image.texture));
    record[0]=0; record[2]=0; record[3]=std::uint32_t(b.maxx)|(std::uint32_t(b.maxy)<<16);
    if((attr&7u)==6 && vertex_count==2)record_sprite_proof(b,vertices,true);
    b.prims.insert(b.prims.end(),std::begin(record),std::end(record));

    plan_hd(1);
    auto batch=scene_input(b,b.prims.data(),1);
    batch.wide_only=true;
    record_scene_input(b,batch);
    reset_batch(); // discard the temporary shape; canonical queue is unchanged
    return true;
}

bool draw_impl(const State &st, const Vertex *v, int count, const at1::hud_source::TextureSource &image,
                      std::uint32_t sample_u,
                      const ::at1::display_resources::RasterBand &band={}) {
    if (draw_original_hud(st,v,count,image))return true;
    std::uint64_t attr = st.prim;
    const std::uint32_t prim = static_cast<std::uint32_t>(st.prim) & 7u;
    const Context &c = st.ctx[(attr >> 9) & 1u];
    SetupCache &cache = g_setup_cache;
    if (cache.generation != g_setup_generation || cache.attr != attr || cache.color_resource!=c.native_color || cache.depth_resource!=c.native_depth
        ) {
        cache.generation = g_setup_generation;
        cache.attr = attr;
        cache.color_resource=c.native_color;cache.depth_resource=c.native_depth;
        cache.serial = ++g_setup_serials;
        const std::uint32_t *w = cache.setup;
        cache.flags = make_setup(st, attr, cache.setup);
        cache.key = std::uint64_t(c.native_width) | (std::uint64_t(c.native_height) << 16) |
            (std::uint64_t(w[3]) << 32) | (std::uint64_t(w[6]) << 40);
        cache.mip_top = make_mip(st, attr, cache.mip);
    }
    const std::uint32_t *setup = cache.setup;
    const std::uint32_t flags = cache.flags;
    auto sampled=band;
    // The guest chart produces ordinary level-zero PSMCT24 texels. Other
    // image interpretations and replacement lookups need the exact bytes.
    if(!sampled && g_band_image.band && is_band_image(image.image) && !image.surface && !image.palette &&
       prim==6 && count==2 && !sample_u && !cache.mip_top && setup[14]==PSMCT24 &&
       (flags&(2u|16u))==(2u|16u) && !hd_material_tracking()) {
        const auto [width,height]=owned_image::source_texture_extent(setup);
        if(width>=::at1::backdrop::width+2*g_band_image.band.padding && width<=g_band_image.width &&
           height==::at1::backdrop::band_height)
            sampled=g_band_image.band;
    }
    sampled.tiles.reset();
    auto source_image=sampled ? SpriteImageMaterial{} : scene_sprite_image(image,setup,cache.mip);
    source_image.sample_u=sample_u;source_image.raster_band=std::move(sampled);
    const bool fst = flags & 16u, iip = flags & 1u;
    const int ofx = static_cast<int>(c.xyoffset & 0xFFFFu), ofy = static_cast<int>((c.xyoffset >> 32) & 0xFFFFu);
    const int scax0 = static_cast<int>(setup[10] & 0xFFFFu), scax1 = static_cast<int>(setup[10] >> 16);
    const int scay0 = static_cast<int>(setup[11] & 0xFFFFu), scay1 = static_cast<int>(setup[11] >> 16);
    const auto sx = [&](const Vertex &p) { return (static_cast<float>(p.x) - static_cast<float>(ofx)) / 16.0f; };
    const auto sy = [&](const Vertex &p) { return (static_cast<float>(p.y) - static_cast<float>(ofy)) / 16.0f; };
    const float samples = static_cast<float>(g_scale);

    std::uint32_t rec[kPrimWords]{};
    int minx, miny, maxx, maxy;
    switch (prim) {
    case 3: case 4: case 5: {
        if (count < 3) return false;
        // the corners, the edge rule and the box as vectors (setup.hpp; tests/draw_setup.cpp checks it against the scalar arithmetic)
        int box[4];
        if (!prim_setup::triangle(rec, box, v, ofx, ofy, samples, setup[10], setup[11], fst, iip)) {
            return false;
        }
        minx = box[0];
        miny = box[1];
        maxx = box[2];
        maxy = box[3];
        break;
    }
    case 6: {
        const float x0 = sx(v[0]), y0 = sy(v[0]), x1 = sx(v[1]), y1 = sy(v[1]);
        minx = std::max(scax0, static_cast<int>(std::ceil(std::min(x0, x1))));
        maxx = std::min(scax1, static_cast<int>(std::ceil(std::max(x0, x1))) - 1);
        miny = std::max(scay0, static_cast<int>(std::ceil(std::min(y0, y1))));
        maxy = std::min(scay1, static_cast<int>(std::ceil(std::max(y0, y1))) - 1);
        rec[1] = 1;
        rec[4] = f2u(x0);
        rec[5] = f2u(y0);
        rec[6] = f2u(x1 - x0);
        rec[7] = f2u(y1 - y0);
        attrs(rec, 0, v[0], fst, nullptr);
        attrs(rec, 1, v[1], fst, nullptr);
        rec[24] = v[1].z;
        break;
    }
    case 1: case 2: {
        const float x0 = sx(v[0]), y0 = sy(v[0]), x1 = sx(v[1]), y1 = sy(v[1]);
        const int steps = static_cast<int>(std::max(std::fabs(x1 - x0), std::fabs(y1 - y0)));
        minx = std::max(scax0, static_cast<int>(std::floor(std::min(x0, x1))) - 1);
        maxx = std::min(scax1, static_cast<int>(std::ceil(std::max(x0, x1))) + 1);
        miny = std::max(scay0, static_cast<int>(std::floor(std::min(y0, y1))) - 1);
        maxy = std::min(scay1, static_cast<int>(std::ceil(std::max(y0, y1))) + 1);
        rec[1] = 2;
        rec[4] = f2u(x0);
        rec[5] = f2u(y0);
        rec[6] = f2u(x1);
        rec[7] = f2u(y1);
        rec[8] = static_cast<std::uint32_t>(steps);
        attrs(rec, 0, v[0], fst, iip ? nullptr : &v[1]);
        attrs(rec, 1, v[1], fst, nullptr);
        rec[24] = v[0].z;
        rec[25] = f2u(static_cast<float>(static_cast<std::int64_t>(v[1].z) - static_cast<std::int64_t>(v[0].z)));
        break;
    }
    case 0: {
        const int x = static_cast<int>(sx(v[0])), y = static_cast<int>(sy(v[0]));
        minx = maxx = x;
        miny = maxy = y;
        if (x < scax0 || x > scax1 || y < scay0 || y > scay1) return false;
        rec[1] = 3;
        rec[4] = static_cast<std::uint32_t>(x);
        rec[5] = static_cast<std::uint32_t>(y);
        attrs(rec, 0, v[0], fst, nullptr);
        rec[24] = v[0].z;
        break;
    }
    default:
        return false;
    }

    minx = std::max(minx, 0);
    miny = std::max(miny, 0);
    maxx = std::min(maxx, 2047);
    maxy = std::min(maxy, 2047);
    if (minx > maxx || miny > maxy) {
        const bool admitted=draw_native_unclipped(st,attr,cache,rec,setup,v,count,source_image);
        return admitted;
    }

    Batch &b = g_batch;
    const bool zte = flags & 512u;
    const std::uint64_t key = cache.key;
    if (b.key != ~0ull && (b.key != key || b.color_resource!=c.native_color || b.depth_resource!=c.native_depth)) {
        flush_all();
    }

    if (b.prims.empty()) {
        b.color_resource=c.native_color;b.depth_resource=c.native_depth;

        b.key = key;
        b.width=c.native_width;b.height=c.native_height;
        b.color_format=setup[3];b.depth_format=setup[6];
        b.zte = false;
        b.zwrite = false;

    }
    b.zte = b.zte || zte;
    b.zwrite = b.zwrite || (zte && !(flags & 32u));
    const auto materials = b.materials.size();
    const bool track_texture = hd_material_tracking();
    if (track_texture && b.material_evidence.empty()) b.material_evidence.resize(materials);
    const auto request = track_texture ? hd_request(st, attr) : at1::hd::Request{};
    const auto caption = track_texture && battle::active
        ? scene_battle_caption(request,setup,v,count,prim) : battle::no_caption;
    const bool same_caption = !track_texture || (!b.material_evidence.empty() &&
        b.material_evidence.back().caption == caption);
    const bool same_source = materials && b.last_source == source_image;
    const bool same_material = same_source && same_caption &&
        (b.setup_serial == cache.serial ||
         (std::equal(b.materials.back().raster.words.begin(),b.materials.back().raster.words.end(),setup) &&
          b.materials.back().mip_policy == cache.mip[0] &&
          (!track_texture || hd_same(b.material_evidence.back().request,request))));
    const auto material_index = static_cast<std::uint32_t>(same_material ? materials - 1 : materials);
    if (!same_material) {
        append_scene_material(b,setup,cache.mip,source_image);
        if (track_texture || !b.material_evidence.empty()) b.material_evidence.push_back({request,caption});
        if (cache.mip[0]) ++(cache.mip_top ? g_mip_setups : g_filter_setups);
    }
    b.setup_serial = cache.serial;
    if (cache.mip[0]) ++(cache.mip_top ? g_mip_shapes : g_filter_shapes);
    mark_scene_static_material(setup,rec,count,bool(source_image.texture) ||
        (band && band.grid==::at1::display_resources::RasterGrid::guest));
    rec[0] = material_index;
    rec[2] = static_cast<std::uint32_t>(minx) | (static_cast<std::uint32_t>(miny) << 16);
    rec[3] = static_cast<std::uint32_t>(maxx) | (static_cast<std::uint32_t>(maxy) << 16);
    if (g_pc_scene && prim==6 && count==2) record_sprite_proof(b,v);
    b.prims.insert(b.prims.end(),std::begin(rec),std::end(rec));
    static_assert(kPrimWords==28&&kSetupWords==40);
    b.minx = std::min(b.minx, minx);
    b.miny = std::min(b.miny, miny);
    b.maxx = std::max(b.maxx, maxx);
    b.maxy = std::max(b.maxy, maxy);
    if (b.prims.size() >= kPrimWords * 65536) {
        flush_all();
    }
    return true; // the ordered batch owns this primitive
}

void draw(const State &st, const Vertex *v, int count, const at1::hud_source::TextureSource &image, std::uint32_t sample_u) {
    draw_impl(st,v,count,image,sample_u);
}

void publish_band_image(const ::at1::display_resources::BandImage &image) {
    if(!image.valid())throw std::logic_error("Invalid captured backdrop IMAGE");
    g_band_image=image;
}

void draw_raster_band(const State &state,const Vertex *vertices,
                      const ::at1::display_resources::RasterBand &band) {
    if(band.tiles) {
        auto logical=band;
        logical.grid=::at1::display_resources::RasterGrid::guest;
        const auto tex0=state.ctx[(state.prim>>9)&1u].tex0;
        publish_band_image({std::move(logical),::at1::backdrop::texture_width(tex0)});
    }
    draw_impl(state,vertices,2,{},0,band);
}

std::optional<scene_source::RoomViewport> room_viewport(const Context &context) {
    // Pending raster batches can change the active target; certify after emission.
    flush_all();
    return hw::scene_room_viewport(context.native_color,context.native_depth,context.native_width,context.native_height);
}

void draw_world_geometry(const MaterialState &state,scene_source::WorldDraw object,const scene_source::Camera *camera,
                         std::optional<std::uint64_t> frame,const scene_source::WorldActorPose *actor,
                         const scene_source::WorldRoomView *room,std::uint64_t texture_surface) {
    hw::SceneWorldDraw draw{std::move(object)};
    const auto &source=draw.object;
    if (!g_pc_scene || !scene_source::valid(source,camera))
        throw std::logic_error("invalid persistent scene submission");
    // Bind the current native target and immutable source material before drawing.
    flush_all();
    const auto original_tint=source.tint;
    if (camera) {
        draw.object.frame=frame.value_or(camera->sample);
        draw.object.source.camera=*camera;
    }
    if (actor) scene_source::apply_actor_pose(draw.object,*actor);
    if (room) {
        draw.object.source.billboard=room->billboard;
        draw.object.tint=room->authored_alpha
            ? (room->rgba&0xffffffu)|(original_tint&0xff000000u) : room->rgba;
        draw.object.fog=room->fog;
        draw.room_visibility=room->visibility;
        draw.room_member=room->member;
    }
    const std::uint64_t attr=source.prim;
    const auto &material=state.ctx[(attr>>9)&1u];
    make_setup(state,attr,draw.setup.data(),&material);
    make_mip(state,attr,draw.mipmaps.data(),&material);
    draw.color_resource=material.native_color;draw.depth_resource=material.native_depth;
    draw.width=material.native_width;draw.height=material.native_height;
    if (texture_surface && (attr&16u)) {
        draw.texture_surface=texture_surface;
    } else {
        const auto *s=draw.setup.data();
        const auto image=source.image_source ? source.image_source :
            source.material ? source.material->image_source : scene_source::ImageSource{};
        const auto palette=source.palette_source ? source.palette_source :
            source.material ? source.material->palette_source : scene_source::PaletteSource{};
        const auto &mips=source.image_source ? source.mip_sources :
            source.material ? source.material->mip_sources : source.mip_sources;
        draw.native_image=bind_native_image(s,draw.mipmaps.data(),image,palette,mips);
        if(!draw.native_image && (s[0]&2u))
            throw std::logic_error("textured world draw has no native image resource");
    }
    draw.xy_offset={std::uint32_t(material.xyoffset)&65535u,
                    std::uint32_t(material.xyoffset>>32)&65535u};
    const auto flags=draw.setup[0];
    if ((source.geometry->topology==scene_source::WorldTopology::triangles ||
         source.geometry->topology==scene_source::WorldTopology::strip ||
         source.geometry->topology==scene_source::WorldTopology::fan) &&
        (flags&(2u|8u|64u|512u|16384u))==(2u|512u|16384u) &&
        ((draw.setup[7]>>8)&2u) && (draw.setup[14]<=2 || draw.setup[14]==0x0au)) {
        draw.static_texture=bool(draw.native_image);
    }
    if (draw.native_image && g_hd.may_replace(material.tex0)) try {
        if (g_hd.source_keys()) g_hd.bind_sources(at1::resources::source_catalog.lease());
        const at1::hd::Request request{material.tex0,state.texa,material.clamp,
            ((material.tex1>>2)&7u)!=0 && ((material.tex1>>6)&7u)>=2};
        if (auto image=g_hd.lookup_native(request,draw.native_image)) {
            const auto region=replacement::source_region(request.tex0,request.clamp);
            const auto width=region.width?region.width:1u<<((request.tex0>>26)&15u);
            const auto height=region.height?region.height:1u<<((request.tex0>>30)&15u);
            if (image->width<width || image->height<height || image->width%width || image->height%height)
                g_hd.refuse();
            else {
                draw.replacement=hd_replacement(image,region.x,region.y,width,height);
                if(draw.replacement)g_hd.count_draw(1);
                else g_hd.refuse();
            }
        }
    } catch (const std::bad_alloc &) {
        g_hd.refuse();
    }
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    hw::scene_world_draw(std::move(draw));

}

void retire_world_geometry(std::uint32_t begin,std::uint32_t bytes,scene_source::VisualTime retired) {
    // Finish prior ordered source-value preparation before removing its live
    // resource key. Retained frame leases continue to own the encoded buffers.
    flush_all();
    hw::scene_world_retire_range(begin,bytes,retired);
}

void prepare_world_uv(const std::shared_ptr<scene_source::WorldUvValue> &value) {
    flush_all();
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    hw::scene_world_uv_prepare(value);
}

void restore_display(const ::at1::display_resources::Turn *turn) {
    g_display_resources=turn ? turn->resources : nullptr;
    std::array<hw::SceneSurfaceBinding,2> bindings{};
    if(turn)for(unsigned bank=0;bank<2;++bank)
        bindings[bank]={turn->resources->colors[bank].value,turn->resources->depth.value,
            PSMCT24,PSMZ16S,
            turn->resources->spec.width,turn->resources->spec.height};
    hw::scene_surface_bindings(bindings);
}

void publish_target(const hw::SceneSurfaceBinding &target,
                           const ::at1::display_resources::Viewport &viewport,
                           const ::at1::display_resources::Clear &value,bool initializing,bool depth_write) {
    const bool trace_bank=target.display_chart && hitch_history::enabled();
    const auto source=ps2::renderer::input_source_frame();
    {
        const hitch_history::Scope flush(trace_bank ? "display-bank-flush-batch" : nullptr,"graphics",source,
                                        target.color,g_batch.prims.size()/kPrimWords,std::chrono::microseconds(250));
        flush_all();
    }
    hw::SceneBatch clear{};
    hw::SceneMaterial material{};
    using Raster = hw::SceneRasterState;
    auto &setup=material.raster;
    std::array<std::uint32_t,kPrimWords> rectangle{};
    const auto left=unsigned(viewport.left),top=unsigned(viewport.top);
    const auto right=left+viewport.width-1,bottom=top+viewport.height-1;
    setup[Raster::draw_flags]=2048u|(depth_write ? 512u : 0u);
    setup[Raster::target_width]=target.width;setup[Raster::color_psm]=target.color_format;
    setup[Raster::depth_psm]=target.depth_format;setup[Raster::test_blend_sample_modes]=1u<<8;
    setup[Raster::scissor_x]=left|(right<<16);setup[Raster::scissor_y]=top|(bottom<<16);setup[Raster::maximum_depth]=65535u;setup[Raster::texture_color_mask]=~0u;
    rectangle[1]=1;rectangle[2]=left|(top<<16);rectangle[3]=right|(bottom<<16);
    rectangle[4]=f2u(float(left));rectangle[5]=f2u(float(top));
    rectangle[6]=f2u(float(viewport.width));rectangle[7]=f2u(float(viewport.height));
    rectangle[11]=255u<<8;rectangle[13]=value.rgba;
    rectangle[20]=f2u(1.0f);rectangle[24]=value.depth;
    clear.prims=rectangle.data();clear.prim_count=value.enabled ? 1 : 0;
    clear.materials={&material,1};
    clear.width=target.width;clear.height=target.height;
    clear.color_format=target.color_format;clear.depth_format=target.depth_format;
    clear.zte=clear.zwrite=depth_write;
    clear.minx=int(left);clear.miny=int(top);clear.maxx=int(right);clear.maxy=int(bottom);
    clear.frame=render_source_frame();clear.input_source=source;
    clear.color_resource=target.color;clear.depth_resource=target.depth;
    clear.initialize_surfaces=initializing;
    clear.trace_display_bank=trace_bank;
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    if(value.enabled && !target.display_chart && !depth_write && target.color_format==PSMCT16 &&
       viewport==::at1::display_resources::Viewport{0,0,target.width,target.height}) {
        hw::scene_clear_offscreen_rgba5551(clear,value.rgba);
        return;
    }
    {
        const hitch_history::Scope bind(trace_bank ? "display-bank-bind-target" : nullptr,"graphics",source,
                                       target.color,target.depth,std::chrono::microseconds(250));
        hw::scene_display_target(clear);
    }
    if(value.enabled) {
        const hitch_history::Scope record(trace_bank ? "display-bank-record-clear" : nullptr,"graphics",source,
                                         target.color,target.depth,std::chrono::microseconds(250));
        hw::scene_batch(clear,false);
    }
}

void publish_display(const ::at1::display_resources::Turn &turn) {
    namespace source=::at1::display_resources;
    if(!turn.resources || turn.draw_bank>1 || turn.present_bank!=(turn.draw_bank^1u) ||
       turn.resources->spec!=source::SurfaceSpec{640,448,source::ColorFormat::rgb8,source::DepthFormat::unsigned16} ||
       turn.viewport!=source::Viewport{0,0,640,448})
        throw std::logic_error("invalid authored display resource");
    g_display_resources=turn.resources;
    std::array<hw::SceneSurfaceBinding,2> bindings{};
    const auto source_frame=ps2::renderer::input_source_frame();
    const auto flags=turn.draw_bank | (unsigned(turn.initializing)<<1) | (unsigned(turn.clear.enabled)<<2);
    hitch_history::mark("display-bank-selection","graphics",source_frame,turn.resources->colors[turn.draw_bank].value,flags);
    {
        const hitch_history::Scope bind("display-bank-bind-resources","graphics",source_frame,
                                       turn.source_counter,turn.draw_bank,std::chrono::microseconds(250));
        for(unsigned bank=0;bank<2;++bank) {
            bindings[bank]={turn.resources->colors[bank].value,turn.resources->depth.value,
                PSMCT24,PSMZ16S,turn.resources->spec.width,turn.resources->spec.height};
        }
        hw::scene_display_bindings(turn.resources,bindings);
    }
    publish_target(bindings[turn.draw_bank],turn.viewport,turn.clear,turn.initializing,true);
}

void publish_surface(const ::at1::surface_resources::Turn &turn) {
    if(!::at1::surface_resources::valid(turn) || turn.restore_display)
        throw std::logic_error("invalid native offscreen resource");
    const auto &r=*turn.resources;
    using C=::at1::display_resources::ColorFormat;
    using D=::at1::display_resources::DepthFormat;
    const auto color=r.spec.color==C::rgba8 ? PSMCT32 : r.spec.color==C::rgb8 ? PSMCT24 : PSMCT16;
    const auto depth=r.spec.depth==D::unsigned32 ? PSMZ32 : r.spec.depth==D::unsigned24 ? PSMZ24 : PSMZ16S;
    const hw::SceneSurfaceBinding binding{r.color.value,r.depth.value,color,depth,r.spec.width,r.spec.height,false};
    hw::scene_surface_binding(binding);
    publish_target(binding,turn.viewport,turn.clear,turn.initializing,false);
    hw::scene_surface_owner(binding.color,turn.resources);
}

bool draw_authored_scene(std::shared_ptr<const ::at1::effect_author::Group> group,std::uint64_t source,std::uint64_t ticket,at1_authored_effect_ingress::Target destination) {
    if (!destination || !g_pc_scene || !initialized || !group || group->surfaces.empty()) return false;
    const auto &clip=group->surfaces.front().clip;
    if (!clip.width || !clip.height) return false;
    const bool trace=hitch_history::enabled();
    // Complete preceding native batches before appending the authored group.
    if (!g_batch.prims.empty()) {
        const hitch_history::Scope prior(trace ? "hse-admission-prior-batch" : nullptr,"graphics",
            source,ticket,g_batch.prims.size());
        flush_all();
    }
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    const auto target=[&] {
        const hitch_history::Scope acquire(trace ? "hse-admission-attachment" : nullptr,"graphics",source,ticket);
        return hw::scene_attachment(clip.width,clip.height,destination.color,destination.depth);
    }();
    return hw::append_authored_scene(target,std::move(group),source,ticket);
}

SourceProgress flush_until(PresentationClock::time_point deadline,std::uint64_t intervals) {
    if (!initialized) return SourceProgress::complete;
    flush_all();
    if (auto progress=submit_until(deadline); progress!=SourceProgress::complete)return progress;
    g_hd.publish_ready(intervals);
    wt::frame(intervals);

    if (g_hd.enabled() && render_source_frame() % 300 == 0) g_hd.report();

    return SourceProgress::complete;
}

void flush() {
    flush_until(PresentationClock::time_point::max());
}

void stats() {
    const auto hud_accepted = g_hud_accepted.load(std::memory_order_relaxed);
    const auto hud_refused = g_hud_refused.load(std::memory_order_relaxed);
    if(hud_accepted || hud_refused)
        std::fprintf(stderr,"[native-hud] admitted=%llu refused=%llu (draw admission, not present count)\n",
            static_cast<unsigned long long>(hud_accepted),static_cast<unsigned long long>(hud_refused));
    if (!initialized) return;

    g_hd.report();
    std::fprintf(stderr, "[gpu] %llu submits, dispatches:", static_cast<unsigned long long>(g_submits));
    for (int i = 0; i < kPipelines; ++i) std::fprintf(stderr, " %s %llu", kEntryPoints[i], static_cast<unsigned long long>(g_dispatches[i]));
    std::fprintf(stderr, "\n");
    std::fprintf(stderr, "[gpu] live submission limit=%u capture limit=%u oldest-fence waits=%llu partial-completions=%llu\n",
                 LiveSubmissions::limit, LiveSubmissions::capture_limit,
                 static_cast<unsigned long long>(g_live_submissions.waits.load(std::memory_order_relaxed)),
                 static_cast<unsigned long long>(g_live_submissions.partial_retirements.load(std::memory_order_relaxed)));
    std::fprintf(stderr, "[gpu] mipmaps: %llu setups (%llu shapes) read levels above 0, %llu setups (%llu shapes) only pick the filter per pixel\n",
                 static_cast<unsigned long long>(g_mip_setups), static_cast<unsigned long long>(g_mip_shapes), static_cast<unsigned long long>(g_filter_setups),
                 static_cast<unsigned long long>(g_filter_shapes));
}

} // namespace ps2::renderer::gpu

namespace ps2::renderer::gpu::detail {

bool OutlineAtlas::resolve(const std::shared_ptr<const Tile> &tile,std::uint64_t serial,unsigned &offset) {
        const auto key=tile.get();
        if (const auto found=index_.find(key); found!=index_.end()) {
            auto &slot=slots_[found->second];
            if (slot.owner.lock()==tile) {
                slot.used=serial;
                offset=found->second*words;
                return true;
            }
        }
        const unsigned at=next_%capacity;
        auto &slot=slots_[at];
        if (slot.used==serial) return false;
        index_.insert_or_assign(key,at);
        if (slot.key!=key) {
            const auto prior=index_.find(slot.key);
            if (prior!=index_.end() && prior->second==at) index_.erase(prior);
        }
        slot={key,tile,serial};
        staged_[at]=*tile;
        offset=at*words;
        ++next_;
        return true;
    }

void OutlineAtlas::upload(At1VkDevice device,At1VkBuffer buffer) {
        // Dirty slots advance in order and can wrap once. The upload owner
        // takes immutable copies before the next source can reuse the slots.
        while (first_dirty_!=next_) {
            const unsigned at=first_dirty_%capacity;
            const auto count=std::min<std::uint64_t>(next_-first_dirty_,capacity-at);
            wt::write(device,buffer,at*sizeof(Tile),staged_.data()+at,count*sizeof(Tile));
            first_dirty_+=count;
        }
    }

void OutlineAtlas::reset() {
        index_.clear();
        slots_.fill({});
        first_dirty_=next_=0;
    }

} // namespace ps2::renderer::gpu::detail
