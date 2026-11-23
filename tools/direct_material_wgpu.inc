// Private diagnostic included by instrument_direct_material.py, not the player source tree.
namespace direct_material {
struct Trace {
    std::uint64_t serial = 0;
    std::uint32_t setup = 0, slot = 0, tbp = 0, command = ~0u;
    const char *status = "not-offered";
    std::array<std::uint32_t, kSetupWords> sampler{};
    std::uint32_t scale = 0, snap_lo = 0, snap_hi = 0;
    WGPUBuffer stage = nullptr;
};
struct Probe {
    std::array<Trace,4> traces{};
    std::size_t count = 0;
    std::string output;
    bool decoded = false;
    std::uint64_t source = 0, offer_serial = 0;
    std::uint32_t source_tbp = 0;
};
Probe &probe() {
    static Probe p = [] {
        Probe v;
        std::string raw = os::env("AT1_DIRECT_MATERIAL");
        auto decoded = os::env("AT1_DECODED_MATERIAL");
        if (!decoded.empty()) {
            if (!raw.empty()) {
                std::fputs("[direct-material] refused: choose exactly one of AT1_DIRECT_MATERIAL or AT1_DECODED_MATERIAL\n",stderr);
                return v;
            }
            raw = std::move(decoded);
            v.decoded = true;
        }
        if (raw.empty()) return v;
        v.output = os::env("AT1_DIRECT_MATERIAL_FILE");
        std::string_view input = raw;
        auto number = [&]<typename T>(T &n, char separator, int base=10) {
            const auto end = input.find(separator);
            const auto field = input.substr(0,end);
            const auto [q, ec] = std::from_chars(field.data(),field.data()+field.size(),n,base);
            if (ec != std::errc{} || q != field.data()+field.size() || (separator != ',' && end == input.npos)) return false;
            input.remove_prefix(end == input.npos ? input.size() : end+1);
            return true;
        };
        if (v.decoded && input.starts_with("source:")) {
            input.remove_prefix(7);
            if (!v.output.empty() && !input.empty() && raw.back()!=',' && number(v.source,':') && v.source &&
                number(v.source_tbp,',',16) && input.empty() && v.source_tbp<=kMemorySize/256u-64u &&
                tail_trace::includes(v.source)) return v;
            std::fputs("[direct-material] refused: source:<frame>:<tbp_hex> requires an enabled source trace and output\n",stderr);
            return Probe{};
        }
        bool valid = !v.output.empty() && raw.back() != ',';
        while (valid && !input.empty() && v.count<v.traces.size()) {
            auto &t = v.traces[v.count];
            valid = number(t.serial,':') && t.serial && number(t.setup,':') && number(t.slot,':') && t.slot<kClutSlots &&
                    number(t.tbp,',',16) && t.tbp<=kMemorySize/256u-64u &&
                    (!v.count || t.serial==v.traces[0].serial);
            for (std::size_t i=0;i<v.count;++i) valid = valid && t.setup!=v.traces[i].setup;
            if (valid) ++v.count;
        }
        if (!valid || !input.empty()) {
            std::fputs("[direct-material] refused: expected at most four unique serial:setup:slot:tbp_hex for one serial and a fresh AT1_DIRECT_MATERIAL_FILE\n",stderr);
            return Probe{};
        }
        return v;
    }();
    return p;
}
WGPUBufferUsage decoded_copy_source() {
    const auto &p = probe();
    return (p.count || p.source) && p.decoded ? WGPUBufferUsage_CopySrc : WGPUBufferUsage_None;
}
constexpr std::uint32_t kPacked = 128u*128u;
constexpr std::uint32_t kDecodedBytes = kPacked*4u;
constexpr std::uint32_t kRawClut = 256u*4u;
constexpr std::uint32_t kMaxScale = 5u;

bool copy_range(WGPUBuffer buffer, std::uint64_t offset, std::uint64_t bytes) {
    if (!buffer || !(wgpuBufferGetUsage(buffer)&WGPUBufferUsage_CopySrc)) return false;
    const auto size = wgpuBufferGetSize(buffer);
    return offset <= size && bytes <= size-offset;
}

bool decoded_range(std::uint32_t word) {
    // Neither a cache slot nor a transient image can straddle the partition.
    const auto end = word<kCachedWords ? kCachedWords : kCachedWords+kDecodedWords;
    return word<=end-kPacked && copy_range(g_decoded,std::uint64_t(word)*4u,kDecodedBytes);
}

void offer(const Batch &b, std::uint32_t prims, std::uint32_t setup_offset, std::uint32_t lo, std::uint32_t hi) {
    auto &p = probe();
    if (p.source) {
        const auto marker = tail_trace::source_frame;
        if (marker != p.source && marker != p.source-1) return;
        if (p.offer_serial!=g_serial) {
            p.traces={}; p.count=0; p.offer_serial=g_serial;
        }
    } else if (!p.count || p.traces[0].serial != g_serial) return;
    const auto bind = [&](Trace &t) {
        if (!t.serial || t.setup<setup_offset) return;
        const auto rel = t.setup-setup_offset;
        if (rel%kSetupWords || rel>=b.setups.size()) return;
        const auto *s = b.setups.data()+rel;
        t.command = static_cast<std::uint32_t>(g_commands.size()-1);
        t.status = "sampler-mismatch";
        if (!(s[0]&2u) || s[12]!=t.tbp || s[13]!=2 || s[14]!=PSMT8 || s[15]!=0x707u || s[16]!=PSMCT32 ||
            s[17] || (s[7]&0x0a000000u) || s[22]!=t.slot || p.decoded!=(s[24]!=~0u)) return;
        t.status = "bad-scale";
        if (!g_scale || g_scale>kMaxScale) return;
        t.status = "setup-unreferenced";
        bool used = false;
        for (std::size_t i=0;i<prims && !used;++i) used = b.prims[i*kPrimWords]==rel/kSetupWords;
        if (!used) return;
        if (!p.decoded) {
            // A direct pre-dispatch image is authoritative only if writes
            // inside the raster cannot change its input outside the snapshot.
            const auto base = t.tbp*256u;
            auto safe = [&](const Range &r) {
                if (r.hi<=r.lo || r.hi>kMemorySize) return false;
                const auto a = std::max<std::uint64_t>(r.lo,base), z = std::min<std::uint64_t>(r.hi,base+kPacked);
                return a>=z || (a>=std::uint64_t(lo)*4u && z<=std::uint64_t(hi)*4u);
            };
            t.status = "writer-alias-outside-snapshot";
            if (!safe(pages(b.fbp,b.fbw,b.fpsm,b.minx,b.miny,b.maxx,b.maxy)) ||
                (b.zwrite && !safe(pages(b.zbp,b.fbw,b.zpsm,b.minx,b.miny,b.maxx,b.maxy)))) return;
        }
        t.status = "offered-not-encoded";
        t.scale = g_scale;
        t.snap_lo = lo;
        t.snap_hi = hi;
        std::copy_n(s,kSetupWords,t.sampler.begin());
    };
    if (!p.source) {
        for (auto &t : p.traces) bind(t);
        return;
    }
    const auto &cmd = g_commands.back();
    const auto &params = g_param_records[cmd.param];
    if (cmd.mip || cmd.native_effect || cmd.covered_strips || params[9]!=~0u || params[10]!=~0u) return;
    for (std::size_t rel=0; rel<b.setups.size() && p.count<p.traces.size(); rel+=kSetupWords) {
        const auto *s=b.setups.data()+rel;
        if (s[12]!=p.source_tbp || !decoded_range(s[24])) continue;
        // Prefer independent command or decoded-version witnesses, not four
        // slots pointing to identical decoded bytes inside one command.
        const auto command = static_cast<std::uint32_t>(g_commands.size()-1);
        if (std::any_of(p.traces.begin(),p.traces.begin()+p.count,[&](const Trace &prior) {
            return prior.command==command && prior.sampler[24]==s[24];
        })) continue;
        Trace t{g_serial,setup_offset+static_cast<std::uint32_t>(rel),s[22],p.source_tbp};
        bind(t);
        if (t.scale) p.traces[p.count++]=t;
    }
}

bool selected(std::uint64_t source) {
    const auto &p=probe();
    return p.count && p.traces[0].serial==g_serial && (!p.source || p.source==source);
}

void encode(WGPUCommandEncoder enc, WGPUComputePassEncoder &pass, Pipeline &current,
            WGPUComputePassDescriptor &cd, const Command &c, std::uint32_t ordinal, unsigned skip) {
    auto &p = probe();
    if (!p.count || p.traces[0].serial != g_serial || c.pipeline!=kRaster) return;
    for (auto &t : p.traces) {
        if (t.command!=ordinal || std::strcmp(t.status,"offered-not-encoded")) continue;
        const auto &r = g_param_records[c.param];
        if (skip || c.covered_strips || c.covered_clut || c.mip || c.native_effect ||
            !c.x || !c.y || !r[3] || r[9]!=~0u || r[10]!=~0u || r[5]!=t.snap_lo || r[6]!=t.snap_hi ||
            cd.timestampWrites) {
            t.status = "unsupported-dispatch";
            continue;
        }
        const auto latch = std::uint64_t(t.slot)*kClutEntries*4u;
        if (p.decoded) {
            // Use the actual setup in the submitted arena, not a separately
            // inferred cache key or the just-queued Decode/CLUT producer.
            t.status = "setup-changed";
            if (t.setup<r[2] || (t.setup-r[2])%kSetupWords ||
                t.setup>g_arena.size() || kSetupWords>g_arena.size()-t.setup) continue;
            const auto *s = g_arena.data()+t.setup;
            t.status = "decoded-range-invalid";
            if (!decoded_range(s[24])) continue;
            t.status = "setup-changed";
            if (!std::equal(t.sampler.begin(),t.sampler.end(),s)) continue;
            t.status = "latch-range-invalid";
            if (!copy_range(g_clut,latch,kRawClut)) continue;
        }
        const auto samples = t.scale*t.scale;
        const auto bytes = p.decoded ? kDecodedBytes : kPacked*samples;
        t.stage = make_buffer(bytes+kRawClut,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
        if (!t.stage) { t.status = "staging-allocation-failed"; continue; }
        if (pass) {
            wgpuComputePassEncoderEnd(pass);
            wgpuComputePassEncoderRelease(pass);
            pass = nullptr;
            current = kPipelines;
        }
        if (p.decoded) {
            // One row-major RGBA word per texel, regardless of GS scale.
            wgpuCommandEncoderCopyBufferToBuffer(enc,g_decoded,std::uint64_t(t.sampler[24])*4u,t.stage,0,bytes);
        } else {
            const auto base = t.tbp*64u, end = base+kPacked/4u;
            const auto cut0 = std::clamp(t.snap_lo,base,end), cut1 = std::clamp(t.snap_hi,cut0,end);
            const auto copy = [&](std::uint32_t a,std::uint32_t z,WGPUBuffer from,std::uint32_t origin) {
                if (a==z) return;
                wgpuCommandEncoderCopyBufferToBuffer(enc,from,(a-origin)*samples*4u,t.stage,
                                                    (a-base)*samples*4u,(z-a)*samples*4u);
            };
            copy(base,cut0,g_vram,0);
            copy(cut0,cut1,g_scratch,t.snap_lo);
            copy(cut1,end,g_vram,0);
        }
        // In DM02 this is the concurrent raw latch, not a cache producer receipt.
        wgpuCommandEncoderCopyBufferToBuffer(enc,g_clut,latch,t.stage,bytes,kRawClut);
        t.status = "encoded";
    }
}

// One checked, fresh binary after the entire normal submit (including later
// writers). A command-buffer copy is the only writer of each staging buffer.
// AT1DM01 / AT1DM02, u32 mapped/requested, u64 submit identity, then reader
// metadata + 40 setup words + (word-major raw lanes / row-major decoded RGBA)
// + 256 LE u32 CLUT entries. Incomplete rosters are refused by the reader.
void publish(std::uint64_t source, std::uint64_t marker, std::uint64_t ee) {
    auto &p = probe();
    if (!p.count || p.traces[0].serial != g_serial) return;
    post::drain(); // Make the encoder's exact queue submission visible to MapAsync.
    auto *file = std::fopen(p.output.c_str(),"wbx");
    bool ok = file != nullptr;
    const auto write = [&](const void *ptr, std::size_t n) { if (ok) ok = std::fwrite(ptr,1,n,file)==n; };
    std::uint32_t count = 0;
    for (const auto &t : p.traces) count += t.stage!=nullptr;
    static_assert(std::endian::native==std::endian::little);
    const auto serial = g_serial;
    write(p.decoded ? "AT1DM02\0" : "AT1DM01\0",8);
    write(&count,4);
    const auto requested = static_cast<std::uint32_t>(p.count);
    write(&requested,4);
    const std::uint64_t identity[] = {serial,source,marker,ee};
    write(identity,sizeof identity);
    for (auto &t : p.traces) {
        if (t.stage) {
            const auto n = (p.decoded ? kDecodedBytes : kPacked*t.scale*t.scale)+kRawClut;
            struct Result { bool done=false, success=false; } result;
            WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
            cb.mode = WGPUCallbackMode_AllowProcessEvents;
            cb.userdata1 = &result;
            cb.callback = [](WGPUMapAsyncStatus status,WGPUStringView,void *data,void *) {
                auto &r = *static_cast<Result *>(data);
                r.success = status==WGPUMapAsyncStatus_Success;
                r.done = true;
            };
            wgpuBufferMapAsync(t.stage,WGPUMapMode_Read,0,n,cb);
            while (!result.done) pump();
            const void *mapped = result.success ? wgpuBufferGetConstMappedRange(t.stage,0,n) : nullptr;
            t.status = mapped ? "mapped" : "map-failed";
            if (!mapped) ok = false;
            const std::uint32_t record[] = {t.setup,t.slot,t.command,t.tbp,t.scale,t.snap_lo,t.snap_hi,n};
            write(record,sizeof record);
            write(t.sampler.data(),sizeof t.sampler);
            write(mapped,n);
            if (result.success) wgpuBufferUnmap(t.stage);
            wgpuBufferRelease(t.stage);
            t.stage = nullptr;
        }
        if (t.serial) std::fprintf(stderr,"[direct-material] serial=%llu setup=%u slot=%u command=%u status=%s\n",
            static_cast<unsigned long long>(t.serial),t.setup,t.slot,t.command,t.status);
    }
    // Terminal marker is indispensable: truncated/failed maps cannot look like matches.
    write("AT1DMEND",8);
    if (file && std::fclose(file)) ok=false;
    if (!ok && file) std::remove(p.output.c_str());
    std::fprintf(stderr,"[direct-material] serial=%llu source=%llu marker=%llu ee=%llu mapped=%u requested=%zu artifact=%s (not a timing sample)\n",
        static_cast<unsigned long long>(serial),static_cast<unsigned long long>(source),static_cast<unsigned long long>(marker),
        static_cast<unsigned long long>(ee),count,p.count,!ok ? "failed" : count==p.count ? "complete" : "incomplete");
    p.count=0;
    p.source=0;
}
} // namespace direct_material
