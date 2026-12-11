#include "at1_hd_textures.hpp"
#include "at1_dds.hpp"
#include "at1_dds_file.hpp"
#include "at1_resource_selection.hpp"
#include "at1_sha256.hpp"
#include <fstream>
#include "replacement_stream.hpp"
#include "pcsx2_replacement_key.hpp"
#include "native_image_binding.hpp"
#include "at1_hd_xxhash.h"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <bit>
static_assert(std::endian::native == std::endian::little, "native GS/BC payload stream requires little endian");
#include <cstdio>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <exception>
#include <mutex>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <thread>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__linux__)
#include <sys/resource.h>
#endif

namespace at1::hd {
namespace {
using ps2::renderer::gpu::replacement::Region;
namespace stream = ps2::renderer::gpu::replacement;
void require(bool yes, const char *what) { if (!yes) throw std::runtime_error(what); }
// The source-resource adapter also reads bounded TIM2 words. Keep that reader
// local; DDS codec detail is not the source-identity interface.
std::uint32_t u32(std::span<const std::uint8_t> b,std::size_t p) {
    require(p + 4 <= b.size(),"truncated DDS");
    return b[p] | (std::uint32_t(b[p+1])<<8) | (std::uint32_t(b[p+2])<<16) | (std::uint32_t(b[p+3])<<24);
}
struct SnapshotAxis {
    std::uint32_t source, extent, pixel, count;
};
// Pick the smallest enclosing source rectangle whose boundaries are also DDS
// pixel boundaries. Integer HD scales have a one-source-texel grid. For a
// fractional scale, this retains exact density without inventing a stretched
// crop or rounding its origin to a different source UV.
SnapshotAxis snapshot_axis(std::uint32_t first,std::uint32_t count,std::uint32_t origin,
                           std::uint32_t extent,std::uint32_t pixels) {
    const auto step=extent/std::gcd(extent,pixels);
    const auto lo=(first-origin)/step*step;
    const auto hi=((first-origin+count+step-1)/step)*step;
    const auto pixel=std::uint32_t(std::uint64_t(lo)*pixels/extent);
    const auto end=std::uint32_t(std::uint64_t(hi)*pixels/extent);
    return {origin+lo,hi-lo,pixel,end-pixel};
}
std::uint64_t number(std::string_view s, int base) {
    std::uint64_t n = 0;
    const auto r = std::from_chars(s.data(), s.data()+s.size(), n, base);
    require(!s.empty() && r.ec == std::errc{} && r.ptr == s.data()+s.size(), "invalid filename number");
    return n;
}
ArtProfile read_art_profile(const OverrideSource &source,const Image &image) {
    // The verified PLAYER bank contains only original DDS extents. Styles
    // belong to loose authoring roots, where they accompany individual files.
    if (source.bank) return ArtProfile::original_filter;
    auto path=source.path;path += ".at1style";
    require(!std::filesystem::is_symlink(path),"texture style file must not be a symlink");
    if (!std::filesystem::exists(path)) return ArtProfile::original_filter;
    require(std::filesystem::is_regular_file(path),"invalid texture style file");
    std::ifstream input(path,std::ios::binary);
    require(bool(input),"cannot open texture style file");
    std::array<char,513> bytes{};
    input.read(bytes.data(),bytes.size());
    const auto size=input.gcount();
    require(!input.bad() && size>0 && size<=512,"oversized/empty texture style file");
    std::istringstream fields(std::string(bytes.data(),std::size_t(size)));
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

struct NormalizedName {
    std::string key;
    std::uint32_t compatible_bits = 0;
};
NormalizedName normalize_dds_name(const std::string &name) {
    try {
        std::string n = name;
        for (char &c:n) if (c>='A' && c<='Z') c=char(c-'A'+'a');
        if (n.size()<5 || n.substr(n.size()-4)!=".dds") return {};
        n.resize(n.size()-4);
        if (n.starts_with("asset-")) {
            require(n.size()==70 && std::all_of(n.begin()+6,n.end(),[](char c){
                return (c>='0' && c<='9') || (c>='a' && c<='f');}),"invalid AssetId filename");
            return {std::move(n)};
        }
        std::vector<std::string> parts;
        std::size_t start=0;
        for (;;) { auto p=n.find('-',start); parts.push_back(n.substr(start,p-start)); if(p==n.npos)break; start=p+1; }
        require(parts.size()>=2 && parts.size()<=4 && parts.back().size()==8,"invalid name fields");
        artonelico::hd::ReplacementKey k;
        k.tex0_hash=number(parts[0],16); require(parts[0].size()<=16,"long hash");
        k.bits=std::uint32_t(number(parts.back(),16)) & ~(1u<<14);
        std::size_t i=1;
        if (artonelico::hd::ReplacementKey::has_palette(k.bits&63u)) {
            require(i<parts.size()-1 && parts[i].size()<=16,"missing palette");
            k.clut_hash=number(parts[i++],16);
        } else require((k.bits&63u)==0 || (k.bits&63u)==1 || (k.bits&63u)==2 || (k.bits&63u)==10 || ((k.bits&63u)>=48 && (k.bits&63u)<=58),"unsupported PSM");
        if (i<parts.size()-1) {
            auto r=parts[i++]; require(r.size()>1 && r[0]=='r',"invalid region"); r.erase(0,1);
            auto x=r.find('x');
            if (x!=r.npos) {
                const auto w=number(std::string_view(r).substr(0,x),10), h=number(std::string_view(r).substr(x+1),10);
                require(w<=65535 && h<=65535,"large region"); k.region_width=std::uint32_t(w); k.region_height=std::uint32_t(h);
            } else {
                require(r.size()<=16,"long region"); const auto v=number(r,16);
                const auto a=std::int16_t(v), b=std::int16_t(v>>16), c=std::int16_t(v>>32), d=std::int16_t(v>>48);
                require(b>=a && d>=c,"negative region"); k.region_width=unsigned(b-a); k.region_height=unsigned(d-c);
            }
            require(k.region_width || k.region_height,"empty region");
        }
        require(i==parts.size()-1,"extra fields");
        return {k.lookup_name(),k.bits};
    } catch (const std::exception &) { return {}; }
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
    std::unordered_map<std::string,OverrideSource> combined;
    Counts counts;
    decltype(compatible_keys_) compatible_keys;
    bool source_keys=false;
    auto index=[&](const std::string &value, OverrideLayer layer) {
        const auto selected=at1::resource_selection::select_utf8(value);
        if (!selected.replaced()) return std::size_t(0);
        at1::resource_selection::verify(selected,at1::resource_selection::Shape::directory);
        auto p=selected.path;
        if (layer==OverrideLayer::user_hd && std::filesystem::is_directory(p/"replacements")) p/="replacements";
        require(!std::filesystem::is_symlink(p),"replacement root must not be a symlink");
        std::vector<OverrideSource> lane;
        std::filesystem::path bank;
        bool styles=false;
        const auto register_key=[&](const NormalizedName &name) {
            if (name.key.starts_with("asset-")) source_keys=true;
            else compatible_keys[name.compatible_bits & (signature_count-1)]=true;
        };
        std::size_t files=0;
        for (const auto &e:std::filesystem::recursive_directory_iterator(p)) {
            require(++files<=100000 && !e.is_symlink(),"replacement root too large or contains symlinks");
            if (!e.is_regular_file()) continue;
            if (layer==OverrideLayer::localization && e.path()==p/"locale.at1dds") {
                bank=e.path();
                continue;
            }
            if (layer==OverrideLayer::localization && e.path().extension()==".at1style") styles=true;
            const auto n=e.path().filename().u8string();
            auto parsed=normalize_dds_name(std::string(n.begin(),n.end()));
            if (parsed.key.empty()) continue;
            register_key(parsed);
            lane.push_back({e.path(),layer,std::move(parsed.key)});
        }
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

struct Consumer::Intake {
    std::shared_ptr<Image> image;
    std::exception_ptr error;
    std::size_t bytes = 0;
    std::uint64_t read_bytes = 0, digest = 0;

    template<class Admit>
    static Intake read(const OverrideSource &source, const Admit &admit) {
        return read_with(source, [&](dds::File &input) {
            return admit(input.layout().bytes) ? read_blocks(input) : BlockPayload{};
        });
    }
    static BlockPayload read_blocks(dds::File &input) {
        const auto count=input.layout().bytes / 4;
        auto words=std::make_shared_for_overwrite<std::uint32_t[]>(count);
        input.read_base({words.get(),count});
        return BlockPayload(words,count);
    }
    // A full cache can still admit another name for resident bytes. Compare
    // same-size candidates in one bounded read, without allocating a second
    // base level or guessing identity from the filename/header. The file
    // reader has already validated the complete DDS extent, including mips.
    static BlockPayload share_blocks(dds::File &input, const PayloadIndex &payloads) {
        std::vector<std::shared_ptr<Payload>> candidates;
        for (const auto &[digest, weak] : payloads) {
            (void)digest;
            if (auto payload=weak.lock(); payload && payload->blocks.size()*4==input.layout().bytes)
                candidates.push_back(std::move(payload));
        }
        if (candidates.empty() || !input.visit_base([&](std::size_t offset, std::span<const char> chunk) {
            std::erase_if(candidates, [&](const auto &candidate) {
                return std::memcmp(chunk.data(), candidate->blocks.data()+offset/4, chunk.size())!=0;
            });
            return !candidates.empty();
        })) return {};
        return candidates.front()->blocks;
    }
    template<class Load>
    static Intake read_with(const OverrideSource &source, const Load &load, bool bank_batch=false) {
        Intake result;
        try {
            if (source.bank && !bank_batch && source.bank->extent()!=source.bank_bytes)
                throw std::runtime_error("installed texture bank extent changed since admission");
            dds::File input(source.path, result.read_bytes, source.bank, source.offset, source.bytes,
                            bank_batch ? source.bank_bytes : 0);
            const auto &layout = input.layout();
            result.bytes = layout.bytes;
            auto blocks = load(input);
            if (blocks.empty()) return result;
            auto image = std::make_shared<Image>();
            image->key = source.key;
            image->width = layout.width;
            image->height = layout.height;
            image->format = layout.format;
            image->blocks = std::move(blocks);
            image->source = source;
            image->art_profile = read_art_profile(source, *image);
            // Keep the full payload scan with intake, off the publication
            // thread for streamed HD. Exact comparisons still decide sharing.
            result.digest = XXH3_64bits(image->blocks.data(),result.bytes);
            result.image = std::move(image);
        } catch (...) {
            result.error = std::current_exception();
        }
        return result;
    }
};

void Consumer::Payload::reserve_user() {
    if (users.size()==users.capacity()) users.reserve(std::max<std::size_t>(1,users.size()*2));
}
bool Consumer::Payload::evictable() const {
    return std::all_of(users.begin(),users.end(),[](const Cached *entry) {
        return entry->image.use_count()==1;
    });
}
void Consumer::unlink(Payload &payload) noexcept {
    if (payload.older) payload.older->newer=payload.newer;
    else oldest_=payload.newer;
    if (payload.newer) payload.newer->older=payload.older;
    else newest_=payload.older;
    payload.older=payload.newer=nullptr;
}
void Consumer::touch(Payload &payload) noexcept {
    if (payload.startup_resident) return;
    payload.used=++clock_;
    if (newest_==&payload) return;
    if (payload.newer) unlink(payload);
    payload.older=newest_;
    if (newest_) newest_->newer=&payload;
    else oldest_=&payload;
    newest_=&payload;
}
std::shared_ptr<Consumer::Payload> Consumer::matching_payload(const PayloadIndex &payloads, const BlockPayload &blocks,
                                                            std::uint64_t digest) {
    const auto [first,last]=payloads.equal_range(digest);
    for (auto it=first;it!=last;++it)
        if (auto payload=it->second.lock(); payload && payload->blocks==blocks) return payload;
    return {};
}
std::shared_ptr<Consumer::Payload> Consumer::create_payload(PayloadIndex &payloads, const BlockPayload &blocks,
                                                          std::uint64_t digest) {
    auto payload=std::make_shared<Payload>();
    payload->digest=digest;
    payload->blocks=blocks;
    // Reserve the first membership before publication. A failed allocation
    // must not leave an expired weak node in the index between admissions.
    payload->reserve_user();
    payloads.emplace(digest,payload);
    return payload;
}
void Consumer::attach_payload(Cached &entry, std::shared_ptr<Payload> payload, std::shared_ptr<Image> image) {
    // Callers reserve membership before any eviction or byte accounting.
    entry.user_index = payload->users.size();
    payload->users.push_back(&entry);
    image->blocks=payload->blocks;
    entry.payload=std::move(payload);
    entry.image=std::move(image);
}

// The worker receives resolved file identities only. The render owner alone
// touches immutable source evidence, the replacement cache, and frame batch data.
class Consumer::Worker {
public:
    struct Job {
        OverrideSource source;
        Intake intake{};
        bool ready = false;
    };

    explicit Worker(std::size_t cache_budget)
        : cache_budget_(cache_budget), thread_([this] { run(); }) {}
    ~Worker() {
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
        }
        changed_.notify_one();
        thread_.join();
    }

    bool enqueue(const OverrideSource &source) {
        {
            std::lock_guard lock(mutex_);
            if (jobs_.size() == job_limit) return false;
            jobs_.push_back(std::make_unique<Job>(Job{source}));
        }
        changed_.notify_one();
        return true;
    }

    std::unique_ptr<Job> take(std::size_t remaining, bool first) {
        std::unique_ptr<Job> job;
        {
            std::lock_guard lock(mutex_);
            if (jobs_.empty() || !jobs_.front()->ready) return {};
            const auto &intake = jobs_.front()->intake;
            const auto payload = intake.image ? intake.bytes : 0;
            if (!first && payload > remaining) return {};
            job = std::move(jobs_.front());
            jobs_.pop_front();
            --started_;
            staged_ -= payload;
        }
        changed_.notify_one();
        return job;
    }

private:
    static constexpr std::size_t job_limit = 16;
    static constexpr std::size_t staging_budget = 16u << 20;
    const std::size_t cache_budget_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<std::unique_ptr<Job>> jobs_;
    std::size_t started_ = 0, staged_ = 0;
    bool stop_ = false;
    std::thread thread_;

    void run() {
#if defined(_WIN32)
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__linux__)
        setpriority(PRIO_PROCESS, 0, 5);
#endif
        for (;;) {
            Job *job;
            {
                std::unique_lock lock(mutex_);
                changed_.wait(lock, [this] { return stop_ || started_ < jobs_.size(); });
                if (stop_) return;
                job = jobs_[started_++].get();
            }
            std::size_t reserved = 0;
            auto intake = Intake::read(job->source, [&](std::size_t bytes) {
                if (bytes > cache_budget_) return false;
                std::unique_lock lock(mutex_);
                changed_.wait(lock, [&] {
                    return stop_ || staged_ == 0 ||
                           (bytes <= staging_budget && staged_ <= staging_budget - bytes);
                });
                if (stop_) return false;
                staged_ += bytes;
                reserved = bytes;
                return true;
            });
            std::lock_guard lock(mutex_);
            if (!intake.image) staged_ -= reserved;
            job->intake = std::move(intake);
            job->ready = true;
        }
    }
};

Consumer::Consumer() : Consumer(default_budget, 96u << 20) {}
Consumer::Consumer(std::size_t budget, std::size_t locale_cap)
    : budget_(budget), locale_cap_(std::min<std::size_t>(locale_cap, 96u << 20)) {}
Consumer::~Consumer() = default;

void Consumer::configure(const std::string &root, const std::string &locale_root,
                         const std::string &native_fixes_root, UserHdLoading user_hd_loading) {
    worker_.reset();
    oldest_=newest_=nullptr;
    enabled_=false; ++generation_; overrides_={}; cache_.clear(); payloads_.clear(); ++payload_revision_;
    selected_overrides_={}; native_memo_.clear(); stats_={}; locale_extra_=0;
    previous_frame_clock_=frame_clock_=clock_;
    frame_requested_=false;
    source_override_shapes_.reset();
    overrides_.configure(root,locale_root,native_fixes_root);
    refresh_source_override_shapes();
    enabled_=overrides_.indexed()!=0;
    if (!enabled_) return;
    const auto &n=overrides_.counts();
    if (n.user_hd && user_hd_loading == UserHdLoading::background) {
        try {
            worker_ = std::make_unique<Worker>(budget_);
        } catch (const std::exception &e) {
            std::fprintf(stderr, "[native-hd] could not start texture reader: %s\n", e.what());
        }
    }
    std::fprintf(stderr,"[native-hd] indexed=%zu hd=%zu locale=%zu fixes=%zu budget=%zu bytes (index only)\n",
                 overrides_.indexed(),n.user_hd,n.localization,n.native_fix,budget_);
}

void Consumer::prepare_localization() {
    // Locale textures participate in the authored menu on their first draw.
    // The optional HD queue may arrive later; translated UI must not do so.
    const auto count = overrides_.counts().localization;
    if (!count || !cache_.empty()) return;
    const auto shared = std::min<std::size_t>(budget_/2, 32u << 20);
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
    decltype(cache_) staged;
    PayloadIndex payloads;
    std::size_t bytes = 0;
    std::uint64_t reads = 0;
    const auto check_bank=[&] {
        if (installed && sources.front()->bank->extent()!=sources.front()->bank_bytes)
            throw std::runtime_error("installed texture bank extent changed during startup");
    };
    check_bank();
    try {
        for (const auto *source : sources) {
            auto intake = Intake::read_with(*source, [&](dds::File &input) -> BlockPayload {
                const auto n = input.layout().bytes;
                return n<=cap-bytes ? Intake::read_blocks(input) : Intake::share_blocks(input,payloads);
            }, installed);
            reads += intake.read_bytes;
            if (installed && intake.error) std::rethrow_exception(intake.error);
            if (installed && !intake.image) throw std::runtime_error("installed texture working set exceeds its declared extent");
            if (intake.error || !intake.image) {
                // Do not let a partly warmed pack (or a failed speculative
                // read) change precedence/corruption semantics in gameplay.
                stats_.dds_read_bytes += reads;
                std::fprintf(stderr,"[native-hd-locale] startup set refused at %s; using demand intake\n",source->key.c_str());
                return;
            }
            const auto it=staged.try_emplace(source->key).first;
            auto &cached=it->second;
            cached.key=&it->first;
            const auto &blocks=intake.image->blocks;
            auto payload=matching_payload(payloads,blocks,intake.digest);
            if (!payload) {
                payload=create_payload(payloads,blocks,intake.digest);
                payload->startup_resident=true;
                bytes+=intake.bytes;
            } else payload->reserve_user();
            attach_payload(cached,std::move(payload),std::move(intake.image));
        }
    } catch (const std::bad_alloc &) {
        if (installed) throw;
        stats_.dds_read_bytes += reads;
        std::fprintf(stderr,"[native-hd-locale] startup allocation refused; using demand intake\n");
        return;
    }
    check_bank();
    cache_.swap(staged);
    payloads_.swap(payloads);
    ++payload_revision_;
    locale_extra_ = bytes - std::min(bytes, shared);
    stats_.load += cache_.size();
    stats_.cachebytes = bytes;
    stats_.dds_read_bytes += reads;
    const auto ms = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    std::fprintf(stderr,"[native-hd-locale] prepared=%zu bytes=%zu read=%llu startup_ms=%.2f\n",
                 cache_.size(),bytes,static_cast<unsigned long long>(reads),ms);
}

void Consumer::publish_ready(std::uint64_t intervals) {
    if (!worker_) return;
    constexpr std::size_t frame_budget = 4u << 20;
    while(intervals--) {
        std::size_t remaining = frame_budget;
        // One larger base level may progress by itself. The limit applies to new
        // cache arrivals, never to images already visible in successive frames.
        while (auto job = worker_->take(remaining, remaining == frame_budget)) {
            const auto it = cache_.find(job->source.key);
            auto &entry = it->second; // a pending entry is retained until its job completes
            entry.pending = false;
            const auto bytes = job->intake.image ? job->intake.bytes : 0;
            if (!finish_intake(entry, job->source, std::move(job->intake)))
                cache_.erase(it);
            else if (entry.image) {
                touch(*entry.payload);
                ++stats_.streamed;
            }
            remaining -= std::min(remaining, bytes);
        }
        if (frame_requested_) {
            previous_frame_clock_=frame_clock_;
            frame_clock_=clock_;
            frame_requested_=false;
        }
        // An empty or unfinished queue has no ready item that another
        // budget could admit. The source cannot enqueue here, so catch-up
        // takes at most the bounded worker job count plus one empty check.
        if(remaining==frame_budget)break;
    }
}
void Consumer::reset() {
    selected_overrides_={};
    native_memo_.clear();
    native_sources_.clear();
}
namespace {
unsigned tim2_psm_class(unsigned psm) {
    switch (psm) {
    case 0x13: case 0x1b: return 0x13;
    case 0x14: case 0x24: case 0x2c: return 0x14;
    case 2: case 10: return 2;
    default: return psm;
    }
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
    const unsigned count=psm==0x14?16u:psm==0x13?256u:0u;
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
    ++stats_.source_observations;
    const bool changed=at1::resources::source_catalog.refresh(source_observer_);
    if(changed && source_observer_.value())++stats_.source_acquisitions;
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
struct BlockSample { unsigned word, shift, mask; };
BlockSample replacement_block_sample(unsigned psm,unsigned x,unsigned y) {
    constexpr unsigned column[2][8]={{0,1,4,5,8,9,12,13},{2,3,6,7,10,11,14,15}};
    if (psm==0) return {y/2*16+column[y&1][x],0,~0u};
    const auto row=y&3u;
    const auto phase=((row>>1)^(y/4&1u)) ? 8u : 0u;
    const auto word=y/4*16+(column[row&1][x&7u]^phase);
    if (psm==0x13) return {word,((x>>3)*2+(row>>1))*8,255};
    if (psm==0x14) return {word,(x&24u)+((row&2u)<<1),15};
    throw std::logic_error("unsupported replacement filename block format");
}
template<class T> bool same_native_owner(const std::weak_ptr<const T> &old,
                                       const std::shared_ptr<const T> &current) {
    return !old.owner_before(current) && !current.owner_before(old);
}
std::uint64_t native_texa(const owned_image::Texture &texture) {
    return (texture.texa&255u) | (std::uint64_t((texture.texa>>8)&255u)<<32) |
        (texture.aem ? 0x8000u : 0u);
}
bool native_shape(const Request &r,const owned_image::Texture &texture) {
    const auto tw=std::uint32_t((r.tex0>>26)&15),th=std::uint32_t((r.tex0>>30)&15);
    const auto &image=texture.images[0];
    return texture.levels==1 && image && image->id && image->revision &&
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
    const auto count=stream::palette_entries(psm),cpsm=texture.palette_format;
    if ((!count && psm!=0) || tw>10 || th>10 || r.mipmapped || texture.levels!=1 ||
        (count && cpsm!=0 && cpsm!=1 && cpsm!=2 && cpsm!=10)) { ++stats_.unsupported; return {}; }
    const auto &image=*texture.images[0];
    const auto region=stream::source_region(r.tex0,r.clamp);
    const auto source_key=native_source_key(r,texture);
    auto *found=native_sources_.find(source_key);
    if (!found || !same_native_owner(found->pixels,image.pixels)) {
        XXH3_state_t state; XXH3_64bits_reset(&state);
        std::array<std::uint32_t,64> words{};
        struct IncompleteImage {};
        const auto pixel=[&](unsigned x,unsigned y) {
            if (x>=image.width || y>=image.height) throw IncompleteImage{};
            return image.sample(std::size_t(y)*image.width+x);
        };
        const auto block=[&](unsigned x,unsigned y) {
            // Compatibility filenames encode GS block order. Serialize one
            // local block from owned samples; the fixed origin is a format
            // codec, never an address lookup or a read of shadow memory.
            words.fill(0);
            const auto width=psm==0x13 ? 16u : psm==0x14 ? 32u : 8u;
            const auto height=psm==0x13 || psm==0x14 ? 16u : 8u;
            const auto bits=owned_image::bits_per_sample(psm);
            for (unsigned row=0;row<height;++row) for (unsigned column=0;column<width;++column) {
                const auto at=replacement_block_sample(psm,column,row);
                if (at.word>=words.size() || at.shift>32u-bits || at.mask!=(~0u>>(32u-bits)))
                    throw std::logic_error("native replacement block codec has an invalid layout");
                words[at.word]|=(pixel(x+column,y+row)&at.mask)<<at.shift;
            }
            return std::span<const std::uint8_t,256>(reinterpret_cast<const std::uint8_t *>(words.data()),256);
        };
        const auto update=[&](auto bytes) { XXH3_64bits_update(&state,bytes.data(),bytes.size()); };
        stream::Result result;
        try {
            result=count ? stream::stream_indexed_level(psm,tw,th,region,pixel,block,update) :
                           stream::stream_color32_level(tw,th,region,pixel,block,update);
        } catch (const IncompleteImage &) { ++stats_.incoherent; return {}; }
        if (result!=stream::Result::ok) { ++stats_.unsupported; return {}; }
        ++stats_.pixel_digest_scans;
        if (!found) found=&native_sources_.get(source_key);
        *found={image.pixels,XXH3_64bits_digest(&state)};
    }
    std::uint64_t palette_hash=0;
    const auto texa=native_texa(texture);
    if (count) {
        if (!texture.palette || texture.palette_first>512u-count) { ++stats_.incoherent; return {}; }
        const auto &palette=*texture.palette;
        for (unsigned i=0;i<count;++i)
            if (!palette.valid[texture.palette_first+i]) { ++stats_.incoherent; return {}; }
        const auto *values=palette.entries.data()+texture.palette_first;
        if (cpsm==2 || cpsm==10) {
            const auto ta0=texture.texa&255u,ta1=(texture.texa>>8)&255u;
            std::array<std::uint32_t,256> expanded;
            for (unsigned i=0;i<count;++i) {
                const auto value=values[i];
                const auto alpha=(value&0x8000u) ? ta1 : texture.aem && !(value&0x7fffu) ? 0u : ta0;
                expanded[i]=((value&31u)<<3)|(((value>>5)&31u)<<11)|(((value>>10)&31u)<<19)|(alpha<<24);
            }
            palette_hash=XXH3_64bits(expanded.data(),count*sizeof(std::uint32_t));
        } else palette_hash=XXH3_64bits(values,count*sizeof(std::uint32_t));
    }
    return artonelico::hd::ReplacementKey::from_compatible_hashes(found->digest,palette_hash,
        r.tex0,texa,region.width,region.height).lookup_name();
}
namespace {
bool same_source_pixels(const owned_image::Texture &texture,unsigned width,unsigned height,unsigned bits,
                        std::span<const std::uint8_t> pixels,std::span<const std::uint8_t> clut) {
    const auto count=bits==4 ? 16u : bits==8 ? 256u : 0u;
    for(unsigned k=0;k<count;++k) {
        const auto logical=texture.palette_first+k;
        const auto stored=count==256 ? (k&~24u)|((k&8u)<<1)|((k&16u)>>1) : k;
        if(!texture.palette->valid[logical] || texture.palette->entries[logical]!=u32(clut,stored*4))return false;
    }
    const auto &image=*texture.images[0];
    for(unsigned i=0;i<width*height;++i)
        if(image.sample(std::size_t(i/width)*image.width+i%width)!=tim2_pixel(pixels,i,bits))return false;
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
    const auto count=stream::palette_entries(unsigned(r.tex0>>20)&63u);
    if(count && (!texture.palette || texture.palette_format!=0 || texture.palette_first>512u-count))return false;
    // The source author already names the complete asset. Only the complete
    // original image and latched CLUT can certify the selected artwork.
    return same_source_pixels(texture,1u<<source->tw,1u<<source->th,source->bits,source->image,source->clut);
}
SourceMatch Consumer::native_source_match(const Request &r,const owned_image::Texture &texture) const {
    if (!source_catalog_ || r.mipmapped || texture.levels!=1) return {};
    const auto psm=std::uint32_t((r.tex0>>20)&63),tw=std::uint32_t((r.tex0>>26)&15),th=std::uint32_t((r.tex0>>30)&15);
    const auto count=stream::palette_entries(psm);
    const bool color16=psm==2 || psm==10;
    if ((!count && !color16 && psm!=0 && psm!=1) || tw>10 || th>10 ||
        (count && (!texture.palette || texture.palette_format!=0 || texture.palette_first>512u-count))) return {};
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
        ++stats_.lookup;
        if (overrides_.source_keys()) ++stats_.source_shape_filtered;
        return {};
    }
    const auto address=reinterpret_cast<std::uintptr_t>(texture.get());
    auto &entry=selected_overrides_[(address>>4 ^ address>>12) % selected_overrides_.size()];
    if (entry.request==r && entry.texture.lock()==texture) {
        ++stats_.lookup;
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
        reinterpret_cast<std::uintptr_t>(palette.get()),
        (std::uint64_t(texture.palette_format)<<32)|texture.palette_first,expand_palette ? native_texa(texture) : 0};
    auto &memo=native_memo_.get(key);
    // Addresses select a bucket; only the same immutable ownership can reuse
    // its answer. Allocator address reuse after retirement is always a miss.
    const auto &pixels=texture.images[0]->pixels;
    if (!same_native_owner(memo.pixels,pixels) || !same_native_owner(memo.palette,palette)) {
        memo={}; memo.pixels=pixels; memo.palette=palette;
    }
    return memo;
}
SourceMatch Consumer::source_match_native(const Request &r,const owned_image::Texture &texture) {
    if (!source_catalog_ || r.mipmapped || !native_shape(r,texture)) return {};
    try {
        auto &memo=native_memo(r,texture);
        if (!memo.source_ready) {
            memo.match=native_source_match(r,texture);
            if (memo.match.status==SourceMatch::Status::unique_package_content)
                memo.source_key="asset-"+memo.match.asset->asset_id.substr(4);
            memo.source_ready=true;
        }
        return memo.match;
    } catch (const std::bad_alloc &) { return {}; }
}
std::shared_ptr<const Image> Consumer::lookup_native_selected(const Request &r,const owned_image::Texture &texture,
                                                             std::string *computed_key,bool *refused,
                                                             std::optional<const OverrideSource *> *selection) {
    if (refused) *refused=false;
    if (computed_key) computed_key->clear();
    if (!enabled_) return {};
    ++stats_.lookup;
    const bool try_compatible=computed_key || overrides_.may_have_compatible_key(r.tex0);
    const bool try_source=may_have_source_override(r.tex0);
    if (!try_compatible && !try_source) {
        if (overrides_.source_keys()) ++stats_.source_shape_filtered;
        return {};
    }
    if (!native_shape(r,texture)) {
        ++stats_.unsupported; ++stats_.reject; return {};
    }
    try {
        auto &memo=native_memo(r,texture);
        if (try_compatible && !memo.compatible_ready) {
            memo.key=native_hash(r,texture); memo.compatible_ready=true;
        }
        if (try_source && !memo.source_ready) {
            memo.match=native_source_match(r,texture);
            if (memo.match.status==SourceMatch::Status::unique_package_content)
                memo.source_key="asset-"+memo.match.asset->asset_id.substr(4);
            memo.source_ready=true;
        }
        if (computed_key) *computed_key=memo.key;
        if (memo.key.empty() && memo.source_key.empty()) {
            if (try_compatible) ++stats_.reject;
            else if (selection) *selection=nullptr;
            return {};
        }
        const auto *file=overrides_.resolve(memo.key,memo.source_key);
        if (selection) *selection=file;
        if (!file) return {};
        return lookup_resolved(*file,refused);
    } catch (const std::bad_alloc &) {
        if (refused) *refused=true;
        ++stats_.cache_pressure; ++stats_.reject; return {};
    }
}
std::shared_ptr<const Image> Consumer::lookup_resolved(const OverrideSource &file,bool *refused) {
    frame_requested_=true;
    // Native UI needs to distinguish no replacement from an explicit selection
    // whose payload cannot be used. A null image alone cannot express that.
    if (refused) *refused=true;
    const auto &cache_key=file.key;
    ++stats_.hit;
    auto it=cache_.find(cache_key);
    if (it!=cache_.end() && it->second.waiting_for_bytes) {
        const auto used_through=worker_ && file.layer==OverrideLayer::user_hd ? previous_frame_clock_ : ~std::uint64_t{};
        if (it->second.waiting_payload_revision==payload_revision_ &&
            !can_fit(it->second.waiting_for_bytes,used_through)) {
            if (refused && worker_ && file.layer==OverrideLayer::user_hd) *refused=false;
            ++stats_.cache_pressure; ++stats_.reject;
            return {}; // no repeated disk read/decode while the same pins block admission
        }
        cache_.erase(it); it=cache_.end();
    }
    if (it==cache_.end()) {
        try {
            // Allocate the node/key/buckets before intake can evict residents
            // or account a new image. Null Cached entries are already supported
            // refusal states: can_fit and eviction ignore their absent payload.
            it=cache_.try_emplace(cache_key).first;
            auto &c=it->second;
            c.key=&it->first;
            if (worker_ && file.layer==OverrideLayer::user_hd) {
                if (!worker_->enqueue(file)) {
                    cache_.erase(it);
                    if (refused) *refused=false;
                    ++stats_.queue_full;
                    return {};
                }
                c.pending=true;
            } else {
                auto intake=Intake::read_with(file,[this](dds::File &input) {
                    const auto bytes=input.layout().bytes;
                    if (bytes>budget_) return BlockPayload{};
                    return can_fit(bytes) ? Intake::read_blocks(input) : Intake::share_blocks(input,payloads_);
                });
                if (!finish_intake(c, file, std::move(intake))) {
                    cache_.erase(it);
                    return {};
                }
            }
        } catch (const std::bad_alloc &) {
            // Resource pressure is not evidence that these bytes are corrupt.
            // Do not leave a permanent refusal after transient metadata/payload
            // allocation failure. All throwing allocations precede eviction.
            if (it!=cache_.end()) cache_.erase(it);
            ++stats_.cache_pressure; ++stats_.reject; return {};
        }
    }
    if (it->second.payload) touch(*it->second.payload);
    // A pending optional image can still use the certified original snapshot.
    // An unavailable selected image rejects snapshot admission.
    if (refused) *refused=!it->second.image && !it->second.pending;
    return it->second.image;
}

bool Consumer::finish_intake(Cached &entry, const OverrideSource &source, Intake intake) {
    stats_.dds_read_bytes += intake.read_bytes;
    if (intake.error) {
        try {
            std::rethrow_exception(intake.error);
        } catch (const std::bad_alloc &) {
            // A transient allocation failure must never poison the key.
            ++stats_.cache_pressure; ++stats_.reject;
            return false;
        } catch (const std::exception &e) {
            ++stats_.bad_dds; ++stats_.reject;
            if (stats_.bad_dds<=8)
                std::fprintf(stderr,"[native-hd] reject key=%s layer=%s: %s\n",source.key.c_str(),override_layer_name(source.layer),e.what());
            return true;
        }
    }
    const auto n = intake.bytes;
    const auto used_through=worker_ && source.layer==OverrideLayer::user_hd ?
        (frame_requested_ ? frame_clock_ : previous_frame_clock_) : ~std::uint64_t{};
    if (n > budget_) {
        ++stats_.over_budget; ++stats_.reject;
        if (stats_.over_budget<=8)
            std::fprintf(stderr,"[native-hd] budget refusal key=%s bytes=%zu budget=%zu\n",source.key.c_str(),n,budget_);
        return true;
    }
    std::shared_ptr<Payload> payload;
    if (intake.image) payload=matching_payload(payloads_,intake.image->blocks,intake.digest);
    if (!intake.image || (!payload && !can_fit(n,used_through))) {
        entry.waiting_for_bytes=n;
        entry.waiting_payload_revision=payload_revision_;
        ++stats_.cache_pressure; ++stats_.reject;
        return true;
    }
    const bool fresh=!payload;
    try {
        if (fresh) payload=create_payload(payloads_,intake.image->blocks,intake.digest);
        else payload->reserve_user();
    } catch (const std::bad_alloc &) {
        ++stats_.cache_pressure; ++stats_.reject;
        return false;
    }
    // Publish only a fully validated image. The worker cannot evict anything,
    // and arrivals cannot displace the source frame's visible working set
    // merely because its payload has already been copied into a GPU arena.
    auto *next=oldest_;
    while (fresh && stats_.cachebytes-locale_extra_ > budget_-n) {
        // can_fit already proved this prefix sufficient. Visit each pinned
        // group only once even when one large DDS displaces many small ones.
        while (next && !next->evictable()) next=next->newer;
        require(next && next->used<=used_through,"HD cache ownership changed during admission");
        const auto victim=next->users.back()->payload;
        next=victim->newer;
        unlink(*victim);
        const auto [first,last]=payloads_.equal_range(victim->digest);
        const auto index=std::find_if(first,last,[&](const auto &node){return node.second.lock()==victim;});
        require(index!=last,"HD payload index lost a resident group");
        payloads_.erase(index);
        stats_.cachebytes-=victim->blocks.size()*4;
        while (!victim->users.empty()) {
            const auto it=cache_.find(*victim->users.back()->key);
            cache_.erase(it);
            ++stats_.evict;
        }
        ++payload_revision_;
    }
    if (fresh) { stats_.cachebytes+=n; ++payload_revision_; }
    attach_payload(entry,std::move(payload),std::move(intake.image));
    ++stats_.load;
    if (stats_.load<=16)
        std::fprintf(stderr,"[native-hd] load key=%s size=%ux%u format=%s layer=%s\n",source.key.c_str(),entry.image->width,entry.image->height,
                     dds::format_info(entry.image->format).name,
                     override_layer_name(source.layer));
    return true;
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
    const auto count=stream::palette_entries(psm);
    if ((!count && psm!=0 && psm!=1 && psm!=2 && psm!=10) ||
        (count && cpsm!=0 && cpsm!=1 && cpsm!=2 && cpsm!=10))
        return fail(SnapshotStatus::unsupported_format);
    const auto tw=std::uint32_t((r.tex0>>26)&15),th=std::uint32_t((r.tex0>>30)&15);
    if (tw>10 || th>10) return fail(SnapshotStatus::invalid_dimensions);
    if (!native_shape(r,texture)) return fail(SnapshotStatus::unknown_texel);
    if (count && (!texture.palette || texture.palette_first>512u-count)) return fail(SnapshotStatus::invalid_palette);
    const auto source_width=1u<<tw,source_height=1u<<th;
    if (required && (!required->width || !required->height ||
        required->x>=source_width || required->y>=source_height ||
        required->width>source_width-required->x || required->height>source_height-required->y))
        return fail(SnapshotStatus::invalid_region);
    const auto ta0=texture.texa&255u,ta1=(texture.texa>>8)&255u;
    const auto expand16=[&](std::uint32_t value) {
        const auto alpha=(value&0x8000u) ? ta1 : texture.aem && !(value&0x7fffu) ? 0u : ta0;
        return ((value&31u)<<3)|(((value>>5)&31u)<<11)|(((value>>10)&31u)<<19)|(alpha<<24);
    };
    try {
        bool refused=false;
        const auto replacement=lookup_native_selected(r,texture,nullptr,&refused);
        if (!replacement && refused) return fail(SnapshotStatus::replacement_unavailable);
        TextureRect rect=required?*required:TextureRect{0,0,source_width,source_height};
        TextureRect pixels{};
        if (replacement) {
            const auto region=stream::source_region(r.tex0,r.clamp);
            rect={region.x,region.y,region.width?region.width:source_width,
                  region.height?region.height:source_height};
            if (rect.x>1023 || rect.y>1023 || rect.width>1024 || rect.height>1024 ||
                rect.x+rect.width>1024 || rect.y+rect.height>1024)
                return fail(SnapshotStatus::invalid_region);
            pixels={0,0,replacement->width,replacement->height};
            if (required) {
                if (required->x<rect.x || required->y<rect.y ||
                    std::uint64_t(required->x)+required->width>std::uint64_t(rect.x)+rect.width ||
                    std::uint64_t(required->y)+required->height>std::uint64_t(rect.y)+rect.height)
                    return fail(SnapshotStatus::invalid_region);
                const auto x=snapshot_axis(required->x,required->width,rect.x,rect.width,replacement->width);
                const auto y=snapshot_axis(required->y,required->height,rect.y,rect.height,replacement->height);
                rect={x.source,y.source,x.extent,y.extent};
                pixels={x.pixel,y.pixel,x.count,y.count};
            }
        }
        const auto used=required?*required:rect;
        const auto width=replacement?pixels.width:rect.width;
        const auto height=replacement?pixels.height:rect.height;
        if (!width || !height || width>4096 || height>4096 ||
            std::uint64_t(width)*height>snapshot_pixel_limit)
            return fail(SnapshotStatus::invalid_dimensions);
        const auto &image=*texture.images[0];
        if (used.x>=image.width || used.y>=image.height ||
            used.width>image.width-used.x || used.height>image.height-used.y)
            return fail(SnapshotStatus::invalid_region);
        auto result=std::make_shared<TextureSnapshot>();
        result->width=width;result->height=height;
        result->source_width=source_width;result->source_height=source_height;result->source_rect=rect;
        result->pixels.reserve(std::size_t(width)*height);
        // The image is complete and immutable. Only selected indexed texels
        // need to prove palette validity; no mutable shadow is consulted,
        // including when a DDS replacement is already resident.
        if (!replacement || count) {
            for (unsigned y=0;y<used.height;++y) for (unsigned x=0;x<used.width;++x) {
                auto value=image.sample(std::size_t(used.y+y)*image.width+used.x+x);
                if (count) {
                    const auto index=texture.palette_first+(value&(count-1));
                    if (!texture.palette->valid[index]) return fail(SnapshotStatus::unknown_palette);
                    value=texture.palette->entries[index];
                    if (cpsm==2 || cpsm==10) value=expand16(value);
                } else if (psm==1) {
                    const auto alpha=texture.aem && !(value&0xffffffu) ? 0u : ta0;
                    value=(value&0xffffffu)|(alpha<<24);
                } else if (psm==2 || psm==10) value=expand16(value);
                if (!replacement) result->pixels.push_back(value);
            }
        }
        if (replacement) {
            result->source=replacement->source;result->art_profile=replacement->art_profile;
            if (width == 1 && height == 1) {
                result->pixels.push_back(decode_texel(*replacement, pixels.x, pixels.y));
            } else {
                result->pixels.resize(std::size_t(width) * height);
                dds::decode_region({replacement->width, replacement->height, replacement->format, replacement->blocks},
                                   pixels.x, pixels.y, width, height, result->pixels);
            }
        }
        if (status) *status=SnapshotStatus::ready;
        return result;
    } catch (const std::bad_alloc &) { return fail(SnapshotStatus::allocation_failure); }
}
bool Consumer::can_fit(std::size_t bytes,std::uint64_t used_through) const {
    if (bytes>budget_) return false;
    const auto accounted=stats_.cachebytes-locale_extra_;
    const auto allowed=budget_-bytes;
    if (accounted<=allowed) return true;
    auto needed=accounted-allowed;
    for (auto *payload=oldest_;payload && payload->used<=used_through;payload=payload->newer) {
        if (payload->evictable()) {
            const auto reclaimed=payload->blocks.size()*4;
            if (reclaimed>=needed) return true;
            needed-=reclaimed;
        }
    }
    return false;
}
void Consumer::report() const {
    if (!enabled_) return;
    const auto &s=stats_;
    std::fprintf(stderr,"[native-hd] lookup=%llu hit=%llu load=%llu draw=%llu reject=%llu cachebytes=%zu incoherent=%llu unsupported=%llu bad_dds=%llu evict=%llu cache_pressure=%llu over_budget=%llu dds_read_bytes=%llu streamed=%llu queue_full=%llu pixel_digest_scans=%llu source_shape_filtered=%llu source_observations=%llu source_acquisitions=%llu\n",
        (unsigned long long)s.lookup,(unsigned long long)s.hit,(unsigned long long)s.load,(unsigned long long)s.draw,(unsigned long long)s.reject,s.cachebytes,
        (unsigned long long)s.incoherent,(unsigned long long)s.unsupported,(unsigned long long)s.bad_dds,(unsigned long long)s.evict,
        (unsigned long long)s.cache_pressure,(unsigned long long)s.over_budget,(unsigned long long)s.dds_read_bytes,
        (unsigned long long)s.streamed,(unsigned long long)s.queue_full,(unsigned long long)s.pixel_digest_scans,
        (unsigned long long)s.source_shape_filtered,
        (unsigned long long)s.source_observations,(unsigned long long)s.source_acquisitions);
}
} // namespace at1::hd
