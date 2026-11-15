#include "at1_native_resources.hpp"
#include "ps2/state.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <bit>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace ps2::at1_native_resources {
namespace {
// Bounded SHA-256, same arithmetic as the existing widescreen source binder.
using Hash = std::array<std::uint8_t, 32>;
Hash sha256(std::span<const std::uint8_t> bytes) {
    static constexpr std::uint32_t k[] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    std::uint32_t h[] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    const auto block = [&](const std::uint8_t *p) {
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (std::uint32_t(p[4*i]) << 24) | (std::uint32_t(p[4*i+1]) << 16) |
                   (std::uint32_t(p[4*i+2]) << 8) | p[4*i+3];
        for (int i = 16; i < 64; ++i)
            w[i] = w[i-16] + (std::rotr(w[i-15],7) ^ std::rotr(w[i-15],18) ^ (w[i-15] >> 3)) +
                   w[i-7] + (std::rotr(w[i-2],17) ^ std::rotr(w[i-2],19) ^ (w[i-2] >> 10));
        auto a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],v=h[7];
        for (int i = 0; i < 64; ++i) {
            auto t = v + (std::rotr(e,6) ^ std::rotr(e,11) ^ std::rotr(e,25)) + ((e&f) ^ (~e&g)) + k[i] + w[i];
            auto u = (std::rotr(a,2) ^ std::rotr(a,13) ^ std::rotr(a,22)) + ((a&b) ^ (a&c) ^ (b&c));
            v=g;g=f;f=e;e=d+t;d=c;c=b;b=a;a=t+u;
        }
        h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=v;
    };
    std::size_t used = 0;
    while (bytes.size() - used >= 64) { block(bytes.data()+used); used += 64; }
    std::array<std::uint8_t,128> tail{};
    const auto rem = bytes.size() - used;
    std::copy(bytes.begin()+used, bytes.end(), tail.begin());
    tail[rem] = 0x80;
    const std::size_t padded = rem < 56 ? 64 : 128;
    const std::uint64_t bits = std::uint64_t(bytes.size()) * 8;
    for (int i = 0; i < 8; ++i) tail[padded-1-i] = std::uint8_t(bits >> (8*i));
    block(tail.data());
    if (padded == 128) block(tail.data()+64);
    Hash result{};
    for (int i = 0; i < 32; ++i) result[i] = std::uint8_t(h[i/4] >> (24-8*(i%4)));
    return result;
}

