#include "at1_native_resources.hpp"
#include "ps2/state.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace ps2::at1_native_resources {
namespace {
std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t p) {
    if(p>b.size() || b.size()-p<4) throw std::runtime_error("AT1RES integer bounds");
    return b[p] | (std::uint32_t(b[p+1])<<8) | (std::uint32_t(b[p+2])<<16) | (std::uint32_t(b[p+3])<<24);
}
bool ram(std::uint32_t p,std::uint32_t n) { return p && p<kRamSize && n<=kRamSize-p; }
bool overlap(std::uint32_t a,std::uint32_t an,std::uint32_t b,std::uint32_t bn) {
    return std::uint64_t(a)<std::uint64_t(b)+bn && std::uint64_t(b)<std::uint64_t(a)+an;
}
void directory_member(const std::filesystem::path &path, std::span<std::uint8_t> out) {
    // Names are fixed by this reader, never taken from untrusted index strings.
    // These checks are not an atomic filesystem snapshot. Full reconstructed
    // bytes still require the independent compiled PackageBinding admission.
    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path)))
        throw std::runtime_error("AT1RES directory member missing/not regular");
    std::ifstream f(path,std::ios::binary|std::ios::ate);
    if (!f || f.tellg()!=std::streampos(out.size()))
        throw std::runtime_error("AT1RES directory member size");
    f.seekg(0);
    if (!f.read(reinterpret_cast<char*>(out.data()),std::streamsize(out.size())) || f.peek()!=EOF)
        throw std::runtime_error("AT1RES directory short/changed read");
}
std::vector<std::uint8_t> directory_package(const std::filesystem::path &path,
                                         const PackageBinding &binding) {
    if (std::filesystem::is_symlink(std::filesystem::symlink_status(path)))
        throw std::runtime_error("AT1RES directory symlink refused");
    constexpr std::uint32_t header_bytes=128, row_bytes=224;
    const std::uint64_t index_bytes=header_bytes+std::uint64_t(binding.asset_count)*row_bytes;
    if (!binding.asset_count || binding.asset_count>kMaximumResourceCount || index_bytes>binding.blob_bytes)
        throw std::runtime_error("AT1RES directory index bounds");
    std::vector<std::uint8_t> bytes(binding.blob_bytes);
    directory_member(path/"index.at1res",std::span(bytes).first(std::size_t(index_bytes)));
    if (u32(bytes,12)!=binding.asset_count || u32(bytes,24)!=index_bytes)
        throw std::runtime_error("AT1RES directory index geometry");
    std::uint32_t end=std::uint32_t(index_bytes);
    for (std::uint32_t i=0;i<binding.asset_count;++i) {
        const auto row=header_bytes+i*row_bytes;
        const auto size=u32(bytes,row+140), offset=u32(bytes,row+144);
        if (offset!=end || size<16 || size>kMaximumAssetBytes ||
            offset>bytes.size() || size>bytes.size()-offset)
            throw std::runtime_error("AT1RES directory payload bounds");
        const auto ordinal=std::to_string(i);
        const auto name=std::string(8-ordinal.size(),'0')+ordinal+".bin";
        directory_member(path/name,std::span(bytes).subspan(offset,size));
        end+=size;
    }
    if (end!=bytes.size()) throw std::runtime_error("AT1RES directory payload end");
    return bytes;
}
}
std::size_t Session::pending_count() const {
    return std::count_if(pending_.begin(),pending_.end(),[](auto &p){return p.frame!=0;});
}
bool Session::configure(const std::filesystem::path &path,std::string_view boot,std::string &error,
                        const PackageBinding &binding) {
    if(pending_count()) throw std::runtime_error("AT1RES configure with pending guest allocation");
    package_=Package{}; active_=false; error.clear();
    std::atomic_store(&at1::resources::source_catalog, std::shared_ptr<const at1::resources::SourceCatalog>{});
    if(boot!=kResourceLoader.elf_sha256 || boot!=binding.elf_sha256) {
        error="AT1RES unsupported actual boot ELF binding"; return false;
    }
    try {
        if (binding.blob_bytes<128 || binding.blob_bytes>kMaximumResourceBytes) {
            error="AT1RES manifest size limit"; return false;
        }
        std::vector<std::uint8_t> b;
        std::error_code status_error;
        if (std::filesystem::is_directory(path,status_error)) b=directory_package(path,binding);
        else {
            std::ifstream f(path,std::ios::binary|std::ios::ate);
            if(!f || f.tellg()!=std::streampos(binding.blob_bytes)) { error="AT1RES missing optional file/size"; return false; }
            b.resize(binding.blob_bytes); f.seekg(0);
            if(!f.read(reinterpret_cast<char*>(b.data()),b.size()) || f.peek()!=EOF) { error="AT1RES short/changed read"; return false; }
        }
        active_=package_.load_owned(std::move(b),error,binding);
        // Optional evidence allocation cannot disable a valid native load.
        if (active_) try {
            std::atomic_store(&at1::resources::source_catalog, package_.source_catalog());
        } catch (const std::bad_alloc &) {}
        return active_;
    } catch(const std::exception &e) { error=e.what(); return false; }
}
void Session::reset() { pending_={}; active_=package_.ready(); }
void Session::state(ps2::state::Stream &s) {
    if(s.version()<12) {
        if(s.loading()) { pending_={}; active_=false; }
        return;
    }
    s.tag("at1res");
    std::uint32_t active=ready()?1u:0u;
    s.pod(active);
    std::array<char,64> blob{};
    if(active) std::copy(package_.digest().begin(),package_.digest().end(),blob.begin());
    s.pod(blob);
    auto pending=pending_;
    for(auto &p:pending) {
        s.pod(p.frame); s.pod(p.name); s.pod(p.out);
        s.pod(p.caller); s.pod(p.ordinal); s.pod(p.name_size);
    }
    if(active>1 || (active && (!package_.ready() ||
       std::string_view(blob.data(),blob.size())!=package_.digest())) ||
       (!active && blob!=std::array<char,64>{}))
        throw std::runtime_error("AT1RES state requires exact verified boot package");
    for(std::size_t i=0;i<pending.size();++i) {
        const auto &p=pending[i];
        if(!p.frame) {
            if(p.name || p.out || p.caller || p.ordinal || p.name_size)
                throw std::runtime_error("AT1RES malformed empty pending state");
            continue;
        }
        if(!active || p.ordinal>=package_.assets().size() || p.frame<kResourceLoader.stack_guard_bytes-kResourceLoader.frame_bytes ||
           !ram(p.frame-(kResourceLoader.stack_guard_bytes-kResourceLoader.frame_bytes),kResourceLoader.stack_guard_bytes) || (p.frame&15) || (p.out&3) ||
           !ram(p.out,4) || p.name_size!=package_.assets()[p.ordinal].logical_name.size()+1 ||
           !ram(p.name,p.name_size) || overlap(p.out,4,p.frame-(kResourceLoader.stack_guard_bytes-kResourceLoader.frame_bytes),kResourceLoader.stack_guard_bytes) ||
           overlap(p.name,p.name_size,p.frame-(kResourceLoader.stack_guard_bytes-kResourceLoader.frame_bytes),kResourceLoader.stack_guard_bytes) || overlap(p.name,p.name_size,p.out,4))
            throw std::runtime_error("AT1RES malformed pending state");
        for(std::size_t j=0;j<i;++j) if(pending[j].frame==p.frame)
            throw std::runtime_error("AT1RES duplicate pending state");
    }
    if(s.loading()) { pending_=pending; active_=active!=0; }
}
std::uint32_t Session::prepare(Cpu &c) {
    if(!ready()) return 0;
    // No cached-pack pointer ownership is changed. Explicit .tm2.lzr requests
    // keep their original borrowed/compressed lifetime by falling through.
    const auto n=c.r[4].w[0],out=c.r[5].w[0],sp=c.r[29].w[0];
    for (const auto &word:kResourceLoader.words)
        if (ld32(word.address)!=word.instruction) return 0;
    if(sp<kResourceLoader.stack_guard_bytes ||
       !ram(sp-kResourceLoader.stack_guard_bytes,kResourceLoader.stack_guard_bytes) ||
       (sp&15) || (out&3) || !ram(out,4) ||
       overlap(out,4,sp-kResourceLoader.stack_guard_bytes,kResourceLoader.stack_guard_bytes)) return 0;
    auto empty=pending_.end();
    for(auto it=pending_.begin();it!=pending_.end();++it) {
        if(it->frame==sp-kResourceLoader.frame_bytes) throw std::runtime_error("AT1RES duplicate pending stack frame");
        if(!it->frame) empty=it;
    }
    if(empty==pending_.end()) return 0;
    // Bounded guest string, then indexed lookup: no O(asset_count) RAM scans.
    if (!ram(n,1)) return 0;
    const auto available=std::min<std::uint32_t>(64,kRamSize-n);
    const auto *end=static_cast<const std::uint8_t*>(std::memchr(PS2_RAM+n,0,available));
    if (!end) return 0;
    const auto size=static_cast<std::uint32_t>(end-(PS2_RAM+n)+1);
    if (overlap(n,size,sp-kResourceLoader.stack_guard_bytes,kResourceLoader.stack_guard_bytes) ||
        overlap(n,size,out,4)) return 0;
    if (const auto *a=resources().find(std::string_view(reinterpret_cast<const char*>(PS2_RAM+n),size-1))) {
        *empty={sp-kResourceLoader.frame_bytes,n,out,c.r[31].w[0],a->ordinal,size};
        return a->decoded_size;
    }
    return 0;
}
bool Session::finish(Cpu &c) {
    auto it=std::find_if(pending_.begin(),pending_.end(),[&](auto &p){return p.frame==c.r[29].w[0];});
    if(it==pending_.end()) return false;
    const auto p=*it; const auto data=resources().payload(p.ordinal); const auto dest=c.r[2].w[0];
    if(data.empty() || c.r[17].w[0]!=p.name || c.r[18].w[0]!=p.out ||
       ld32(p.frame+kResourceLoader.saved_caller_offset)!=p.caller || (dest&15) || !ram(dest,std::uint32_t(data.size())) ||
       dest<kResourceLoader.minimum_allocation || overlap(dest,data.size(),p.frame-(kResourceLoader.stack_guard_bytes-kResourceLoader.frame_bytes),kResourceLoader.stack_guard_bytes) ||
       overlap(dest,data.size(),p.name,p.name_size) || overlap(dest,data.size(),p.out,4))
        throw std::runtime_error("AT1RES fatal post-allocation ABI/span/alias drift");
    scene_registry_revision::written(dest,unsigned(data.size()));
    std::memcpy(PS2_RAM+dest,data.data(),data.size());
    st32(p.out,std::uint32_t(data.size()));
    // Preserve an exhausted timeslice, including a restored near-minimum budget.
    // Widen before charging: signed wrap could otherwise grant a positive slice.
    const auto budget=std::int64_t(c.budget)-std::int64_t((data.size()+15)/16);
    c.budget=std::int32_t(std::max(budget,std::int64_t(std::numeric_limits<std::int32_t>::min())));
    *it={}; // Guest allocation survives package/session changes; original free owns it.
    return true;
}
Session &session() { static Session s; return s; }
}

