#include "at1_native_resources.hpp"
#include "at1_battle_materials.hpp"
#include "at1_resource_file.hpp"
#include "ps2/state.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <bit>
#include <cstring>
#include <cstdio>
#include <limits>
#include <stdexcept>

namespace ps2::at1_native_resources {
std::uint32_t begin_source(Cpu &c) {
    const auto bytes = session().prepare(c);
    c.r[29].sd[0] = static_cast<std::int32_t>(c.r[29].w[0] - 304u);
    for (unsigned i = 0; i < 3; ++i) st64(c.r[29].w[0] + 272u + 8u * i, c.r[16 + i].d[0]);
    st64(c.r[29].w[0] + 296u, c.r[31].d[0]);
    c.r[17].d[0] = c.r[4].d[0];
    c.r[18].d[0] = c.r[5].d[0];
    if (bytes) {
        c.r[4].d[0] = 16;
        c.r[5].sd[0] = static_cast<std::int32_t>(bytes);
        c.budget -= 14;
    }
    return bytes;
}

void finish_source(Cpu &c) {
    if (!session().finish(c))
        throw std::runtime_error("missing native resource allocator continuation");
}

namespace {
bool ram(std::uint32_t p,std::uint32_t n) { return p && p<kRamSize && n<=kRamSize-p; }
bool overlap(std::uint32_t a,std::uint32_t an,std::uint32_t b,std::uint32_t bn) {
    return std::uint64_t(a)<std::uint64_t(b)+bn && std::uint64_t(b)<std::uint64_t(a)+an;
}
// These retail originals are an independent opt-in, not data supplied by the
// primary (possibly edited) package manifest or by an installed JSON receipt.
struct LooseBinding { PackageBinding package; std::string_view index_sha256; };
constexpr LooseBinding loose[] = {
    {{kResourceLoader.elf_sha256,
      "bb4beb74d937886a6838fc6cd873bcc2b2316df85e71d42d91666a1b569443e0",
      "d36f26989d9e97b7c802f0f4fdde8a861f47928dde9f84d5f09126535aa20e3f",
      765216u, 23u, 2355u, 613647u, 567296u, 3140888u, "fpack/battle.fp"},
     "5c8e324f75723c1d662ede91cea4958883b990aae6ecadb98619fd8dad0d8389"},
    {{kResourceLoader.elf_sha256,
      "16a1e949a8e2e91fada9a43d4211943ddfbc3490f1c3e8fea7d1dbb23dfdbb8a",
      "47ab83c93bb39b6809575354d40c9b4497a009a14eb75820244dc13844dbe4c4",
      335680u, 6u, 2240u, 603196u, 135168u, 3187968u, "fpack/title.fp"},
     "8234a0c2913d3bfed00824dbd5025faad47a0c53b18c4a6eb44c901b7f6e2eae"},
};
constexpr std::uint32_t texture_return = 0x0010cad0u;
bool owned_texture_call(const Cpu &c) {
    // The original wrapper 0x10caa8 passes descriptor+40, its own stack as
    // out-size, and takes ownership of the decoded TIM2. Do not intercept
    // other callers or the separate cached/raw/borrowed routes.
    return c.r[31].d[0]==texture_return && c.r[5].d[0]==c.r[29].d[0] &&
           ram(c.r[17].w[0],41) && c.r[4].d[0]==std::uint64_t(c.r[17].w[0])+40;
}
}
std::size_t Session::pending_count() const {
    return std::popcount(occupied_);
}
std::size_t Session::pending_index(std::uint32_t frame) const noexcept {
    for(auto bits=occupied_;bits;bits&=bits-1) {
        const auto i=std::countr_zero(bits);
        if(pending_[i].frame==frame)return i;
    }
    return pending_.size();
}
bool Session::configure(const std::filesystem::path &path,std::string_view boot,std::string &error,
                        const PackageBinding &binding) {
    if(pending_count()) throw std::runtime_error("AT1RES configure with pending guest allocation");
    static_assert(package_count==1+std::size(loose));
    packages_={}; installed_=active_=0; error.clear();
    auto &battle_sources=::at1::battle_materials::sources;
    ::at1::battle_materials::battle_resource_served=false;
    battle_sources.publish(nullptr);
    at1::resources::source_catalog.publish(nullptr);
    if(boot!=kResourceLoader.elf_sha256 || boot!=binding.elf_sha256) {
        error="AT1RES unsupported actual boot ELF binding"; return false;
    }
    try {
        auto b=read_package_file(path,binding);
        if (packages_[0].load(std::move(b),error,binding)) installed_=1;
        // Optional evidence allocation cannot disable a valid native load.
        if (installed_) try {
            at1::resources::source_catalog.publish(packages_[0].source_catalog());
        } catch (const std::bad_alloc &) {}
    } catch(const std::exception &e) { error=e.what(); }
    for (std::size_t i=0; i<std::size(loose); ++i) try {
        const auto &pin=loose[i];
        const auto base=path.parent_path()/"assets"/"loose-resources";
        for (const auto &directory : {base, base/"fpack"})
            if (!std::filesystem::is_directory(std::filesystem::symlink_status(directory)))
                throw std::runtime_error("AT1RES optional loose root unavailable");
        const auto directory=base/pin.package.root_name;
        auto bytes=read_loose_package_file(directory,pin.package,pin.index_sha256);
        std::string ignored;
        if (packages_[i+1].load(std::move(bytes),ignored,pin.package)) installed_|=1u<<(i+1);
        else packages_[i+1]=Package{};
    } catch(const std::exception &) { /* Missing/invalid optional root: original AOT. */ }
    if (installed_ & 2u)
        battle_sources.publish(packages_[1].source_catalog());
    reset();
    if (ready()) error.clear();
    return ready();
}
void Session::reset() { pending_={}; occupied_=0; active_=installed_; }
std::array<char,64> Session::state_binding(std::uint32_t mask) const {
    std::array<char,64> result{};
    if (mask==1) {
        const auto digest=packages_[0].digest();
        std::copy(digest.begin(),digest.end(),result.begin()); // unchanged primary-only v12
    } else if (mask) {
        std::array<std::uint8_t,64*package_count> ordered{};
        for (std::size_t i=0; i<package_count; ++i) if (mask&(1u<<i)) {
            const auto digest=packages_[i].digest();
            std::copy(digest.begin(),digest.end(),ordered.begin()+i*64);
        }
        const auto digest=package_sha256(ordered);
        std::copy(digest.begin(),digest.end(),result.begin());
    }
    return result;
}
void Session::state(ps2::state::Stream &s, bool restore) {
    s.tag("at1res");
    std::uint32_t active=active_;
    s.pod(active);
    auto blob=s.saving() ? state_binding(active_) : std::array<char,64>{};
    s.pod(blob);
    auto pending=pending_;
    for(auto &p:pending) {
        s.pod(p.frame); s.pod(p.name); s.pod(p.out);
        s.pod(p.caller); s.pod(p.ordinal); s.pod(p.name_size);
    }
    if((active&~installed_) || (s.loading() && blob!=state_binding(active)))
        throw std::runtime_error("AT1RES state requires exact verified boot package");
    std::uint64_t occupied=0;
    for(std::size_t i=0;i<pending.size();++i) {
        const auto &p=pending[i];
        if(!p.frame) {
            if(p.name || p.out || p.caller || p.ordinal || p.name_size)
                throw std::runtime_error("AT1RES malformed empty pending state");
            continue;
        }
        const auto slot=p.ordinal/kMaximumResourceCount, ordinal=p.ordinal%kMaximumResourceCount;
        if(slot>=package_count || !(active&(1u<<slot)) || ordinal>=packages_[slot].assets().size() ||
           (slot && (p.caller!=texture_return || p.out!=std::uint64_t(p.frame)+kResourceLoader.frame_bytes)) ||
           p.frame<kResourceLoader.stack_guard_bytes-kResourceLoader.frame_bytes ||
           !ram(p.frame-(kResourceLoader.stack_guard_bytes-kResourceLoader.frame_bytes),kResourceLoader.stack_guard_bytes) || (p.frame&15) || (p.out&3) ||
           !ram(p.out,4) || p.name_size!=packages_[slot].assets()[ordinal].logical_name().size()+1 ||
           !ram(p.name,p.name_size) || overlap(p.out,4,p.frame-(kResourceLoader.stack_guard_bytes-kResourceLoader.frame_bytes),kResourceLoader.stack_guard_bytes) ||
           overlap(p.name,p.name_size,p.frame-(kResourceLoader.stack_guard_bytes-kResourceLoader.frame_bytes),kResourceLoader.stack_guard_bytes) || overlap(p.name,p.name_size,p.out,4))
            throw std::runtime_error("AT1RES malformed pending state");
        for(auto bits=occupied;bits;bits&=bits-1)
            if(pending[std::countr_zero(bits)].frame==p.frame)
                throw std::runtime_error("AT1RES duplicate pending state");
        occupied|=std::uint64_t{1}<<i;
    }
    if(s.loading() && restore) { pending_=pending; occupied_=occupied; active_=active; }
}
std::uint32_t Session::prepare(Cpu &c) {
    if(!ready()) return 0;
    // No cached-pack pointer ownership is changed. Explicit .tm2.lzr requests
    // keep their original borrowed/compressed lifetime by falling through.
    const auto n=c.r[4].w[0],out=c.r[5].w[0],sp=c.r[29].w[0];
    if(sp<kResourceLoader.stack_guard_bytes ||
       !ram(sp-kResourceLoader.stack_guard_bytes,kResourceLoader.stack_guard_bytes) ||
       (sp&15) || (out&3) || !ram(out,4) ||
       overlap(out,4,sp-kResourceLoader.stack_guard_bytes,kResourceLoader.stack_guard_bytes)) return 0;
    const auto frame=sp-kResourceLoader.frame_bytes;
    if(pending_index(frame)!=pending_.size()) throw std::runtime_error("AT1RES duplicate pending stack frame");
    if(occupied_==UINT64_MAX) return 0;
    // Bounded guest string, then indexed lookup: no O(asset_count) RAM scans.
    if (!ram(n,1)) return 0;
    const auto available=std::min<std::uint32_t>(64,kRamSize-n);
    const auto name=ram_c_string(n,available);
    if(!name.ends_with(".tm2"))return 0;
    const auto size=static_cast<std::uint32_t>(name.size()+1);
    if (overlap(n,size,sp-kResourceLoader.stack_guard_bytes,kResourceLoader.stack_guard_bytes) ||
        overlap(n,size,out,4)) return 0;
    const bool allow_loose=(active_&~1u) && owned_texture_call(c);
    const auto eligible=allow_loose ? active_ : (active_&1u);
    for (auto bits=eligible;bits;bits&=bits-1) {
        const auto i=static_cast<std::uint32_t>(std::countr_zero(bits));
        if (const auto *a=packages_[i].find(name)) {
            const auto slot=std::bit_width(~occupied_)-1;
            pending_[slot]={frame,n,out,c.r[31].w[0],i*kMaximumResourceCount+a->package_ordinal,size};
            occupied_|=std::uint64_t{1}<<slot;
            return static_cast<std::uint32_t>(a->tim2.size());
        }
    }
    return 0;
}
bool Session::finish(Cpu &c) {
    const auto index=pending_index(c.r[29].w[0]);
    if(index==pending_.size()) return false;
    const auto p=pending_[index];
    const auto data=packages_[p.ordinal/kMaximumResourceCount].payload(p.ordinal%kMaximumResourceCount);
    const auto dest=c.r[2].w[0];
    if(data.empty() || c.r[17].w[0]!=p.name || c.r[18].w[0]!=p.out ||
       ld32(p.frame+kResourceLoader.saved_caller_offset)!=p.caller || (dest&15) || !ram(dest,std::uint32_t(data.size())) ||
       dest<kResourceLoader.minimum_allocation || overlap(dest,data.size(),p.frame-(kResourceLoader.stack_guard_bytes-kResourceLoader.frame_bytes),kResourceLoader.stack_guard_bytes) ||
       overlap(dest,data.size(),p.name,p.name_size) || overlap(dest,data.size(),p.out,4))
        throw std::runtime_error("AT1RES fatal post-allocation ABI/span/alias drift");
    copy_to_ram(dest,data.data(),data.size());
    st32(p.out,std::uint32_t(data.size()));
    // One witness per loose root per process, after the actual guest copy.
    // Admission at startup does not prove that the game requested a texture.
    const auto root_slot=p.ordinal/kMaximumResourceCount;
    // The source widget may now require this exact immutable package artwork
    // before replacing a caption. It carries the selected asset in the draw;
    // graphics initialization and later publications cannot change that choice.
    if (root_slot==1 && !::at1::battle_materials::battle_resource_served)
        ::at1::battle_materials::battle_resource_served=true;
    if (root_slot) {
        static thread_local std::uint32_t reported=0;
        const auto bit=1u<<root_slot;
        if (!(reported&bit)) {
            reported|=bit;
            const auto name=packages_[root_slot].assets()[p.ordinal%kMaximumResourceCount].logical_name();
            std::fprintf(stderr,"[at1-resource] served loose %.*s (%zu bytes)\n",int(name.size()),name.data(),data.size());
        }
    }
    // Preserve an exhausted timeslice, including a restored near-minimum budget.
    // Widen before charging: signed wrap could otherwise grant a positive slice.
    const auto budget=std::int64_t(c.budget)-std::int64_t((data.size()+15)/16);
    c.budget=std::int32_t(std::max(budget,std::int64_t(std::numeric_limits<std::int32_t>::min())));
    pending_[index]={}; // The guest owns the allocation until its original free.
    occupied_&=~(std::uint64_t{1}<<index);
    return true;
}
Session &session() { static Session s; return s; }
}

