// Native replacement planning uses immutable source image and palette leases.
at1::hd::Consumer g_hd, g_battle_probe;
namespace battle = ::at1::battle_materials;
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
    g_hd.bind_sources(source_material_trace() || g_hd.source_keys()?std::atomic_load(&at1::resources::source_catalog):nullptr);
    if (battle::battle_resource_served) {
        g_battle_probe.bind_sources(std::atomic_load(&battle::sources));

    }
}
at1::hd::Request hd_request(const State &st,std::uint64_t attr) {
    const auto &c=st.ctx[(attr>>9)&1u];
    // Preserve the actual TEX1 even when a diagnostic PS2_MIPMAP=0 masks it.
    return {c.tex0,st.texa,c.clamp,((c.tex1>>2)&7u)!=0 && ((c.tex1>>6)&7u)>=2};
}
bool hd_same(const at1::hd::Request &a,const at1::hd::Request &b) {
    return a.tex0==b.tex0 && a.texa==b.texa && a.clamp==b.clamp && a.mipmapped==b.mipmapped;
}
std::uint64_t g_hd_submit=~0ull, g_hd_generation=0;
std::size_t g_hd_submit_bytes=0;
std::unordered_map<std::string,std::uint32_t> g_hd_payload;
std::array<std::uint32_t,battle::slots.size()> g_battle_payload;
std::array<std::uint64_t,battle::slots.size()> g_battle_hits{}, g_battle_misses{};

