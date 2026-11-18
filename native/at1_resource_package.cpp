#include "at1_resource_package.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <numeric>
#include <stdexcept>
#include <unordered_set>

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
// Same canonical JSON bytes as asset_registry.asset_id. Retain archive ancestry,
// not dense package ordinals, decoded hashes or guessed renderer keys.
std::string json_string(std::string_view value) {
    std::string out="\"";
    for (auto c:value) { if (c=='"' || c=='\\') out+='\\'; out+=c; }
    return out+'"';
}
std::string source_id(std::string_view root,std::string_view original) {
    if (root.empty()) return {}; // Old aggregate bindings carry no ancestry.
    const auto bytes="[\"at1-resource-path-v1\",[\"RPK.BIN\","+json_string(root)+"],"+json_string(original)+"]";
    return "at1:"+hex(sha256({reinterpret_cast<const std::uint8_t*>(bytes.data()),bytes.size()}));
}
std::uint32_t u32(std::span<const std::uint8_t> b, std::size_t p) {
    if(p>b.size() || b.size()-p<4) throw std::runtime_error("AT1RES integer bounds");
    return b[p] | (std::uint32_t(b[p+1])<<8) | (std::uint32_t(b[p+2])<<16) | (std::uint32_t(b[p+3])<<24);
}
std::uint16_t u16(std::span<const std::uint8_t> b, std::size_t p) {
    if (p>b.size() || b.size()-p<2) throw std::runtime_error("AT1RES short TIM2 field");
    return std::uint16_t(b[p] | (std::uint32_t(b[p+1])<<8));
}
void tim2_bounds(std::span<const std::uint8_t> b) {
    // Validate the container envelope only. Original TIM2/GS consumers still
    // own pixel interpretation; unsupported input is never repaired or guessed.
    if (b.size()<16 || std::memcmp(b.data(),"TIM2",4) ||
        (b[4]!=3 && b[4]!=4) || b[5]>1)
        throw std::runtime_error("AT1RES unsupported TIM2 header");
    const auto count=u16(b,6);
    if (!count || count>(b.size()-16)/48) throw std::runtime_error("AT1RES TIM2 picture count");
    const std::size_t alignment=b[5]?128:16;
    std::size_t cursor=alignment;
    for (unsigned i=0;i<count;++i) {
        if (cursor>b.size() || b.size()-cursor<48) throw std::runtime_error("AT1RES TIM2 picture bounds");
        const auto total=u32(b,cursor), clut=u32(b,cursor+4), image=u32(b,cursor+8);
        const auto header=u16(b,cursor+12), width=u16(b,cursor+20), height=u16(b,cursor+22);
        if (header<48 || !width || !height || !image || total>b.size()-cursor ||
            total!=std::uint64_t(header)+image+clut)
            throw std::runtime_error("AT1RES TIM2 image/CLUT bounds");
        cursor+=total;
        if (i+1<count) cursor=(cursor+alignment-1)/alignment*alignment;
    }
}
std::string name(std::span<const std::uint8_t> b, std::size_t p) {
    if(p>b.size() || b.size()-p<64) throw std::runtime_error("AT1RES name bounds");
    std::string s;
    for(unsigned i=0;i<64;++i) {
        auto c=b[p+i];
        if(!c) {
            if(std::any_of(b.begin()+p+i,b.begin()+p+64,[](auto v){return v!=0;}))
                throw std::runtime_error("AT1RES name padding");
            return s;
        }
        if(c<32 || c>126) throw std::runtime_error("AT1RES name encoding");
        s+=char(c);
    }
    throw std::runtime_error("AT1RES unterminated name");
}
}
std::string package_sha256(std::span<const std::uint8_t> bytes) { return hex(sha256(bytes)); }
bool Package::load(std::span<const std::uint8_t> b, std::string &error,
                   const PackageBinding &binding) {
    return load_impl(b,error,binding,nullptr);
}
bool Package::load_owned(std::vector<std::uint8_t> b, std::string &error,
                         const PackageBinding &binding) {
    return load_impl(b,error,binding,&b);
}
bool Package::load_impl(std::span<const std::uint8_t> b, std::string &error,
                        const PackageBinding &binding, std::vector<std::uint8_t> *owned) {
    bytes_.clear(); assets_.clear(); name_index_.clear(); digest_.clear(); catalog_.reset(); error.clear();
    try {
        constexpr std::uint32_t header_bytes=128, row_bytes=224, sector_bytes=2048;
        // Authenticate every byte against a build-time trust anchor BEFORE any
        // metadata-driven allocation or exposure. Generic bounds remain required
        // even when a producer has mistakenly bound a malformed package.
        if (binding.blob_bytes < header_bytes || binding.blob_bytes > kMaximumResourceBytes ||
            b.size() != binding.blob_bytes || package_sha256(b) != binding.blob_sha256)
            throw std::runtime_error("AT1RES size/SHA-256 binding");
        const auto count=u32(b,12), payload_start=u32(b,24);
        if (!count || count>kMaximumResourceCount || count!=binding.asset_count ||
            std::uint64_t(header_bytes)+std::uint64_t(count)*row_bytes!=payload_start ||
            payload_start>b.size() || !binding.root_bytes || binding.root_bytes>kMaximumResourceBytes)
            throw std::runtime_error("AT1RES resource count/index bounds");
        if (std::memcmp(b.data(),"AT1RES01",8) || u32(b,8)!=1 ||
            u32(b,16)!=row_bytes || u32(b,20)!=header_bytes || u32(b,28)!=b.size() ||
            u32(b,32)!=binding.root_ordinal || u32(b,36)!=binding.root_sector ||
            u32(b,40)!=binding.root_bytes || u32(b,44)!=binding.member_table_offset ||
            std::any_of(b.begin()+112,b.begin()+128,[](auto v){return v!=0;}))
            throw std::runtime_error("AT1RES header/source extent binding");
        Hash elf_hash{}, source_hash{};
        std::copy_n(b.begin()+48,32,elf_hash.begin());
        std::copy_n(b.begin()+80,32,source_hash.begin());
        if (hex(elf_hash)!=binding.elf_sha256 || hex(source_hash)!=binding.source_sha256)
            throw std::runtime_error("AT1RES ELF/source binding");
        std::uint32_t end=payload_start;
        std::uint64_t source_end=0;
        std::vector<Asset> parsed; parsed.reserve(count);
        std::unordered_set<std::string> seen;
        const auto safe=[](std::string_view value) {
            if (value.empty() || value.front()=='/' || value.find_first_of("\\:")!=value.npos) return false;
            for (std::size_t start=0; start<value.size();) {
                const auto slash=value.find('/',start);
                const auto part=value.substr(start,slash==value.npos?value.size()-start:slash-start);
                if (part.empty() || part=="." || part=="..") return false;
                if (slash==value.npos) return true;
                start=slash+1;
            }
            return false; // trailing slash
        };
        if (!binding.root_name.empty() && (!safe(binding.root_name) ||
            !binding.root_name.ends_with(".fp") || std::any_of(binding.root_name.begin(),binding.root_name.end(),
                [](unsigned char c){return c<32 || c>126;})))
            throw std::runtime_error("AT1RES source ancestry");
        for (std::uint32_t i=0;i<count;++i) {
            const auto p=header_bytes+i*row_bytes;
            Asset a; a.source_name=name(b,p); a.logical_name=name(b,p+64);
            a.asset_id=source_id(binding.root_name,a.source_name);
            a.source_container=binding.root_name;
            a.ordinal=u32(b,p+128); a.sector=u32(b,p+132); a.compressed_size=u32(b,p+136);
            a.decoded_size=u32(b,p+140); a.offset=u32(b,p+144);
            auto folded=a.logical_name;
            for (auto &c:folded) if (c>='A' && c<='Z') c=char(c-'A'+'a');
            const std::uint64_t source_offset=std::uint64_t(a.sector)*sector_bytes;
            if (a.ordinal!=i || !safe(a.source_name) || !safe(a.logical_name) ||
                a.source_name!=a.logical_name+".lzr" || !a.logical_name.ends_with(".tm2") ||
                !seen.insert(folded).second || source_offset<source_end ||
                source_offset>binding.root_bytes || !a.compressed_size ||
                a.compressed_size>binding.root_bytes-source_offset ||
                a.decoded_size<16 || a.decoded_size>kMaximumAssetBytes || a.offset!=end ||
                a.offset>b.size() || a.decoded_size>b.size()-a.offset ||
                u32(b,p+148)!=0 || std::any_of(b.begin()+p+216,b.begin()+p+224,[](auto v){return v!=0;}) ||
                std::memcmp(b.data()+a.offset,"TIM2",4))
                throw std::runtime_error("AT1RES indexed extent/name/format");
            Hash decoded_hash{}; std::copy_n(b.begin()+p+184,32,decoded_hash.begin());
            if (sha256(b.subspan(a.offset,a.decoded_size))!=decoded_hash)
                throw std::runtime_error("AT1RES decoded payload digest");
            tim2_bounds(b.subspan(a.offset,a.decoded_size));
            source_end=source_offset+a.compressed_size;
            end+=a.decoded_size;
            parsed.push_back(std::move(a));
        }
        if (end!=b.size()) throw std::runtime_error("AT1RES payload end");
        if (owned) bytes_=std::move(*owned);
        else bytes_.assign(b.begin(),b.end());
        assets_=std::move(parsed);
        name_index_.resize(count); std::iota(name_index_.begin(),name_index_.end(),0u);
        std::sort(name_index_.begin(),name_index_.end(),[&](auto a,auto c){
            return assets_[a].logical_name<assets_[c].logical_name;
        });
        digest_=std::string(binding.blob_sha256);
        return true;
    } catch (const std::exception &e) {
        bytes_.clear(); assets_.clear(); name_index_.clear(); digest_.clear(); error=e.what(); return false;
    }
}
const Asset *Package::find(std::string_view logical_name) const {
    const auto found=std::lower_bound(name_index_.begin(),name_index_.end(),logical_name,
        [&](auto i,std::string_view value){return assets_[i].logical_name<value;});
    return found!=name_index_.end() && assets_[*found].logical_name==logical_name ? &assets_[*found] : nullptr;
}
std::shared_ptr<const at1::resources::SourceCatalog> Package::source_catalog() const {
    if (!ready()) return {};
    if (catalog_) return catalog_;
    auto result=std::make_shared<at1::resources::SourceCatalog>();
    result->package_sha256=digest_;
    result->root_ordinal=u32(bytes_,32);result->root_sector=u32(bytes_,36);
    result->member_table_offset=u32(bytes_,44);
    for (const auto &a:assets_) {
        if (a.asset_id.empty()) continue;
        const auto data=payload(a.ordinal);
        result->assets.push_back({a.asset_id,a.source_container,a.source_name,a.ordinal,a.sector,
                                 a.compressed_size,{data.begin(),data.end()}});
    }
    if (!result->assets.empty()) catalog_=std::move(result);
    return catalog_;
}
std::span<const std::uint8_t> Package::payload(std::size_t ordinal) const {
    if(!ready() || ordinal>=assets_.size()) return {};
    const auto &a=assets_[ordinal]; return std::span<const std::uint8_t>(bytes_).subspan(a.offset,a.decoded_size);
}
}
