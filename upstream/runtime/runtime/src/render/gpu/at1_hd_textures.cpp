#include "at1_hd_textures.hpp"
#include "at1_dds.hpp"
#include "replacement_intake.hpp"
#include "at1_resource_selection.hpp"
#include "at1_sha256.hpp"
#include "replacement_digest.hpp"
#include "replacement_name.hpp"
#include "replacement_worker.hpp"
#include "native_image_binding.hpp"
#include <algorithm>
#include <chrono>
#include <bit>
static_assert(std::endian::native == std::endian::little, "native GS/BC payload stream requires little endian");
#include <cstdio>
#include <cstring>
#include <exception>
#include <sstream>
#include <stdexcept>
#include <system_error>
namespace at1::hd {
namespace {
namespace stream = ps2::renderer::gpu::replacement;
void require(bool yes, const char *what) { if (!yes) throw std::runtime_error(what); }
// The source-resource adapter also reads bounded TIM2 words. Keep that reader
// local; DDS codec detail is not the source-identity interface.
std::uint32_t u32(std::span<const std::uint8_t> b,std::size_t p) {
    require(p + 4 <= b.size(),"truncated DDS");
    return b[p] | (std::uint32_t(b[p+1])<<8) | (std::uint32_t(b[p+2])<<16) | (std::uint32_t(b[p+3])<<24);
}
ArtProfile read_art_profile(const OverrideSource &source,const Image &image) {
    // The verified PLAYER bank contains only original DDS extents. Styles
    // belong to loose authoring roots, where they accompany individual files.
    if (source.bank) return ArtProfile::original_filter;
    auto path=source.path;path += ".at1style";
    const auto status=std::filesystem::symlink_status(path);
    if (!std::filesystem::exists(status)) return ArtProfile::original_filter;
    require(std::filesystem::is_regular_file(status),"invalid texture style file");
    asset_input::File input(path);
    const auto size=input.extent();
    require(size && size<=512,"oversized/empty texture style file");
    std::string bytes(std::size_t(size),'\0');
    std::uint64_t delivered=0;
    input.read_exact(bytes.data(),bytes.size(),delivered);
    require(input.extent()==size,"texture style changed during intake");
    std::istringstream fields(std::move(bytes));
    std::string magic,key,digest,profile,extra;
    std::uint32_t width=0,height=0,format=0;
    require(bool(fields>>magic>>key>>width>>height>>format>>digest>>profile) && !(fields>>extra),"invalid texture style fields");
    require(magic=="AT1STYLE1" && key==source.key && width==image.width && height==image.height && format==image.format,
            "texture style identity/geometry mismatch");
    require(digest.size()==64 && std::all_of(digest.begin(),digest.end(),[](char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');}),"invalid texture style digest");
    const auto hash=at1::identity::sha256({reinterpret_cast<const std::uint8_t*>(image.blocks.data()),image.blocks.size()*4});
    constexpr char hex[]="0123456789abcdef";
    for (unsigned i=0;i<hash.size();++i)
        require(digest[i*2]==hex[hash[i]>>4] && digest[i*2+1]==hex[hash[i]&15],"texture style payload mismatch");
    if (profile=="painted2d") return ArtProfile::painted2d;
    if (profile=="model") return ArtProfile::model;
    throw std::runtime_error("unknown texture art profile");
}

using stream::NormalizedName;
NormalizedName normalize_dds_name(const std::string &name) {
    auto stem = stream::dds_stem(name);
    if (!stem.starts_with("asset-")) return stream::replacement_name(stem);
    if (stem.size() != 70 || !std::all_of(stem.begin() + 6, stem.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    })) return {};
    return {std::move(stem)};
}
// The package directory describes original, contiguous DDS files. The same
// DDS reader validates a loose file and a named slice of this owned handle.
std::vector<OverrideSource> open_locale_bank(const std::filesystem::path &path) {
    const auto file=std::make_shared<asset_input::File>(path);
    const auto extent=file->extent();
    std::array<std::uint8_t,16> header{};
    std::uint64_t delivered=0;
    file->read_at(0,header.data(),header.size(),delivered);
    require(std::memcmp(header.data(),"AT1DDS01",8)==0,"invalid installed texture bank signature");
    const auto count=dds::detail::u32(header,8), table_bytes=dds::detail::u32(header,12);
    require(count && count<=4096 && table_bytes>=count*9 && table_bytes<=1u<<20,
            "installed texture bank directory bounds");
    std::uint64_t payload=header.size()+table_bytes;
    require(payload<=extent && extent-payload<=256u<<20,"installed texture bank payload bounds");
    std::vector<std::uint8_t> index(table_bytes);
    file->read_at(header.size(),index.data(),index.size(),delivered);
    std::span<const std::uint8_t> directory(index);
    std::vector<OverrideSource> result;
    result.reserve(count);
    for (unsigned i=0;i<count;++i) {
        const auto key_bytes=dds::detail::u32(directory,0), bytes=dds::detail::u32(directory,4);
        directory=directory.subspan(8);
        require(key_bytes && key_bytes<=96 && key_bytes<=directory.size() && bytes>=128 &&
                bytes<=64u<<20 && bytes<=extent-payload,"installed texture bank member bounds");
        std::string key(reinterpret_cast<const char *>(directory.data()),key_bytes);
        require(!key.starts_with("asset-") && normalize_dds_name(key+".dds").key==key &&
                (result.empty() || result.back().key<key),"installed texture bank key or ordering");
        result.push_back({path,OverrideLayer::localization,std::move(key),file,
                          static_cast<std::uint32_t>(payload),bytes,static_cast<std::uint32_t>(extent)});
        directory=directory.subspan(key_bytes);
        payload+=bytes;
    }
    require(directory.empty() && payload==extent && file->extent()==extent,"installed texture bank trailing data or changed extent");
    return result;
}
}
std::string normalize_name(const std::string &name) { return normalize_dds_name(name).key; }
Image parse_dds(std::span<const std::uint8_t> b) {
    const auto layout=dds::inspect(b,b.size());
    Image im; im.width=layout.width; im.height=layout.height; im.format=layout.format;
    std::vector<std::uint32_t> words(layout.bytes/4);
    std::memcpy(words.data(),b.data()+layout.offset,layout.bytes);
    im.blocks=std::move(words);
    return im;
}
std::uint32_t decode_texel(const Image &im,std::uint32_t x,std::uint32_t y) {
    return dds::decode_texel({im.width,im.height,im.format,im.blocks},x,y);
}

const char *override_layer_name(OverrideLayer layer) {
    switch (layer) {
    case OverrideLayer::user_hd: return "user-hd";
    case OverrideLayer::native_fix: return "native-fix";
    case OverrideLayer::localization: return "localization";
    default: return "unresolved";
    }
}
const OverrideSource *OverrideResolver::resolve(const std::string &key,const std::string &source_key) const {
    const auto it=key.empty()?paths_.end():paths_.find(key);
    const auto source=source_key.empty()?paths_.end():paths_.find(source_key);
    const auto *exact=it==paths_.end()?nullptr:&it->second;
    const auto *asset=source==paths_.end()?nullptr:&source->second;
    // Language/correction priority dominates naming style. Exact GS key wins
    // ties within a layer; a selected corrupt file still cannot fall through.
    return asset && (!exact || asset->layer>exact->layer)?asset:exact;
}
void OverrideResolver::configure(const std::string &root, const std::string &locale_root,
                                 const std::string &native_fixes_root) {
    paths_.clear(); counts_={}; compatible_keys_.reset(); source_keys_=false;
    // Publish the complete index only. A bad higher-priority root must never
    // leave a lower-priority language/artwork active after configure fails.
    decltype(paths_) combined;
    Counts counts;
    decltype(compatible_keys_) compatible_keys;
    bool source_keys=false;
    auto index=[&](const std::string &value, OverrideLayer layer) {
        const auto selected=at1::resource_selection::select_utf8(value);
        if (!selected.replaced()) return std::size_t(0);
        at1::resource_selection::verify(selected,at1::resource_selection::Shape::directory);
        const auto p=layer==OverrideLayer::user_hd ? stream::user_root(selected.path) : selected.path;
        std::vector<OverrideSource> lane;
        std::filesystem::path bank;
        bool styles=false;
        const auto register_key=[&](const NormalizedName &name) {
            if (name.key.starts_with("asset-")) source_keys=true;
            else compatible_keys.add(name);
        };
        stream::visit_files(p,[&](const std::filesystem::path &path,const std::string &filename) {
            if (layer==OverrideLayer::localization && path==p/"locale.at1dds") {
                bank=path;
                return;
            }
            if (layer==OverrideLayer::localization && path.extension()==".at1style") styles=true;
            auto parsed=normalize_dds_name(filename);
            if (parsed.key.empty()) return;
            register_key(parsed);
            lane.push_back({path,layer,std::move(parsed.key)});
        });
        if (!bank.empty()) {
            require(lane.empty() && !styles,"installed texture bank conflicts with loose DDS or styles");
            lane=open_locale_bank(bank);
            for (const auto &source:lane) register_key(normalize_dds_name(source.key+".dds"));
        }
        require(!lane.empty(),layer==OverrideLayer::localization ? "PS2_AT1_TEXTURE_LOCALE_ROOT contains no supported DDS names" :
                             layer==OverrideLayer::native_fix ? "PS2_AT1_TEXTURE_FIXES_ROOT contains no supported DDS names" :
                                                                "PS2_NATIVE_TEXTURES contains no supported DDS names");
        for (auto &source:lane) {
            const auto [entry,inserted]=combined.try_emplace(source.key);
            require(inserted || entry->second.layer!=layer,"duplicate normalized replacement key within root");
            entry->second=std::move(source);
        }
        return lane.size();
    };
    // Resolve by explicit policy, independent of directory traversal order.
    counts.user_hd=index(root,OverrideLayer::user_hd);
    counts.native_fix=index(native_fixes_root,OverrideLayer::native_fix);
    counts.localization=index(locale_root,OverrideLayer::localization);

    paths_=std::move(combined); counts_=counts;
    compatible_keys_=compatible_keys; source_keys_=source_keys;
}

std::vector<const OverrideSource *> OverrideResolver::localization_sources() const {
    std::vector<const OverrideSource *> result;
    result.reserve(counts_.localization);
    for (const auto &[key, source] : paths_) {
        (void)key;
        if (source.layer == OverrideLayer::localization) result.push_back(&source);
    }
    std::sort(result.begin(), result.end(), [](auto a, auto b) { return a->key < b->key; });
    return result;
}

void Consumer::describe(Image &image,const OverrideSource &source) {
    image.key=source.key;
    image.source=source;
    image.art_profile=read_art_profile(source,image);
}
void Consumer::report_load(const OverrideSource &source,Budget::Notice notice,
                           const stream::BudgetStats &stats) noexcept {
    using stream::LoadEvent;
    switch (notice.event) {
    case LoadEvent::loaded:
        if (stats.load<=16)
            std::fprintf(stderr,"[native-hd] load key=%s size=%ux%u format=%s layer=%s\n",source.key.c_str(),
                         notice.image->width,notice.image->height,dds::format_info(notice.image->format).name,
                         override_layer_name(source.layer));
        break;
    case LoadEvent::over_budget:
        if (stats.over_budget<=8)
            std::fprintf(stderr,"[native-hd] budget refusal key=%s bytes=%zu budget=%zu\n",
                         source.key.c_str(),notice.bytes,notice.budget);
        break;
    case LoadEvent::io:
    case LoadEvent::invalid:
        const bool retry=notice.event==LoadEvent::io;
        if ((retry ? stats.io_errors : stats.bad_dds)<=8)
            std::fprintf(stderr,"[native-hd] %s key=%s layer=%s: %s\n",retry ? "retry" : "reject",
                         source.key.c_str(),override_layer_name(source.layer),notice.message);
        break;
    }
}

Consumer::Consumer() : Consumer(default_budget, 96u << 20) {}
Consumer::Consumer(std::size_t budget, std::size_t locale_cap)
    : locale_cap_(std::min<std::size_t>(locale_cap, 96u << 20)),
      cache_(budget,{stream::Pinned::skip,stream::Arrivals::completed_frame,stream::PressureRetry::when_reclaimable},
             report_load) {}
Consumer::~Consumer() = default;

void Consumer::configure(const std::string &root, const std::string &locale_root,
                         const std::string &native_fixes_root, UserHdLoading user_hd_loading) {
    cache_.clear();
    enabled_=false;
    ++generation_;
    overrides_={};
    selected_overrides_={}; native_memo_.clear();
    source_override_shapes_.reset();
    overrides_.configure(root,locale_root,native_fixes_root);
    refresh_source_override_shapes();
    enabled_=overrides_.indexed()!=0;
    if (!enabled_) return;
    const auto &n=overrides_.counts();
    if (n.user_hd && user_hd_loading == UserHdLoading::background) {
        try {
            cache_.start_reader();
        } catch (const std::exception &e) {
            std::fprintf(stderr, "[native-hd] could not start texture reader: %s\n", e.what());
        }
    }
    std::fprintf(stderr,"[native-hd] indexed=%zu hd=%zu locale=%zu fixes=%zu budget=%zu bytes (index only)\n",
                 overrides_.indexed(),n.user_hd,n.localization,n.native_fix,cache_.budget());
}

void Consumer::prepare_localization() {
    // Locale textures participate in the authored menu on their first draw.
    // The optional HD queue may arrive later; translated UI must not do so.
    const auto count = overrides_.counts().localization;
    if (!count || !cache_.empty()) return;
    const auto shared = std::min<std::size_t>(cache_.budget()/2, 32u << 20);
    const auto sources=overrides_.localization_sources();
    const bool installed=!sources.empty() && bool(sources.front()->bank);
    // A selected installation is complete before the first draw. Its export
    // already bounds the original DDS bytes to 256 MiB in total.
    const auto cap=installed ? std::size_t(256u<<20) : std::max(shared,locale_cap_);
    constexpr std::size_t file_limit = 512;
    if (!installed && (count > file_limit || !cap)) {
        std::fprintf(stderr,"[native-hd-locale] startup set exceeds file/byte budget; using demand intake\n");
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    const auto before=stats().dds_read_bytes;
    const auto check_bank=[&] {
        if (installed && sources.front()->bank->extent()!=sources.front()->bank_bytes)
            throw std::runtime_error("installed texture bank extent changed during startup");
    };
    try {
        if (const auto *failed=cache_.prepare(sources,cap,shared,installed,check_bank)) {
            if (installed) throw std::runtime_error("installed texture working set exceeds its declared extent");
            std::fprintf(stderr,"[native-hd-locale] startup set refused at %s; using demand intake\n",failed->key.c_str());
            return;
        }
    } catch (const std::bad_alloc &) {
        if (installed) throw;
        std::fprintf(stderr,"[native-hd-locale] startup allocation refused; using demand intake\n");
        return;
    }
    const auto ms = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    std::fprintf(stderr,"[native-hd-locale] prepared=%zu bytes=%zu read=%llu startup_ms=%.2f\n",
                 sources.size(),stats().cachebytes,static_cast<unsigned long long>(stats().dds_read_bytes-before),ms);
}

void Consumer::publish_ready(std::uint64_t intervals) {
    cache_.publish_ready(intervals);
}
void Consumer::reset() {
    selected_overrides_={};
    native_memo_.clear();
    native_sources_.clear();
}
namespace {
unsigned tim2_psm_class(unsigned psm) {
    if(ps2::gs::is_eight(psm))return ps2::gs::PSMT8;
    if(ps2::gs::is_four(psm))return ps2::gs::PSMT4;
    if(psm==ps2::gs::PSMCT16S)return ps2::gs::PSMCT16;
    return psm;
}
unsigned tim2_shape(unsigned psm,unsigned tw,unsigned th) {
    return (psm<<8)|(th<<4)|tw;
}
// A cheap content shortlist at distributed logical texels. Collisions
// still enter the exact proof below; this hash never establishes identity.
std::uint32_t tim2_pixel(std::span<const std::uint8_t> bytes,unsigned pixel,unsigned bits) {
    const auto at=std::size_t(pixel)*bits/8;
    if (bits==4) return (bytes[at]>>((pixel&1)*4))&15u;
    std::uint32_t value=0;
    for (unsigned k=0;k<bits/8;++k) value|=std::uint32_t(bytes[at+k])<<(k*8);
    return value;
}
template<class Read>
std::uint64_t tim2_probe(unsigned pixels,Read read) {
    std::uint64_t key=14695981039346656037ull;
    for (unsigned k=0;k<4;++k) key=(key^read(k*(pixels-1)/3))*1099511628211ull;
    return key;
}
struct SourcePixels {
    unsigned psm{},tw{},th{},bits{};
    std::span<const std::uint8_t> image,clut;
};
std::optional<SourcePixels> source_pixels(const at1::resources::SourceAsset &asset) {
    const auto b=std::span<const std::uint8_t>(asset.tim2);
    if (asset.asset_id.empty() || b.size()<16 || std::memcmp(b.data(),"TIM2",4) ||
        (b[4]!=3 && b[4]!=4) || b[5]>1) return {};
    const auto short_at=[&](std::size_t p) { return std::uint32_t(b[p])|(std::uint32_t(b[p+1])<<8); };
    const std::size_t at=b[5]?128u:16u;
    if (short_at(6)!=1 || at>b.size() || b.size()-at<48) return {};
    const auto total=u32(b,at), clut=u32(b,at+4), image=u32(b,at+8);
    const auto header=short_at(at+12), colors=short_at(at+14);
    if (header<48 || total>b.size()-at || total!=std::uint64_t(header)+image+clut) return {};
    const auto tex0=std::uint64_t(u32(b,at+24))|(std::uint64_t(u32(b,at+28))<<32);
    const unsigned original=(tex0>>20)&63, psm=tim2_psm_class(original);
    const unsigned tw=(tex0>>26)&15, th=(tex0>>30)&15;
    // Indexed source assets must be canonical T4/T8, irrespective of
    // the request's native lanes. CT16(S) keeps its existing alias.
    if ((psm!=0 && psm!=1 && psm!=2 && psm!=0x13 && psm!=0x14) ||
        ((psm==0x13 || psm==0x14) && original!=psm) || tw>10 || th>10) return {};
    const unsigned width=1u<<tw,height=1u<<th;
    const unsigned bits=psm==0x14?4u:psm==0x13?8u:psm==2?16u:psm==1?24u:32u;
    const unsigned count=ps2::gs::palette_entries(psm);
    if (b[at+16]!=0 || b[at+17]!=1 || b[at+19]!=(psm==0x14?4u:psm==0x13?5u:psm==2?1u:psm==1?2u:3u) ||
        short_at(at+20)!=width || short_at(at+22)!=height ||
        !image || image!=std::uint64_t(width)*height*bits/8 ||
        (count ? b[at+18]!=3 || colors!=count || clut!=count*4 || ((tex0>>51)&0x3ff)!=0 :
                 clut!=0 || colors!=0)) return {};
    const auto pixels=b.subspan(at+header,image);
    return SourcePixels{psm,tw,th,bits,pixels,b.subspan(at+header+image,clut)};
}

}
void Consumer::refresh_sources() {
    ++cache_.stats.source_observations;
    const bool changed=at1::resources::source_catalog.refresh(source_observer_);
    if(changed && source_observer_.value())++cache_.stats.source_acquisitions;
    if(changed || source_catalog_!=source_observer_.value())bind_sources(source_observer_.value());
}

void Consumer::bind_sources(std::shared_ptr<const at1::resources::SourceCatalog> catalog) {
    // Explicit binding is also the release boundary for an observed package.
    // A caller dropping source evidence must not leave the observer pinning it.
    if(catalog!=source_observer_.value())source_observer_.reset();
    if (source_catalog_==catalog) return;
    selected_overrides_={};
    source_shapes_.clear();
    source_override_shapes_.reset();
    source_catalog_=std::move(catalog); native_memo_.clear();
    if (!source_catalog_) return;
    try {
        for (const auto &asset:source_catalog_->assets) {
            const auto parsed=source_pixels(asset);
            if(!parsed)continue;
            const auto &[psm,tw,th,bits,pixels,clut]=*parsed;
            const auto probe=tim2_probe((1u<<tw)*(1u<<th),
                [&](unsigned pixel){ return tim2_pixel(pixels,pixel,bits); });
            source_shapes_[tim2_shape(psm,tw,th)][probe].push_back({&asset,pixels,clut});
        }
    } catch (const std::bad_alloc &) {
        // A partial index cannot certify uniqueness. Leave the optional
        // source-identity result unresolved without changing any draw.
        source_shapes_.clear();
    }
    refresh_source_override_shapes();
}
void Consumer::refresh_source_override_shapes() {
    source_override_shapes_.reset();
    if (!overrides_.source_keys()) return;
    try {
        for (const auto &[shape, bucket]:source_shapes_) {
            for (const auto &[probe, candidates]:bucket) {
                (void)probe;
                if (std::ranges::any_of(candidates,[&](const Tim2Candidate &candidate) {
                    return candidate.asset->asset_id.size()>=4 &&
                        overrides_.resolve({}, "asset-"+candidate.asset->asset_id.substr(4));
                })) {
                    source_override_shapes_.set(shape);
                    break;
                }
            }
        }
    } catch (const std::bad_alloc &) {
        // Optional fast rejection may never turn an allocation failure into
        // a missed replacement. Fall back to the full proof instead.
        source_override_shapes_.set();
    }
}
bool Consumer::may_have_source_override(std::uint64_t tex0) const noexcept {
    const auto psm=tim2_psm_class(unsigned((tex0>>20)&63u));
    return overrides_.source_keys() &&
        source_override_shapes_[tim2_shape(psm,unsigned((tex0>>26)&15u),unsigned((tex0>>30)&15u))];
}
std::size_t Consumer::NativeHash::operator()(const NativeKey &key) const noexcept {
    return static_cast<std::size_t>(XXH3_64bits(key.data(),sizeof(key)));
}
std::size_t Consumer::NativeHash::operator()(const NativeSourceKey &key) const noexcept {
    return static_cast<std::size_t>(XXH3_64bits(key.data(),sizeof(key)));
}
namespace {
namespace owned_image = ps2::renderer::gpu::hw::native_image;
std::uint64_t native_texa(const owned_image::Texture &texture) {
    return (texture.texa&255u) | (std::uint64_t((texture.texa>>8)&255u)<<32) |
        (texture.aem ? 0x8000u : 0u);
}
bool native_shape(const Request &r,const owned_image::Texture &texture) {
    const auto tw=std::uint32_t((r.tex0>>26)&15),th=std::uint32_t((r.tex0>>30)&15);
    const auto &image=texture.images[0];
    return texture.levels==1 && image && image->revision &&
        image->format==((r.tex0>>20)&63u) && tw<=10 && th<=10 &&
        texture.width>=(1u<<tw) && texture.height>=(1u<<th) &&
        image->width>=texture.width && image->height>=texture.height &&
        image->complete();
}
}
// Only single-level, complete images enter either memo. Sampling reads the
// immutable pixel owner with this view's row stride, format and source region;
// publication IDs, transfer addresses and unselected mip slots are not inputs.
Consumer::NativeSourceKey Consumer::native_source_key(const Request &r,const owned_image::Texture &texture) {
    const auto &image=*texture.images[0];
    return {reinterpret_cast<std::uintptr_t>(image.pixels.get()),
            (std::uint64_t(image.width)<<32)|image.height,(r.tex0>>20)&0x3fffu,r.clamp};
}
std::string Consumer::native_hash(const Request &r,const owned_image::Texture &texture) {
    const auto psm=std::uint32_t((r.tex0>>20)&63),tw=std::uint32_t((r.tex0>>26)&15),th=std::uint32_t((r.tex0>>30)&15);
    const auto count=ps2::gs::palette_entries(psm),cpsm=texture.palette_format;
    if ((!count && psm!=0) || tw>10 || th>10 || r.mipmapped || texture.levels!=1 ||
        (count && cpsm!=0 && cpsm!=1 && cpsm!=2 && cpsm!=10)) { ++cache_.stats.unsupported; return {}; }
    const auto &image=*texture.images[0];
    const auto region=stream::source_region(r.tex0,r.clamp);
    const auto source_key=native_source_key(r,texture);
    auto *found=native_sources_.find(source_key,image.pixels);
    if (!found) {
        const auto width=region.width ? region.width : 1u<<tw;
        const auto height=region.height ? region.height : 1u<<th;
        if (region.x+width>1024 || region.y+height>1024) { ++cache_.stats.unsupported; return {}; }
        const auto digest=stream::level_digest(image,width,height,region);
        if (!digest) { ++cache_.stats.incoherent; return {}; }
        ++cache_.stats.pixel_digest_scans;
        found=&native_sources_.get(source_key,image.pixels);
        *found=*digest;
    }
    if (count && (!texture.palette || !texture.palette->covers(count))) { ++cache_.stats.incoherent; return {}; }
    return stream::lookup_name(*found,r.tex0,native_texa(texture),region,cpsm,
        {count ? texture.palette->entries.data() : nullptr,count});
}
namespace {
bool same_source_pixels(const owned_image::Texture &texture,unsigned width,unsigned height,unsigned bits,
                        std::span<const std::uint8_t> pixels,std::span<const std::uint8_t> clut) {
    const auto count=bits==4 ? 16u : bits==8 ? 256u : 0u;
    for(unsigned k=0;k<count;++k) {
        const auto stored=count==256 ? ps2::gs::index8_position(k) : k;
        if(!texture.palette->valid[k] || texture.palette->entries[k]!=u32(clut,stored*4))return false;
    }
    const auto &image=*texture.images[0];
    const auto source=image.source_bytes();
    if (image.width==width) return std::memcmp(source.data(),pixels.data(),pixels.size())==0;
    if (bits==4 && ((width|image.width)&1u)) {
        // Cropping can split a packed byte on either side of a row.
        for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x)
            if (image.sample(std::size_t(y)*image.width+x)!=tim2_pixel(pixels,y*width+x,bits)) return false;
        return true;
    }
    const auto stride=std::size_t(image.width)*bits/8;
    const auto row=width*bits/8;
    for (unsigned y=0;y<height;++y)
        if (std::memcmp(source.data()+y*stride,pixels.data()+y*row,row)) return false;
    return true;
}
}
bool source_matches_native(const Request &r,const owned_image::Texture &texture,
                           const at1::resources::SourceAsset &expected) {
    if(r.mipmapped || texture.levels!=1 || !native_shape(r,texture))return false;
    const auto region=stream::source_region(r.tex0,r.clamp);
    if(region.x || region.y || region.width || region.height)return false;
    const auto source=source_pixels(expected);
    if(!source || tim2_shape(source->psm,source->tw,source->th)!=
        tim2_shape(tim2_psm_class(unsigned(r.tex0>>20)&63u),unsigned(r.tex0>>26)&15u,unsigned(r.tex0>>30)&15u))return false;
    const auto count=ps2::gs::palette_entries(unsigned(r.tex0>>20)&63u);
    if(count && (!texture.palette || texture.palette_format!=0))return false;
    // The source author already names the complete asset. Only the complete
    // original image and latched CLUT can certify the selected artwork.
    return same_source_pixels(texture,1u<<source->tw,1u<<source->th,source->bits,source->image,source->clut);
}
SourceMatch Consumer::native_source_match(const Request &r,const owned_image::Texture &texture) const {
    if (!source_catalog_ || r.mipmapped || texture.levels!=1) return {};
    const auto psm=std::uint32_t((r.tex0>>20)&63),tw=std::uint32_t((r.tex0>>26)&15),th=std::uint32_t((r.tex0>>30)&15);
    const auto count=ps2::gs::palette_entries(psm);
    const bool color16=psm==2 || psm==10;
    if ((!count && !color16 && psm!=0 && psm!=1) || tw>10 || th>10 ||
        (count && (!texture.palette || texture.palette_format!=0))) return {};
    const auto region=stream::source_region(r.tex0,r.clamp);
    if (region.x || region.y || region.width || region.height) return {}; // no inferred crop
    const auto width=1u<<tw,height=1u<<th;
    const auto &image=*texture.images[0];
    if (image.width<width || image.height<height) return {};
    const auto bucket=source_shapes_.find(tim2_shape(tim2_psm_class(psm),tw,th));
    if (bucket==source_shapes_.end()) return {};
    const auto pixel=[&](unsigned i) {return image.sample(std::size_t(i/width)*image.width+i%width);};
    const auto shortlist=bucket->second.find(tim2_probe(width*height,pixel));
    if (shortlist==bucket->second.end()) return {};
    const auto bits=count==16 ? 4u : count ? 8u : color16 ? 16u : psm==1 ? 24u : 32u;
    SourceMatch result;
    for (const auto &candidate:shortlist->second) {
        const bool same=same_source_pixels(texture,width,height,bits,candidate.image,candidate.clut);
        if (same) {
            if (result.status!=SourceMatch::Status::unresolved) return {SourceMatch::Status::ambiguous,nullptr,0};
            result={SourceMatch::Status::unique_package_content,candidate.asset,0};
        }
    }
    return result;
}
std::shared_ptr<const Image> Consumer::lookup_native(const Request &r,const owned_image::Texture &texture,
                                                    std::string *computed_key) {
    return lookup_native_selected(r,texture,computed_key,nullptr);
}
// A World material retains the immutable image, palette and interpretation
// together. The directory selection stays fixed until
// the source catalog or pack changes. The payload owner alone decides residency,
// refusal and retries. Only selections from the live directory are retained.
std::shared_ptr<const Image> Consumer::lookup_native(const Request &r,
        const std::shared_ptr<const owned_image::Texture> &texture) {
    if (!enabled_ || !texture) return {};
    if (!overrides_.may_have_compatible_key(r.tex0) && !may_have_source_override(r.tex0)) {
        ++cache_.stats.lookup;
        if (overrides_.source_keys()) ++cache_.stats.source_shape_filtered;
        return {};
    }
    const auto address=reinterpret_cast<std::uintptr_t>(texture.get());
    auto &entry=selected_overrides_[(address>>4 ^ address>>12) % selected_overrides_.size()];
    if (entry.request==r && entry.texture.lock()==texture) {
        ++cache_.stats.lookup;
        return entry.source ? lookup_resolved(*entry.source,nullptr) : nullptr;
    }
    std::optional<const OverrideSource *> selection;
    auto image=lookup_native_selected(r,*texture,nullptr,nullptr,&selection);
    if (selection) entry={*selection,r,texture};
    return image;
}
Consumer::NativeMemo &Consumer::native_memo(const Request &r,const owned_image::Texture &texture) {
    const auto source=native_source_key(r,texture);
    const auto &palette=texture.palette;
    const bool expand_palette=palette && (texture.palette_format==2 || texture.palette_format==10);
    const NativeKey key{source[0],source[1],source[2]|(std::uint64_t(r.mipmapped)<<14),source[3],
        palette ? palette->revision : 0,
        texture.palette_format,expand_palette ? native_texa(texture) : 0};
    return native_memo_.get(key,texture.images[0]->pixels);
}
void Consumer::resolve_native_source(NativeMemo &memo,const Request &r,const owned_image::Texture &texture) const {
    if (memo.source_ready) return;
    memo.match=native_source_match(r,texture);
    if (memo.match.status==SourceMatch::Status::unique_package_content)
        memo.source_key="asset-"+memo.match.asset->asset_id.substr(4);
    memo.source_ready=true;
}
SourceMatch Consumer::source_match_native(const Request &r,const owned_image::Texture &texture) {
    if (!source_catalog_ || r.mipmapped || !native_shape(r,texture)) return {};
    try {
        auto &memo=native_memo(r,texture);
        resolve_native_source(memo,r,texture);
        return memo.match;
    } catch (const std::bad_alloc &) { return {}; }
}
std::shared_ptr<const Image> Consumer::lookup_native_selected(const Request &r,const owned_image::Texture &texture,
                                                             std::string *computed_key,bool *refused,
                                                             std::optional<const OverrideSource *> *selection) {
    if (refused) *refused=false;
    if (computed_key) computed_key->clear();
    if (!enabled_) return {};
    ++cache_.stats.lookup;
    const bool try_compatible=computed_key || overrides_.may_have_compatible_key(r.tex0);
    const bool try_source=may_have_source_override(r.tex0);
    if (!try_compatible && !try_source) {
        if (overrides_.source_keys()) ++cache_.stats.source_shape_filtered;
        return {};
    }
    if (!native_shape(r,texture)) {
        ++cache_.stats.unsupported; ++cache_.stats.reject; return {};
    }
    try {
        auto &memo=native_memo(r,texture);
        if (try_compatible && !memo.compatible_ready) {
            memo.key=native_hash(r,texture); memo.compatible_ready=true;
        }
        if (try_source) resolve_native_source(memo,r,texture);
        if (computed_key) *computed_key=memo.key;
        if (memo.key.empty() && memo.source_key.empty()) {
            if (try_compatible) ++cache_.stats.reject;
            else if (selection) *selection=nullptr;
            return {};
        }
        const auto *file=overrides_.resolve(memo.key,memo.source_key);
        if (selection) *selection=file;
        if (!file) return {};
        return lookup_resolved(*file,refused);
    } catch (const std::bad_alloc &) {
        if (refused) *refused=true;
        ++cache_.stats.cache_pressure; ++cache_.stats.reject; return {};
    }
}
std::shared_ptr<const Image> Consumer::lookup_resolved(const OverrideSource &file,bool *refused) {
    ++cache_.stats.hit;
    return cache_.lookup(file,file.layer==OverrideLayer::user_hd,refused);
}
std::shared_ptr<const TextureSnapshot> Consumer::snapshot_native(const Request &r,const owned_image::Texture &texture,
                                                               SnapshotStatus *status) {
    return snapshot_native_region(r,texture,nullptr,status);
}
std::shared_ptr<const TextureSnapshot> Consumer::snapshot_native(const Request &r,const owned_image::Texture &texture,
                                                               TextureRect required,SnapshotStatus *status) {
    return snapshot_native_region(r,texture,&required,status);
}
std::shared_ptr<const TextureSnapshot> Consumer::snapshot_native_region(const Request &r,const owned_image::Texture &texture,
                                                                      const TextureRect *required,SnapshotStatus *status) {
    const auto fail=[&](SnapshotStatus why)->std::shared_ptr<const TextureSnapshot> {
        if (status) *status=why;
        return {};
    };
    if (r.mipmapped || texture.levels!=1) return fail(SnapshotStatus::unsupported_mipmap);
    const auto psm=std::uint32_t((r.tex0>>20)&63),cpsm=texture.palette_format;
    const auto count=ps2::gs::palette_entries(psm);
    if ((!count && psm!=0 && psm!=1 && psm!=2 && psm!=10) ||
        (count && cpsm!=0 && cpsm!=1 && cpsm!=2 && cpsm!=10))
        return fail(SnapshotStatus::unsupported_format);
    const auto tw=std::uint32_t((r.tex0>>26)&15),th=std::uint32_t((r.tex0>>30)&15);
    if (tw>10 || th>10) return fail(SnapshotStatus::invalid_dimensions);
    if (!native_shape(r,texture)) return fail(SnapshotStatus::unknown_texel);
    if (count && !texture.palette) return fail(SnapshotStatus::invalid_palette);
    const auto source_width=1u<<tw,source_height=1u<<th;
    const TextureRect source{0,0,source_width,source_height};
    if (required && !source.contains(*required)) return fail(SnapshotStatus::invalid_region);
    try {
        bool refused=false;
        const auto replacement=lookup_native_selected(r,texture,nullptr,&refused);
        if (!replacement && refused) return fail(SnapshotStatus::replacement_unavailable);
        TextureRect rect=required?*required:source;
        TextureRect pixels{};
        if (replacement) {
            const auto region=stream::source_region(r.tex0,r.clamp);
            rect={region.x,region.y,region.width?region.width:source_width,
                  region.height?region.height:source_height};
            if (!TextureRect{0,0,1024,1024}.contains(rect)) return fail(SnapshotStatus::invalid_region);
            const auto crop=owned_image::exact_crop(rect,required?*required:rect,replacement->width,replacement->height);
            if (!crop) return fail(SnapshotStatus::invalid_region);
            rect=crop->source;
            pixels=crop->pixels;
        }
        const auto used=required?*required:rect;
        const auto width=replacement?pixels.width:rect.width;
        const auto height=replacement?pixels.height:rect.height;
        if (!width || !height || width>4096 || height>4096 ||
            std::uint64_t(width)*height>snapshot_pixel_limit)
            return fail(SnapshotStatus::invalid_dimensions);
        const auto &image=*texture.images[0];
        if (!TextureRect{0,0,image.width,image.height}.contains(used))
            return fail(SnapshotStatus::invalid_region);
        auto result=std::make_shared<TextureSnapshot>();
        result->width=width;result->height=height;
        result->source_width=source_width;result->source_height=source_height;result->source_rect=rect;
        if (replacement) {
            // Both native_hash and same_source_pixels prove the complete
            // selected CLUT before admitting a replacement. No original
            // indices or colors are needed to decode this DDS crop.
            result->source=replacement->source;
            result->art_profile=replacement->art_profile;
            result->pixels.resize(std::size_t(width)*height);
            dds::decode_region({replacement->width,replacement->height,replacement->format,replacement->blocks},
                               pixels.x,pixels.y,width,height,result->pixels);
        } else {
            // Shape, format and extent were checked above. A sparse palette
            // only fails if the requested region actually reads a missing color.
            auto rgba=owned_image::decode(image,texture.palette.get(),native_texa(texture),texture.aem,used,cpsm);
            if (!rgba) return fail(SnapshotStatus::unknown_palette);
            result->pixels=std::move(*rgba);
        }
        if (status) *status=SnapshotStatus::ready;
        return result;
    } catch (const std::bad_alloc &) { return fail(SnapshotStatus::allocation_failure); }
}
void Consumer::report() const {
    if (!enabled_) return;
    const auto &s=cache_.stats;
    std::fprintf(stderr,"[native-hd] lookup=%llu hit=%llu load=%llu draw=%llu reject=%llu cachebytes=%zu incoherent=%llu unsupported=%llu bad_dds=%llu io_errors=%llu evict=%llu cache_pressure=%llu over_budget=%llu dds_read_bytes=%llu streamed=%llu queue_full=%llu pixel_digest_scans=%llu source_shape_filtered=%llu source_observations=%llu source_acquisitions=%llu\n",
        (unsigned long long)s.lookup,(unsigned long long)s.hit,(unsigned long long)s.load,(unsigned long long)s.draw,(unsigned long long)s.reject,s.cachebytes,
        (unsigned long long)s.incoherent,(unsigned long long)s.unsupported,(unsigned long long)s.bad_dds,(unsigned long long)s.io_errors,(unsigned long long)s.evict,
        (unsigned long long)s.cache_pressure,(unsigned long long)s.over_budget,(unsigned long long)s.dds_read_bytes,
        (unsigned long long)s.streamed,(unsigned long long)s.queue_full,(unsigned long long)s.pixel_digest_scans,
        (unsigned long long)s.source_shape_filtered,
        (unsigned long long)s.source_observations,(unsigned long long)s.source_acquisitions);
}
} // namespace at1::hd
