#include "at1_sha256.hpp"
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
using ::at1::identity::Hash;
using ::at1::identity::sha256;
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
