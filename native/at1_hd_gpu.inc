// Included inside gpu.cpp's private namespace after fmt_words/arena helpers.
// Uses the native addr format/table owner, never a sibling GS or gs::memory().
at1::hd::Location hd_locate(std::uint32_t psm, std::uint32_t bp, std::uint32_t bw, std::uint32_t x, std::uint32_t y) {
    std::uint32_t f[5]; fmt_words(psm,bp,bw,f);
    const auto pws=f[3]&15u, phs=(f[3]>>4)&15u, nbit=(f[3]>>10)&1u;
    const auto n=g_swizzle[f[2]+((y&((1u<<phs)-1u))<<pws)+(x&((1u<<pws)-1u))];
    const auto a=f[0]+((x>>pws)+(y>>phs)*f[1])*8192u+(n>>nbit);
    return {(a&0x3fffffu)>>2,(f[3]>>11)+(a&((f[3]>>8)&3u))*8u+(n&nbit)*4u,f[4]};
}
at1::hd::Consumer g_hd(hd_locate);
void hd_bind_sources() {
    static const bool trace=os::env("PS2_AT1_SOURCE_TRACE")=="1";
    // No extra shadow/scan for ordinary no-pack or GS-key-only configurations.
    g_hd.bind_sources(trace || g_hd.source_keys()?std::atomic_load(&at1::resources::source_catalog):nullptr);
}
at1::hd::Request hd_request(const State &st,std::uint64_t attr) {
    const auto &c=st.ctx[(attr>>9)&1u];
    // Preserve the actual TEX1 even when a diagnostic PS2_MIPMAP=0 masks it.
    return {c.tex0,st.texa,c.clamp,g_clut_slot,((c.tex1>>2)&7u)!=0 && ((c.tex1>>6)&7u)>=2};
}
bool hd_same(const at1::hd::Request &a,const at1::hd::Request &b) {
    return a.tex0==b.tex0 && a.texa==b.texa && a.clamp==b.clamp && a.slot==b.slot && a.mipmapped==b.mipmapped;
}
std::uint64_t g_hd_submit=0, g_hd_generation=0;
std::size_t g_hd_submit_bytes=0;
std::unordered_map<std::string,std::uint32_t> g_hd_payload;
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
// Per dispatched primitive, not GPU completion or EE pointer lineage.
std::array<std::uint64_t,3> g_source_draws{}; // unresolved, unique package content, ambiguous
std::uint32_t g_source_messages=0;
std::uint32_t plan_hd(std::uint32_t prims) try {
    hd_bind_sources();
    if (!g_hd.tracking()) return ~0u;
    auto &b=g_batch;
    if (b.hd.size()!=b.setups.size()/kSetupWords) return ~0u;
    if (g_hd_submit!=g_serial) { g_hd_submit=g_serial; g_hd_submit_bytes=0; g_hd_payload.clear(); }
    // A configure/disable/reconfigure cycle can choose new bytes for the SAME
    // exact key. Keep prior arena allocations alive but never alias their payload.
    if (g_hd_generation!=g_hd.generation()) { g_hd_generation=g_hd.generation(); g_hd_payload.clear(); }
    std::vector<std::array<std::uint32_t,8>> table(b.hd.size());
    std::vector<std::uint8_t> provenance(b.hd.size());
    for (auto &t:table) t[0]=~0u;
    const auto fb=pages(b.fbp,b.fbw,b.fpsm,b.minx,b.miny,b.maxx,b.maxy);
    const auto z=pages(b.zbp,b.fbw,b.zpsm,b.minx,b.miny,b.maxx,b.maxy);
    bool any=false;
    for (std::size_t i=0;i<b.hd.size();++i) {
        const auto *w=b.setups.data()+i*kSetupWords;
        if (!(w[0]&2u)) continue;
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
            const auto bytes=im->blocks.size()*4;
            const auto limit=std::min<std::uint64_t>({32u<<20,g_video_limits.maxStorageBufferBindingSize/2,g_video_limits.maxBufferSize/2});
            if (g_hd_submit_bytes+bytes>limit || (g_arena.size()+g_shapes.words.size())*4+bytes+(1u<<20)>limit) { g_hd.refuse(); continue; }
            at=arena_append(im->blocks.data(),bytes); g_hd_submit_bytes+=bytes;
            g_hd_payload.emplace(im->key,at);
        }
        table[i]={at,im->width,im->height,sr.x,sr.y,sw,sh,im->format}; any=true;
    }
    for (std::uint32_t i=0;i<prims;++i) ++g_source_draws[provenance[b.prims[i*kPrimWords]]];
    if (!any) return ~0u;
    std::uint64_t draws=0;
    for (std::uint32_t i=0;i<prims;++i) if (table[b.prims[i*kPrimWords]][0]!=~0u) ++draws;
    const auto at=arena_append(table.data(),table.size()*sizeof(table[0]));
    g_hd.count_draw(draws); // dispatched replacement primitives, not pixel coverage/GPU completion
    return at;
} catch (const std::bad_alloc &) {
    g_hd.refuse(); return ~0u; // evidence/replacement allocation is not needed by GS
}
void hd_written(const Range &r,std::uint32_t psm) { g_hd.invalidate(r.lo,r.hi,hd_write_mask(psm)); }
