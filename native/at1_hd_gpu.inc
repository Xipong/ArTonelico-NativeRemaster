// Included inside gpu.cpp's private namespace after fmt_words/arena helpers.
// Uses the native addr format/table owner, never a sibling GS or gs::memory().
at1::hd::Location hd_locate(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y) {
    std::uint32_t f[5]; fmt_words(psm,bp,bw,f);
    const auto pws=f[3]&15u, phs=(f[3]>>4)&15u, nbit=(f[3]>>10)&1u;
    const auto n=g_swizzle[f[2]+((y&((1u<<phs)-1u))<<pws)+(x&((1u<<pws)-1u))];
    const auto a=f[0]+((x>>pws)+(y>>phs)*f[1])*8192u+(n>>nbit);
    return {(a&0x3fffffu)>>2,(f[3]>>11)+(a&((f[3]>>8)&3u))*8u+(n&nbit)*4u,f[4]};
}
at1::hd::Consumer g_hd(hd_locate), g_battle_probe(hd_locate);
namespace battle = ::at1::battle_materials;
namespace battle_numbers = ::at1::battle_numbers;
bool hd_tracking() { return g_hd.tracking() || g_battle_probe.tracking(); }
bool source_material_trace() {
    static const bool enabled = os::env("PS2_AT1_SOURCE_TRACE")=="1";
    return enabled;
}
// Original HUD snapshots need upload/write coherence, but must not turn every
// ordinary GS batch into a replacement/source-catalogue planning job.
bool hd_material_tracking() {
    return (g_hd.tracking() && (g_hd.enabled() || source_material_trace())) || g_battle_probe.tracking();
}
bool battle_material_trace() {
    static const bool enabled = os::env("PS2_AT1_BATTLE_MATERIAL_TRACE")=="1";
    return enabled;
}
void hd_bind_sources() {
    // No extra shadow/scan for ordinary no-pack or GS-key-only configurations.
    g_hd.bind_sources(source_material_trace() || g_hd.source_keys()?std::atomic_load(&at1::resources::source_catalog):nullptr);
    if ((battle::active || battle_numbers::active) && battle::battle_resource_served) {
        const bool previously_tracking = g_battle_probe.tracking();
        g_battle_probe.bind_sources(std::atomic_load(&battle::sources));
        if (!previously_tracking && g_battle_probe.tracking() && battle_material_trace())
            std::fprintf(stderr, "[at1-battle-material] tracking armed frame=%llu\n",
                static_cast<unsigned long long>(frame_count()));
    }
}
at1::hd::Request hd_request(const State &st,std::uint64_t attr) {
    const auto &c=st.ctx[(attr>>9)&1u];
    // Preserve the actual TEX1 even when a diagnostic PS2_MIPMAP=0 masks it.
    return {c.tex0,st.texa,c.clamp,g_clut_slot,((c.tex1>>2)&7u)!=0 && ((c.tex1>>6)&7u)>=2};
}
bool hd_same(const at1::hd::Request &a,const at1::hd::Request &b) {
    return a.tex0==b.tex0 && a.texa==b.texa && a.clamp==b.clamp && a.slot==b.slot && a.mipmapped==b.mipmapped;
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
// Masks describe all physical word bits a source key may read / a raster may write.
// Ordinary T4/T8 keys can stream complete raw blocks, not just pixel index bits.
std::uint32_t hd_read_mask(std::uint32_t psm) {
    switch (psm) {
    case 0x1b: return 0xff000000u; // T8H
    case 0x24: return 0x0f000000u; // T4HL
    case 0x2c: return 0xf0000000u; // T4HH
    default: return ~0u;
    }
}
std::uint32_t hd_write_mask(std::uint32_t psm) {
    // gs.wgsl write_frame preserves CT24 alpha; addr/store masks Z24 to low24.
    // No FBMSK refinement: every other/unknown format remains conservative.
    return psm==0x01 || psm==0x31 ? 0x00ffffffu : ~0u;
}
struct NumberPlan {
    std::uint32_t first, count;
    std::array<std::uint32_t,kPrimWords> shape;
    std::array<std::uint32_t,kSetupWords> setup;
    std::array<std::uint32_t,8> material;
    battle_numbers::Row row;
};
using NumberPlans=std::vector<NumberPlan>;
constexpr std::uint32_t number_flags=2u|8u|16u|32u|512u|2048u|8192u|32768u;
constexpr std::uint32_t number_mode=(1u<<8)|(68u<<12); // Z ALWAYS, (Cs-Cd)*As+Cd.

bool number_candidate(const std::uint32_t *p, const std::uint32_t *s) {
    // CT24 preserves the destination high byte. Alpha zero and masked depth
    // make gaps in a complete line inert. This is a nearest FST sprite with
    // the measured source-over blend, clamping and no other pixel effects.
    return (p[1]&~0x400u)==1u && p[24]==0 && s[0]==number_flags &&
           s[3]==1u && s[4]==0 && s[7]==number_mode && s[15]==0x0708u &&
           (s[14]==0x13 || s[14]==0x1b);
}
bool number_shape(const std::uint32_t *p, const battle_numbers::Row &row, unsigned position) {
    const auto bounds=battle_numbers::glyph(row.kind,row.scalar(position));
    const auto f=[](int n) { return std::bit_cast<std::uint32_t>(float(n)); };
    const auto sub=[](int n) { return std::bit_cast<std::uint32_t>(float(n)/16.0f); };
    return p[4]==sub(row.x(position)) && p[5]==sub(row.current.y) &&
           p[6]==sub(int(bounds.width)*row.current.step) && p[7]==f(bounds.height) &&
           p[15]==f(bounds.u*16+8) && p[16]==f(bounds.v*16+8) &&
           p[18]==f((bounds.u+bounds.width)*16+8) && p[19]==f((bounds.v+bounds.height)*16+8);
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
struct NumberCache {
    struct Entry {
        battle_numbers::Number current, maximum;
        battle_numbers::Kind kind{};
        std::vector<std::uint32_t> pixels;
        std::uint64_t submit=~0ull;
        std::uint32_t at=~0u;
    };
    std::shared_ptr<const at1::resources::SourceCatalog> owner;
    std::optional<::at1::battle_glyphs::Atlas> atlas;
    std::array<Entry,24> rows;
    unsigned next{};

    std::uint32_t payload(const battle_numbers::Row &row) {
        auto current_owner=std::atomic_load(&battle::sources);
        if (owner!=current_owner) {
            atlas.reset();
            rows={};
            next=0;
            owner=std::move(current_owner);
            if (owner) atlas=::at1::battle_glyphs::find_atlas(*owner);
        }
        if (!atlas) return ~0u;
        const auto key_match=[&](const Entry &entry) {
            return !entry.pixels.empty() && entry.kind==row.kind &&
                   entry.current.text()==row.current.number.text() &&
                   entry.maximum.text()==row.maximum.number.text();
        };
        auto entry=std::find_if(rows.begin(),rows.end(),key_match);
        if (entry==rows.end()) {
            std::vector<std::uint32_t> pixels(row.width()*row.height());
            const auto slot = row.kind == battle_numbers::Kind::burst ? ::at1::battle_text::burst_format :
                                                                       ::at1::battle_text::stats_format;
            const auto &format = battle_number_formats()[slot];
            const auto pixel = [&](unsigned x, unsigned y) { return atlas->pixel(x,y); };
            if (!battle_numbers::paint_display(row, format ? &*format : nullptr, pixel, pixels)) return ~0u;
            entry=rows.begin()+next;
            next=(next+1)%rows.size();
            *entry={row.current.number,row.maximum.number,row.kind,std::move(pixels)};
        }
        if (entry->submit!=g_serial) {
            entry->at=material_payload(entry->pixels);
            entry->submit=g_serial;
        }
        return entry->at;
    }
} g_number_cache;

NumberPlans plan_battle_numbers(std::uint32_t prims,const Range &fb,const Range &z) {
    NumberPlans result;
    if (!battle_numbers::active || !g_battle_probe.tracking() || prims<2) return result;
    auto &batch=g_batch;
    const auto prim=[&](unsigned i){return batch.prims.data()+i*kPrimWords;};
    const auto setup=[&](const std::uint32_t *p){return batch.setups.data()+p[0]*kSetupWords;};
    const auto same_setup=[](const std::uint32_t *a,const std::uint32_t *b){
        // ALPHA.FIX is unused by the authenticated formula. The latched
        // palette slot may also change between the three original packets.
        for (unsigned j=0;j<kSetupWords;++j)
            if (j!=9 && j!=22 && a[j]!=b[j]) return false;
        return true;
    };
    std::optional<battle_numbers::Pending::Rows> candidates;
    for (unsigned i=0;i<prims && result.size()<16;) {
        const auto *first=prim(i);
        const auto *base=setup(first);
        if (!number_candidate(first,base)) { ++i; continue; }
        if (!candidates) {
            candidates=battle_numbers::pending.snapshot();
            if (std::none_of(candidates->begin(),candidates->end(),[](const auto &row){return row.serial!=0;}))
                return result;
        }
        const battle_numbers::Row *owned=nullptr;
        for (const auto &row : *candidates) {
            if (!row.serial || row.glyphs()>prims-i || !number_shape(first,row,row.storage_position(0))) continue;
            bool match=true;
            for (unsigned j=0;match && j<row.glyphs();++j) {
                const auto *p=prim(i+j);
                const auto *s=setup(p);
                match=number_candidate(p,s) && same_setup(base,s) && first[13]==p[13] &&
                      number_shape(p,row,row.storage_position(j));
            }
            for (unsigned j=0;match && j<row.glyphs();++j) {
                const auto *p=prim(i+j);
                const auto *s=setup(p);
                const auto &request=batch.hd[p[0]];
                if (request.clamp || request.mipmapped) { match=false; break; }
                const auto used=pages(s[12],s[13],s[14],0,0,255,127);
                const auto mask=hd_read_mask(s[14]);
                if (used.lo>=used.hi || used.hi>kMemorySize || fb.lo>=fb.hi || fb.hi>kMemorySize ||
                    (used.overlaps(fb.lo,fb.hi) && (mask&hd_write_mask(batch.fpsm))) ||
                    (batch.zwrite && (z.lo>=z.hi || z.hi>kMemorySize ||
                        (used.overlaps(z.lo,z.hi) && (mask&hd_write_mask(batch.zpsm)))))) {
                    match=false; break;
                }
                const auto source=g_battle_probe.source_match(request);
                match=source.status==at1::hd::SourceMatch::Status::unique_package_content &&
                      battle::owns(battle::names,*source.asset);
            }
            if (match) {
                // Repeated source values and coordinates can occur on adjacent
                // frames. Only this frame may supply the live card anchor.
                if (!owned) owned=&row;
                if (row.kind!=battle_numbers::Kind::burst ||
                    (row.placement.frame && row.placement.frame==frame_count()+1)) {
                    owned=&row;
                    break;
                }
            }
        }
        if (!owned) { ++i; continue; }
        const auto &row=*owned;
        const unsigned width=row.width(),height=row.height();
        const auto at=g_number_cache.payload(row);
        if (at==~0u) { ++i; continue; }
        NumberPlan plan{i,row.glyphs(),{},{},{at,width,height,0,0,width,height,4u},row};
        std::copy_n(first,kPrimWords,plan.shape.begin());
        std::copy_n(base,kSetupWords,plan.setup.begin());
        // A single rectangle covers the whole typed run at the original
        // 12.4 position. Preserve only the exact original clip union.
        unsigned lx=65535,ly=65535,rx=0,ry=0;
        for (unsigned j=0;j<plan.count;++j) {
            const auto *p=prim(i+j);
            lx=std::min(lx,p[2]&65535u); ly=std::min(ly,p[2]>>16);
            rx=std::max(rx,p[3]&65535u); ry=std::max(ry,p[3]>>16);
        }
        auto &p=plan.shape;
        const auto bits=[](float value){return std::bit_cast<std::uint32_t>(value);};
        p[2]=lx|(ly<<16); p[3]=rx|(ry<<16);
        p[4]=bits(float(row.current.x)/16.0f); p[5]=bits(float(row.current.y)/16.0f);
        p[6]=bits(float(row.end_x()-row.current.x)/16.0f); p[7]=bits(float(height));
        p[15]=0; p[16]=0; p[18]=bits(float(width*16)); p[19]=bits(float(height*16));
        result.push_back(std::move(plan));
        i+=row.glyphs();
    }
    return result;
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

void replace_number_shapes(NumberPlans &plans,std::uint32_t prims,std::uint32_t &rewritten,
                           battle_numbers::ScenePercent *percent) {
    auto &batch=g_batch;
    auto *shapes=batch.prims.data();
    unsigned cursor=0,written=0;
    for (auto &plan : plans) {
        const auto untouched=plan.first-cursor;
        if (written!=cursor && untouched)
            std::memmove(shapes+written*kPrimWords,shapes+cursor*kPrimWords,untouched*kPrimWords*4);
        written+=untouched;
        plan.shape[0]=std::uint32_t(batch.setups.size()/kSetupWords);
        std::copy(plan.shape.begin(),plan.shape.end(),shapes+written*kPrimWords);
        batch.setups.insert(batch.setups.end(),plan.setup.begin(),plan.setup.end());
        batch.mips.insert(batch.mips.end(),kMipWords,0);
        if (percent)
            if (const auto origin=battle_numbers::percent_origin(plan.row)) {
                const auto &row=plan.row;
                *percent={written,plan.shape[0],row.placement.frame,row.placement.epoch,
                          row.current.x,row.current.y,row.end_x()-row.current.x,int(row.height()*16),
                          origin->x,origin->y};
                percent=nullptr; // only one authenticated Burst source per battle frame
            }
        ++written;
        cursor=plan.first+plan.count;
        const auto frame=frame_count();
        if (trace_number(frame)) {
            const auto a=plan.row.current.number.text(), b=plan.row.maximum.number.text();
            std::fprintf(stderr,"[at1-battle-numbers] frame=%llu placed=%.*s%c%.*s at=%d,%d glyphs=%u\n",
                static_cast<unsigned long long>(frame),int(a.size()),a.data(),
                plan.row.kind==battle_numbers::Kind::burst ? '%' : '/',int(b.size()),b.data(),
                plan.row.current.x,plan.row.current.y,plan.count);
        }
    }
    const auto tail=prims-cursor;
    if (tail) std::memmove(shapes+written*kPrimWords,shapes+cursor*kPrimWords,tail*kPrimWords*4);
    rewritten=written+tail;
    batch.prims.words.used=batch.prims.begin+rewritten*kPrimWords;
}

// Per dispatched primitive, not GPU completion or EE pointer lineage.
std::array<std::uint64_t,3> g_source_draws{}; // unresolved, unique package content, ambiguous
std::uint32_t g_source_messages=0;
void drop_stream();
std::uint32_t plan_hd(std::uint32_t prims,std::uint32_t *rewritten=nullptr,
                      battle_numbers::ScenePercent *percent=nullptr) try {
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
    std::vector<std::array<std::uint32_t,8>> table(b.hd.size());
    std::vector<std::uint8_t> provenance(b.hd.size());
    for (auto &t:table) t[0]=~0u;
    const auto fb=pages(b.fbp,b.fbw,b.fpsm,b.minx,b.miny,b.maxx,b.maxy);
    const auto z=pages(b.zbp,b.fbw,b.zpsm,b.minx,b.miny,b.maxx,b.maxy);
    bool any=false;
    const auto captions = !b.battle_caption.empty() ? std::atomic_load(&battle::materials) : nullptr;
    const bool other_textures = g_hd.tracking() && (g_hd.enabled() || source_material_trace());
    auto number_plans=rewritten ? plan_battle_numbers(prims,fb,z) : NumberPlans{};
    if (!captions && !other_textures && number_plans.empty()) return ~0u;
    for (std::size_t i=0;i<b.hd.size();++i) {
        const auto *w=b.setups.data()+i*kSetupWords;
        if (!(w[0]&2u)) continue;
        const auto slot = captions ? b.battle_caption[i] : battle::no_caption;
        const auto *canvas = captions ? captions->find(slot) : nullptr;
        if (!canvas && !other_textures) continue;
        const auto &r=b.hd[i];
        const auto sr=ps2::gs::gpu::replacement::source_region(r.tex0,r.clamp);
        const auto sw=sr.width?sr.width:1u<<((r.tex0>>26)&15u), sh=sr.height?sr.height:1u<<((r.tex0>>30)&15u);
        // Feedback may occur INSIDE the batch, after the coherent lookup point.
        // Refuse physical page AND bitplane overlap. Unknown/wrapped ranges
        // still fail closed, even when the formats otherwise look disjoint.
        const auto used=pages(w[12],w[13],w[14],int(sr.x),int(sr.y),int(sr.x+sw-1),int(sr.y+sh-1));
        const auto read_mask=hd_read_mask(w[14]);
        const auto unsafe=[](const Range &p) { return p.lo>=p.hi || p.hi>kMemorySize; };
        if (unsafe(used) || unsafe(fb) || (b.zwrite && unsafe(z)) ||
            (used.overlaps(fb.lo,fb.hi) && (read_mask&hd_write_mask(b.fpsm))) ||
            (b.zwrite && used.overlaps(z.lo,z.hi) && (read_mask&hd_write_mask(b.zpsm)))) { g_hd.refuse(); continue; }
        if (canvas) {
            // Match the complete original base image even if the draw uses
            // restricted CLAMP. Original wrapping/filtering stays in the draw.
            auto source_request = r;
            source_request.clamp = 0;
            const auto source = g_battle_probe.source_match(source_request);
            if (source.status == at1::hd::SourceMatch::Status::unique_package_content &&
                battle::owns(slot, *source.asset)) {
                auto &at = g_battle_payload[slot];
                if (at == ~0u) at = material_payload(canvas->rgba);
                if (at != ~0u) {
                    const auto &rect = battle::slots[slot];
                    // Names own a half-pixel coverage lattice already. Do not
                    // smooth those taps a second time in the replacement sampler.
                    const auto format = 4u | (slot >= battle::names && slot < battle::headings
                                             ? at1::hd::art_nearest_bit : 0u);
                    table[i] = {at, canvas->width*canvas->raster_scale, canvas->height*canvas->raster_scale,
                                rect.x, rect.y, rect.width, rect.height, format};
                    any = true;
                    if (battle_material_trace() && ++g_battle_hits[slot] == 1)
                        std::fprintf(stderr, "[at1-battle-material] prepared slot=%u frame=%llu original=%s tex0=%016llx\n",
                            slot, static_cast<unsigned long long>(frame_count()), source.asset->original_name.c_str(),
                            static_cast<unsigned long long>(r.tex0));
                    continue;
                }
            } else if (battle_material_trace() && ++g_battle_misses[slot] == 1) {
                std::fprintf(stderr, "[at1-battle-material] unresolved slot=%u frame=%llu tex0=%016llx\n",
                    slot, static_cast<unsigned long long>(frame_count()), static_cast<unsigned long long>(r.tex0));
            }
        }
        if (!other_textures) continue;
        const auto source=g_hd.source_match(r);
        if (source.status==at1::hd::SourceMatch::Status::unique_package_content) {
            provenance[i]=1;
            if (g_source_messages<16) {
                ++g_source_messages;
                std::fprintf(stderr,"[native-source] evidence=unique-package-content asset=%s container=%s original=%s picture=%u tex0=%016llx slot=%u direct2d=0\n",
                    source.asset->asset_id.c_str(),source.asset->container.c_str(),source.asset->original_name.c_str(),source.picture,
                    static_cast<unsigned long long>(r.tex0),r.slot);
            }
        } else if (source.status==at1::hd::SourceMatch::Status::ambiguous) provenance[i]=2;
        const auto im=g_hd.lookup(r);
        if (!im) continue;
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
    for (std::uint32_t i=0;i<prims;++i) ++g_source_draws[provenance[b.prims[i*kPrimWords]] & 3u];
    if (!any && number_plans.empty()) return ~0u;
    std::uint64_t draws=0;
    for (std::uint32_t i=0;i<prims;++i) if (provenance[b.prims[i*kPrimWords]] & 4u) ++draws;
    if (!number_plans.empty()) {
        b.setups.reserve(b.setups.size()+number_plans.size()*kSetupWords);
        b.mips.reserve(b.mips.size()+number_plans.size()*kMipWords);
        for (const auto &plan : number_plans) table.push_back(plan.material);
    }
    const auto at=arena_append(table.data(),table.size()*sizeof(table[0]));
    if (!number_plans.empty()) {
        // Every allocation can still fall back to the untouched GS sprites
        // until this point. The tile worker must release the old record list.
        drop_stream();
        replace_number_shapes(number_plans,prims,*rewritten,percent);
    }
    g_hd.count_draw(draws); // dispatched replacement primitives, not pixel coverage/GPU completion
    return at;
} catch (const std::bad_alloc &) {
    g_hd.refuse(); return ~0u; // evidence/replacement allocation is not needed by GS
}
void hd_written(const Range &r,std::uint32_t psm) {
    const auto mask = hd_write_mask(psm);
    g_hd.invalidate(r.lo,r.hi,mask);
    if (g_battle_probe.tracking()) g_battle_probe.invalidate(r.lo,r.hi,mask);
}