std::string hex(const Hash &h) {
    static constexpr char digits[]="0123456789abcdef";
    std::string s; s.reserve(64);
    for (auto b:h) { s+=digits[b>>4]; s+=digits[b&15]; }
    return s;
}
std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t p) {
    if(p>b.size() || b.size()-p<4) throw std::runtime_error("AT1RES integer bounds");
    return b[p] | (std::uint32_t(b[p+1])<<8) | (std::uint32_t(b[p+2])<<16) | (std::uint32_t(b[p+3])<<24);
}
std::string name(std::span<const std::uint8_t> b, std::size_t p) {
    if(p>b.size() || b.size()-p<64) throw std::runtime_error("AT1RES name bounds");
    std::string s;
    for(unsigned i=0;i<64;++i) {
        auto c=b[p+i];
        if(!c) { if(std::any_of(b.begin()+p+i,b.begin()+p+64,[](auto v){return v!=0;}))
            throw std::runtime_error("AT1RES name padding"); return s; }
        if(c<32 || c>126) throw std::runtime_error("AT1RES name encoding");
        s+=char(c);
    }
    throw std::runtime_error("AT1RES unterminated name");
}
bool ram(std::uint32_t p,std::uint32_t n) { return p && p<kRamSize && n<=kRamSize-p; }
bool overlap(std::uint32_t a,std::uint32_t an,std::uint32_t b,std::uint32_t bn) {
    return std::uint64_t(a)<std::uint64_t(b)+bn && std::uint64_t(b)<std::uint64_t(a)+an;
}
}
bool Package::load(std::span<const std::uint8_t> b,std::string &error) {
    bytes_.clear(); assets_={}; error.clear();
    try {
        // Authenticate ALL bytes, including ordinal/name/extent/payload hashes,
        // before exposing any row. No user-controlled length allocation here.
        if(b.size()!=kBlobBytes || hex(sha256(b))!=kBlobSha256)
            throw std::runtime_error("AT1RES size/SHA-256 binding");
        const std::uint32_t expected[]={1,9,224,128,2144,kBlobBytes,2508,633430,43008,0x2ff920};
        if(std::memcmp(b.data(),"AT1RES01",8)) throw std::runtime_error("AT1RES magic");
        for(unsigned i=0;i<10;++i) if(u32(b,8+4*i)!=expected[i]) throw std::runtime_error("AT1RES header");
        Hash elf_hash{}; std::copy_n(b.begin()+48,32,elf_hash.begin());
        if(hex(elf_hash)!=kElfSha256)
            throw std::runtime_error("AT1RES ELF binding");
        std::uint32_t end=2144;
        for(unsigned i=0;i<9;++i) {
            auto p=128+i*224;
            auto &a=assets_[i]; a.source_name=name(b,p); a.logical_name=name(b,p+64);
            a.ordinal=u32(b,p+128); a.sector=u32(b,p+132); a.compressed_size=u32(b,p+136);
            a.decoded_size=u32(b,p+140); a.offset=u32(b,p+144);
            if(a.ordinal!=i || a.source_name!=a.logical_name+".lzr" ||
               !a.logical_name.starts_with("res/TIM/font/") || !a.logical_name.ends_with(".tm2") ||
               a.sector>43008/2048 || !a.compressed_size || a.compressed_size>43008-a.sector*2048 ||
               !a.decoded_size || a.decoded_size>65536 || a.offset!=end ||
               a.offset>b.size() || a.decoded_size>b.size()-a.offset ||
               std::memcmp(b.data()+a.offset,"TIM2",4)) throw std::runtime_error("AT1RES indexed extent");
            end+=a.decoded_size;
        }
        if(end!=b.size()) throw std::runtime_error("AT1RES payload end");
        bytes_.assign(b.begin(),b.end()); return true;
    } catch(const std::exception &e) { bytes_.clear(); assets_={}; error=e.what(); return false; }
}
std::span<const std::uint8_t> Package::payload(std::size_t ordinal) const {
    if(!ready() || ordinal>=assets_.size()) return {};
    const auto &a=assets_[ordinal]; return std::span<const std::uint8_t>(bytes_).subspan(a.offset,a.decoded_size);
}
std::size_t Session::pending_count() const {
    return std::count_if(pending_.begin(),pending_.end(),[](auto &p){return p.frame!=0;});
}
bool Session::configure(const std::filesystem::path &path,std::string_view boot,std::string &error) {
    if(pending_count()) throw std::runtime_error("AT1RES configure with pending guest allocation");
    package_=Package{}; active_=false; error.clear();
    if(boot!=kElfSha256) { error="AT1RES unsupported actual boot ELF binding"; return false; }
    try {
        std::ifstream f(path,std::ios::binary|std::ios::ate);
        if(!f || f.tellg()!=std::streampos(kBlobBytes)) { error="AT1RES missing optional file/size"; return false; }
        std::vector<std::uint8_t> b(kBlobBytes); f.seekg(0);
        if(!f.read(reinterpret_cast<char*>(b.data()),b.size()) || f.peek()!=EOF) { error="AT1RES short/changed read"; return false; }
        active_=package_.load(b,error); return active_;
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
    if(active) std::copy(kBlobSha256.begin(),kBlobSha256.end(),blob.begin());
    s.pod(blob);
    auto pending=pending_;
    for(auto &p:pending) {
        s.pod(p.frame); s.pod(p.name); s.pod(p.out);
        s.pod(p.caller); s.pod(p.ordinal); s.pod(p.name_size);
    }
    if(active>1 || (active && (!package_.ready() ||
       std::string_view(blob.data(),blob.size())!=kBlobSha256)) ||
       (!active && blob!=std::array<char,64>{}))
        throw std::runtime_error("AT1RES state requires exact verified boot package");
    for(std::size_t i=0;i<pending.size();++i) {
        const auto &p=pending[i];
        if(!p.frame) {
            if(p.name || p.out || p.caller || p.ordinal || p.name_size)
                throw std::runtime_error("AT1RES malformed empty pending state");
            continue;
        }
        if(!active || p.ordinal>=9 || p.frame<7888 ||
           !ram(p.frame-7888,8192) || (p.frame&15) || (p.out&3) ||
           !ram(p.out,4) || p.name_size!=package_.assets()[p.ordinal].logical_name.size()+1 ||
           !ram(p.name,p.name_size) || overlap(p.out,4,p.frame-7888,8192) ||
           overlap(p.name,p.name_size,p.frame-7888,8192) || overlap(p.name,p.name_size,p.out,4))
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
    if(ld32(0x102298)!=0x27bdfed0 || ld32(0x100388)!=0x27bdfff0 ||
       ld32(0x10243c)!=0x0040882d || ld32(0x1024d8)!=0xdfb00110 ||
       sp<8192 || !ram(sp-8192,8192) || (sp&15) || (out&3) || !ram(out,4) ||
       overlap(out,4,sp-8192,8192)) return 0;
    auto empty=pending_.end();
    for(auto it=pending_.begin();it!=pending_.end();++it) {
        if(it->frame==sp-304) throw std::runtime_error("AT1RES duplicate pending stack frame");
        if(!it->frame) empty=it;
    }
    if(empty==pending_.end()) return 0;
    for(const auto &a:package_.assets()) {
        const auto size=std::uint32_t(a.logical_name.size()+1);
        if(!ram(n,size) || overlap(n,size,sp-8192,8192) || overlap(n,size,out,4)) continue;
        if(std::memcmp(PS2_RAM+n,a.logical_name.c_str(),size)) continue;
        *empty={sp-304,n,out,c.r[31].w[0],a.ordinal,size};
        return a.decoded_size;
    }
    return 0;
}
bool Session::finish(Cpu &c) {
    auto it=std::find_if(pending_.begin(),pending_.end(),[&](auto &p){return p.frame==c.r[29].w[0];});
    if(it==pending_.end()) return false;
    const auto p=*it; const auto data=package_.payload(p.ordinal); const auto dest=c.r[2].w[0];
    if(data.empty() || c.r[17].w[0]!=p.name || c.r[18].w[0]!=p.out ||
       ld32(p.frame+296)!=p.caller || (dest&15) || !ram(dest,std::uint32_t(data.size())) ||
       dest<0x100000+12745834 || overlap(dest,data.size(),p.frame-7888,8192) ||
       overlap(dest,data.size(),p.name,p.name_size) || overlap(dest,data.size(),p.out,4))
        throw std::runtime_error("AT1RES fatal post-allocation ABI/span/alias drift");
    std::memcpy(PS2_RAM+dest,data.data(),data.size());
    st32(p.out,std::uint32_t(data.size()));
    c.budget -= std::int32_t((data.size()+15)/16); // bounded native copy accounting, no clock reset
    *it={}; // Guest allocation survives package/session changes; original free owns it.
    return true;
}
Session &session() { static Session s; return s; }
}