std::uint32_t material_payload(std::span<const std::uint32_t> words) {
    const auto bytes=words.size_bytes();
    const auto limit=std::min<std::uint64_t>({32u<<20,g_video_limits.maxStorageBufferBindingSize/2,g_video_limits.maxBufferSize/2});
    if (g_hd_submit_bytes+bytes>limit || (g_arena.size()+g_shapes.words.size())*4+bytes+(1u<<20)>limit) return ~0u;
    const auto at=arena_append(words.data(),bytes);
    g_hd_submit_bytes+=bytes;
    return at;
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
bool compose_battle_numbers(const battle_numbers::Draw &draw, at1::native_ui::Canvas &canvas) {
    const auto atlas=::at1::battle_glyphs::find_atlas(*draw.owner);
    if (!atlas) return false;
    const auto &row=draw.row;
    canvas.x=row.current.x/16; canvas.y=row.current.y/16;
    canvas.width=row.width(); canvas.height=row.height();
    canvas.rgba.resize(std::size_t(canvas.width)*canvas.height);
    const auto slot=row.kind==battle_numbers::Kind::burst ? ::at1::battle_text::burst_format : ::at1::battle_text::stats_format;
    const auto &format=battle_number_formats()[slot];
    if (!battle_numbers::paint_display(row,format ? &*format : nullptr,
            [&](unsigned x,unsigned y){return atlas->pixel(x,y);},canvas.rgba)) return false;
    // TFX=MODULATE with TCC=1, exactly the admitted original numeric material.
    const auto rgba=std::uint32_t(draw.runs[0].rgbaq);
    for (auto &pixel:canvas.rgba) {
        std::uint32_t tinted=0;
        for (unsigned shift=0;shift<32;shift+=8)
            tinted|=std::min(255u,((pixel>>shift)&255u)*((rgba>>shift)&255u)/128u)<<shift;
        pixel=tinted;
    }
    const auto &last=draw.runs[draw.run_count-1];
    const auto &tail=last.sprites[last.count-1];
    canvas.source_paint=at1::native_ui::SourcePaint{
        int(tail.xyz0&65535u)-1728*16,int((tail.xyz0>>16)&65535u)-1824*16,
        int(tail.xyz1&65535u)-1728*16,int((tail.xyz1>>16)&65535u)-1824*16,
        unsigned(tail.xyz0>>32),unsigned(last.rgbaq>>24)&255u};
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

// Per dispatched primitive, not GPU completion or EE pointer lineage.
std::array<std::uint64_t,3> g_source_draws{}; // unresolved, unique package content, ambiguous
std::uint32_t g_source_messages=0;
std::uint32_t plan_hd(std::uint32_t prims) try {
    hd_bind_sources();
    if (!hd_material_tracking()) return ~0u;
    auto &b=g_batch;
    if (b.hd.size()!=b.setups.size()/kSetupWords ||
        (!b.battle_caption.empty() && b.hd.size()!=b.battle_caption.size())) return ~0u;
    if (g_hd_submit!=g_serial) {
        g_hd_submit=g_serial; g_hd_submit_bytes=0; g_hd_payload.clear(); g_battle_payload.fill(~0u);
    }
    // A configure/disable/reconfigure cycle can choose new bytes for the SAME
    // exact key. Keep prior arena allocations alive but never alias their payload.
    if (g_hd_generation!=g_hd.generation()) { g_hd_generation=g_hd.generation(); g_hd_payload.clear(); }
    const auto captions = !b.battle_caption.empty() ? std::atomic_load(&battle::materials) : nullptr;
    const bool other_textures = g_hd.enabled() || source_material_trace();
    if (!captions && !other_textures) return ~0u;

    // GPU descriptor rows still have exactly eight words. The small-batch
    // path needs neither a heap allocation nor persistent planner scratch.
    using Descriptor = std::array<std::uint32_t,8>;
    constexpr std::size_t inline_setups=8;
    const auto setups=b.hd.size();
    std::array<Descriptor,inline_setups> local_table{};
    std::array<std::uint8_t,inline_setups> local_provenance{};
    std::span<Descriptor> table(local_table);
    std::span<std::uint8_t> provenance(local_provenance);
    std::vector<Descriptor> large_table;
    std::vector<std::uint8_t> large_provenance;
    if (setups>inline_setups) {
        large_table.resize(setups); large_provenance.resize(setups);
        table=large_table; provenance=large_provenance;
    } else {
        table=table.first(setups); provenance=provenance.first(setups);
    }
    for (auto &t:table) t[0]=~0u;
    bool any=false;
    for (std::size_t i=0;i<b.hd.size();++i) {
        const auto *w=b.setups.data()+i*kSetupWords;
        if (!(w[0]&2u)) continue;
        const auto slot = captions ? b.battle_caption[i] : battle::no_caption;
        const auto *canvas = captions ? captions->find(slot) : nullptr;
        if (!canvas && !other_textures) continue;
        const auto &r=b.hd[i];
        const auto native=i<b.images.size() ? b.images[i].texture : owned_image::TextureLease{};
        const auto sr=ps2::renderer::gpu::replacement::source_region(r.tex0,r.clamp);
        const auto sw=sr.width?sr.width:1u<<((r.tex0>>26)&15u), sh=sr.height?sr.height:1u<<((r.tex0>>30)&15u);
        if (!native) continue;
        const auto use_caption=[&](const char *evidence) {
            auto &at=g_battle_payload[slot];
            if(at==~0u)at=material_payload(canvas->rgba);
            if(at==~0u)return false;
            const auto &rect=battle::slots[slot];
            const auto format=4u | (slot>=battle::names && slot<battle::headings
                                     ? at1::hd::art_nearest_bit : 0u);
            table[i]={at,canvas->width*canvas->raster_scale,canvas->height*canvas->raster_scale,
                      rect.x,rect.y,rect.width,rect.height,format};
            any=true;
            if(battle_material_trace() && ++g_battle_hits[slot]==1)
                std::fprintf(stderr,"[at1-battle-material] prepared slot=%u frame=%llu evidence=%s tex0=%016llx\n",
                    slot,static_cast<unsigned long long>(frame_count()),evidence,
                    static_cast<unsigned long long>(r.tex0));
            return true;
        };
        bool locale_command=false;
        if(canvas) {
            // Match the complete original base image even if the draw uses
            // restricted CLAMP. Original wrapping/filtering stays in the draw.
            auto source_request=r;
            source_request.clamp=0;
            const auto source=g_battle_probe.source_match_native(source_request,*native);
            if(source.status==at1::hd::SourceMatch::Status::unique_package_content &&
               battle::owns(slot,*source.asset)) {
                if(use_caption(source.asset->original_name.c_str()))continue;
            } else {
                // Only when there is no contrary catalog evidence; this does
                // not promote a compatibility hash to a retail asset proof.
                locale_command=source.status==at1::hd::SourceMatch::Status::unresolved &&
                               slot<battle::names && !sr.x && !sr.y && sw==128 && sh==256;
                if(battle_material_trace() && ++g_battle_misses[slot]==1)
                    std::fprintf(stderr,"[at1-battle-material] unresolved slot=%u frame=%llu tex0=%016llx\n",
                        slot,static_cast<unsigned long long>(frame_count()),static_cast<unsigned long long>(r.tex0));
            }
        }
        if (!other_textures) continue;
        at1::hd::SourceMatch source;
        source=g_hd.source_match_native(r,*native);
        const auto im=g_hd.lookup_native(r,*native);
        if (source.status==at1::hd::SourceMatch::Status::unique_package_content) {
            provenance[i]=1;
            if (g_source_messages<16) {
                ++g_source_messages;
                std::fprintf(stderr,"[native-source] evidence=unique-package-content asset=%s container=%s original=%s picture=%u tex0=%016llx direct2d=0\n",
                    source.asset->asset_id.c_str(),source.asset->container.c_str(),source.asset->original_name.c_str(),source.picture,
                    static_cast<unsigned long long>(r.tex0));
            }
        } else if (source.status==at1::hd::SourceMatch::Status::ambiguous) provenance[i]=2;
        if (!im) continue;
        // The normal consumer has now admitted the exact locale replacement.
        // Reuse the same native command pixels as the catalog-backed route,
        // not the historical per-word fitted letters from that DDS.
        if(locale_command && im->source.layer==at1::hd::OverrideLayer::localization &&
           im->width==512 && im->height==1024 &&
           battle::localized_command_slot(slot,im->source.key,sw,sh) &&
           use_caption("selected-localization-atlas"))continue;
        // Fractional tap wrap on the HD grid needs integral source->HD scale.
        // Reject instead of coercing a partial/odd-sized replacement.
        if (im->width<sw || im->height<sh || im->width%sw || im->height%sh) { g_hd.refuse(); continue; }
        auto found=g_hd_payload.find(im->key);
        std::uint32_t at;
        if (found!=g_hd_payload.end()) at=found->second;
        else {
            at=material_payload(im->blocks);
            if (at==~0u) { g_hd.refuse(); continue; }
            g_hd_payload.emplace(im->key,at);
            g_texture_resident.admit(at,im,g_hd.generation(),g_serial);
        }
        table[i]={at,im->width,im->height,sr.x,sr.y,sw,sh,at1::hd::art_descriptor_format(im->art_profile,im->format)}; any=true;
        provenance[i] |= 4u;
    }
    std::uint64_t draws=0;
    for (std::uint32_t i=0;i<prims;++i) {
        const auto flags=provenance[b.prims[i*kPrimWords]];
        ++g_source_draws[flags&3u]; draws+=(flags>>2)&1u;
    }
    if (!any) return ~0u;
    const auto at=arena_append(table.data(),table.size_bytes());
    g_hd.count_draw(draws); // dispatched replacement primitives, not pixel coverage/GPU completion
    return at;
} catch (const std::bad_alloc &) {
    g_hd.refuse(); return ~0u; // evidence/replacement allocation is not needed by GS
}
