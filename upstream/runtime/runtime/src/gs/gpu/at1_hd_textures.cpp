#include "at1_hd_textures.hpp"
#include "at1_dds.hpp"
#include "at1_dds_file.hpp"
#include "at1_resource_selection.hpp"
#include "at1_model_sha256.hpp"
#include <fstream>
#include "replacement_stream.hpp"
#include "pcsx2_replacement_key.hpp"
#include "native_image_binding.hpp"
#define XXH_INLINE_ALL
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
using ps2::gs::gpu::replacement::Region;
namespace stream = ps2::gs::gpu::replacement;
void require(bool yes, const char *what) { if (!yes) throw std::runtime_error(what); }
// The source-resource adapter also reads bounded TIM2 words. Keep that reader
// local; DDS codec detail is not the source-identity interface.
std::uint32_t u32(std::span<const std::uint8_t> b,std::size_t p) {
    require(p + 4 <= b.size(),"truncated DDS");
    return b[p] | (std::uint32_t(b[p+1])<<8) | (std::uint32_t(b[p+2])<<16) | (std::uint32_t(b[p+3])<<24);
}
// upload() validates the complete bit range first. Read only its enclosing
// bytes (at most five for an unaligned 32-bit pixel), never a padded word past
// the final payload byte. CT24 strips need three byte loads, not 24 bit loads.
std::uint32_t upload_value(std::span<const std::uint8_t> bytes, std::uint64_t bit, unsigned bpp) {
    const auto offset = std::size_t(bit / 8);
    const auto shift = unsigned(bit % 8);
    const auto count = (shift + bpp + 7) / 8;
    std::uint64_t packed = 0;
    for (unsigned byte = 0; byte < count; ++byte)
        packed |= std::uint64_t(bytes[offset + byte]) << (byte * 8);
    return std::uint32_t(packed >> shift) & (~0u >> (32 - bpp));
}
bool known_transfer_psm(std::uint32_t psm) {
    switch (psm) {
    case 0: case 1: case 2: case 10: case 0x13: case 0x14: case 0x1b:
    case 0x24: case 0x2c: case 0x30: case 0x31: case 0x32: case 0x3a: return true;
    default: return false;
    }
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
    const auto hash=at1::model_resource::detail::sha256({reinterpret_cast<const std::uint8_t*>(image.blocks.data()),image.blocks.size()*4});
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
        std::unordered_map<std::string,std::filesystem::path> lane;
        std::size_t files=0;
        for (const auto &e:std::filesystem::recursive_directory_iterator(p)) {
            require(++files<=100000 && !e.is_symlink(),"replacement root too large or contains symlinks");
            if (!e.is_regular_file()) continue;
            const auto n=e.path().filename().u8string();
            const auto [key,bits]=normalize_dds_name(std::string(n.begin(),n.end()));
            // Non-DDS provenance files are not replacements. No wildcard/TBP/name aliases.
            if (key.empty()) continue;
            require(lane.emplace(key,e.path()).second,"duplicate normalized replacement key within root");
            if (key.starts_with("asset-")) source_keys=true;
            else compatible_keys[bits & (signature_count-1)]=true;
        }
        require(!lane.empty(),layer==OverrideLayer::localization ? "PS2_AT1_TEXTURE_LOCALE_ROOT contains no supported DDS names" :
                             layer==OverrideLayer::native_fix ? "PS2_AT1_TEXTURE_FIXES_ROOT contains no supported DDS names" :
                                                                "PS2_NATIVE_TEXTURES contains no supported DDS names");
        for (const auto &[key,path]:lane) combined.insert_or_assign(key,OverrideSource{path,layer,key});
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
    std::uint64_t read_bytes = 0;

    template<class Admit>
    static Intake read(const OverrideSource &source, const Admit &admit) {
        return read_with(source, [&](dds::File &input) {
            return admit(input.layout().bytes) ? read_blocks(input) : BlockPayload{};
        });
    }
    static BlockPayload read_blocks(dds::File &input) {
        std::vector<std::uint32_t> words(input.layout().bytes / 4);
        input.read_base(words);
        return BlockPayload(std::move(words));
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
    static Intake read_with(const OverrideSource &source, const Load &load) {
        Intake result;
        try {
            dds::File input(source.path, result.read_bytes);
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
bool Consumer::Payload::evictable(std::uint64_t used_through) const {
    return !users.empty() && std::all_of(users.begin(),users.end(),[&](const Cached *entry) {
        return entry->image && !entry->startup_resident && entry->image.use_count()==1 &&
               entry->used<=used_through;
    });
}
std::uint64_t Consumer::Payload::last_used() const {
    std::uint64_t result=0;
    for (const auto *entry:users) result=std::max(result,entry->used);
    return result;
}
std::shared_ptr<Consumer::Payload> Consumer::matching_payload(const PayloadIndex &payloads, const BlockPayload &blocks,
                                                            std::uint64_t digest) {
    const auto [first,last]=payloads.equal_range(digest);
    for (auto it=first;it!=last;++it)
        if (auto payload=it->second.lock(); payload && payload->blocks==blocks) return payload;
    return {};
}
std::shared_ptr<Consumer::Payload> Consumer::retain_payload(PayloadIndex &payloads, const BlockPayload &blocks,
                                                          std::uint64_t digest) {
    if (auto payload=matching_payload(payloads,blocks,digest)) return payload;
    auto payload=std::make_shared<Payload>();
    payload->blocks=blocks;
    // Reserve the first membership before publication. A failed allocation
    // must not leave an expired weak node in the index between admissions.
    payload->reserve_user();
    payloads.emplace(digest,payload);
    return payload;
}
void Consumer::attach_payload(Cached &entry, std::shared_ptr<Payload> payload, std::shared_ptr<Image> image) {
    // Callers reserve membership before any eviction or byte accounting.
    payload->users.push_back(&entry);
    image->blocks=payload->blocks;
    entry.payload=std::move(payload);
    entry.image=std::move(image);
}

// The worker receives resolved file identities only. The render owner alone
// touches VRAM evidence, the replacement cache, and frame batch data.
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

Consumer::Consumer(Locate locate) : Consumer(std::move(locate), default_budget, 96u << 20) {}
Consumer::Consumer(Locate locate, std::size_t budget, std::size_t locale_cap)
    : locate_(std::move(locate)), budget_(budget), locale_cap_(std::min<std::size_t>(locale_cap, 96u << 20)) {}
Consumer::~Consumer() = default;

void Consumer::configure(const std::string &root, const std::string &locale_root,
                         const std::string &native_fixes_root, UserHdLoading user_hd_loading) {
    worker_.reset();
    enabled_=false; ++generation_; overrides_={}; cache_.clear(); payloads_.clear(); ++payload_revision_;
    memo_.clear(); native_memo_.clear(); stats_={}; locale_extra_=0;
    previous_frame_clock_=frame_clock_=clock_;
    frame_requested_=false;
    // Changing an art selection does not write GS memory. Keep original HUD
    // evidence across pack changes; retain the existing no-HUD reset contract.
    if (!original_tracking_) clear_tracking();
    sources_.clear(); matches_.clear();
    overrides_.configure(root,locale_root,native_fixes_root);
    enabled_=overrides_.indexed()!=0;
    if (enabled_ || source_catalog_ || original_tracking_) ensure_tracking();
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
    const auto cap = std::max(shared, locale_cap_);
    constexpr std::size_t file_limit = 512;
    if (count > file_limit || !cap) {
        std::fprintf(stderr,"[native-hd-locale] startup set exceeds file/byte budget; using demand intake\n");
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    decltype(cache_) staged;
    PayloadIndex payloads;
    std::size_t bytes = 0;
    std::uint64_t reads = 0;
    try {
        for (const auto *source : overrides_.localization_sources()) {
            auto intake = Intake::read_with(*source, [&](dds::File &input) -> BlockPayload {
                const auto n = input.layout().bytes;
                return n<=cap-bytes ? Intake::read_blocks(input) : Intake::share_blocks(input,payloads);
            });
            reads += intake.read_bytes;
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
            auto payload=retain_payload(payloads,blocks,XXH3_64bits(blocks.data(),blocks.size()*4));
            payload->reserve_user();
            if (payload->users.empty()) bytes+=intake.bytes;
            attach_payload(cached,std::move(payload),std::move(intake.image));
            cached.startup_resident = true;
        }
    } catch (const std::bad_alloc &) {
        stats_.dds_read_bytes += reads;
        std::fprintf(stderr,"[native-hd-locale] startup allocation refused; using demand intake\n");
        return;
    }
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

void Consumer::publish_ready() {
    if (!worker_) return;
    constexpr std::size_t frame_budget = 4u << 20;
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
        else if (entry.image)
            ++stats_.streamed;
        remaining -= std::min(remaining, bytes);
    }
    if (frame_requested_) {
        previous_frame_clock_=frame_clock_;
        frame_clock_=clock_;
        frame_requested_=false;
    }
}
void Consumer::reset() {
    if (!enabled_ && !source_catalog_ && !original_tracking_) { clear_tracking(); return; }
    if (!ensure_tracking()) return;
    std::fill(memory_.begin(),memory_.end(),0u);
    std::fill(valid_.begin(),valid_.end(),0u);
    std::fill(palettes_.begin(),palettes_.end(),Palette{});
    ++palette_lifetime_;
    known_words_.fill(0); known_bits_.fill(0); matches_.clear();
    advance_revision(); memo_.clear(); sources_.clear(); page_revisions_={};
}
void Consumer::clear_tracking() {
    std::vector<std::uint32_t>().swap(memory_);
    std::vector<std::uint32_t>().swap(valid_);
    std::vector<Palette>().swap(palettes_);
    ++palette_lifetime_;
    known_words_.fill(0); known_bits_.fill(0); page_revisions_={};
    advance_revision(); memo_.clear(); sources_.clear(); matches_.clear();
}
bool Consumer::ensure_tracking() {
    if (tracking()) return true;
    try {
        // A failed optional allocation must not publish a partial shadow.
        std::vector<std::uint32_t> memory(memory_words), valid(memory_words);
        std::vector<Palette> palettes(slots);
        memory_.swap(memory); valid_.swap(valid); palettes_.swap(palettes);
        ++palette_lifetime_;
        known_words_.fill(0); known_bits_.fill(0); page_revisions_={};
        advance_revision(); memo_.clear(); sources_.clear(); matches_.clear();
        return true;
    } catch (const std::bad_alloc &) { return false; }
}
void Consumer::enable_original_tracking(bool enabled) {
    original_tracking_=enabled;
    if (original_tracking_) ensure_tracking();
    else if (!enabled_ && !source_catalog_) clear_tracking();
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
}
void Consumer::bind_sources(std::shared_ptr<const at1::resources::SourceCatalog> catalog) {
    if (source_catalog_==catalog) return;
    ++source_binding_;
    source_shapes_.clear();
    source_catalog_=std::move(catalog); matches_.clear(); native_memo_.clear();
    if (!source_catalog_ && !enabled_ && !original_tracking_) clear_tracking();
    else ensure_tracking();
    if (!source_catalog_) return;
    try {
        for (const auto &asset:source_catalog_->assets) {
            const auto b=std::span<const std::uint8_t>(asset.tim2);
            if (asset.asset_id.empty() || b.size()<16 || std::memcmp(b.data(),"TIM2",4) ||
                (b[4]!=3 && b[4]!=4) || b[5]>1) continue;
            const auto short_at=[&](std::size_t p) { return std::uint32_t(b[p])|(std::uint32_t(b[p+1])<<8); };
            const std::size_t at=b[5]?128u:16u;
            if (short_at(6)!=1 || at>b.size() || b.size()-at<48) continue;
            const auto total=u32(b,at), clut=u32(b,at+4), image=u32(b,at+8);
            const auto header=short_at(at+12), colors=short_at(at+14);
            if (header<48 || total>b.size()-at || total!=std::uint64_t(header)+image+clut) continue;
            const auto tex0=std::uint64_t(u32(b,at+24))|(std::uint64_t(u32(b,at+28))<<32);
            const unsigned original=(tex0>>20)&63, psm=tim2_psm_class(original);
            const unsigned tw=(tex0>>26)&15, th=(tex0>>30)&15;
            // Indexed source assets must be canonical T4/T8, irrespective of
            // the request's native lanes. CT16(S) keeps its existing alias.
            if ((psm!=0 && psm!=1 && psm!=2 && psm!=0x13 && psm!=0x14) ||
                ((psm==0x13 || psm==0x14) && original!=psm) || tw>10 || th>10) continue;
            const unsigned width=1u<<tw,height=1u<<th;
            const unsigned bits=psm==0x14?4u:psm==0x13?8u:psm==2?16u:psm==1?24u:32u;
            const unsigned count=psm==0x14?16u:psm==0x13?256u:0u;
            if (b[at+16]!=0 || b[at+17]!=1 || b[at+19]!=(psm==0x14?4u:psm==0x13?5u:psm==2?1u:psm==1?2u:3u) ||
                short_at(at+20)!=width || short_at(at+22)!=height ||
                !image || image!=std::uint64_t(width)*height*bits/8 ||
                (count ? b[at+18]!=3 || colors!=count || clut!=count*4 || ((tex0>>51)&0x3ff)!=0 :
                         clut!=0 || colors!=0)) continue;
            const auto pixels=b.subspan(at+header,image);
            const auto probe=tim2_probe(width*height,
                [&](unsigned pixel){ return tim2_pixel(pixels,pixel,bits); });
            source_shapes_[tim2_shape(psm,tw,th)][probe].push_back(
                {&asset,pixels,b.subspan(at+header+image,clut)});
        }
    } catch (const std::bad_alloc &) {
        // A partial index cannot certify uniqueness. Leave the optional
        // source-identity result unresolved without changing any draw.
        source_shapes_.clear();
    }
}
void Consumer::advance_revision() {
    // Preserve the other consumers' revision behavior. A fringe observation
    // may never compare stamps after numeric revision reuse.
    if (++revision_ == 0) shadow_revision_exhausted_ = true;
}
void Consumer::touch_page(std::uint32_t page, std::uint32_t changed_bits) {
    auto &p=page_revisions_[page];
    if (changed_bits&0x00ffffffu) p[0]=revision_+1;
    if (changed_bits&0x0f000000u) p[1]=revision_+1;
    if (changed_bits&0xf0000000u) p[2]=revision_+1;
}
std::uint64_t Consumer::source_revision(std::uint32_t page, std::uint32_t mask) const {
    const auto &p=page_revisions_[page];
    return std::max({(mask&0x00ffffffu)?p[0]:0, (mask&0x0f000000u)?p[1]:0, (mask&0xf0000000u)?p[2]:0});
}
std::uint32_t Consumer::read(Location l, bool &ok) const {
    l.word&=memory_words-1;
    ok=ok && ((valid_[l.word]>>l.shift)&l.mask)==l.mask;
    return (memory_[l.word]>>l.shift)&l.mask;
}
namespace {
constexpr std::uint32_t fringe_index_mask = 0x0f000000u;
}
std::uint64_t Consumer::fringe_shadow_stamp(const FringeShadowObservation &o) const {
    std::uint64_t stamp=0;
    for (std::uint32_t i=0;i<o.index_pages_.size();++i) {
        auto pages=o.index_pages_[i]|o.clut_pages_[i];
        while (pages) {
            const auto bit=std::countr_zero(pages);
            const auto mask=((o.clut_pages_[i]>>bit)&1u)?~0u:fringe_index_mask;
            stamp=std::max(stamp,source_revision(i*64+bit,mask));
            pages&=pages-1;
        }
    }
    return stamp;
}
std::optional<Consumer::FringeShadowObservation> Consumer::observe_fringe_shadow(std::uint64_t tex0, TextureRect r) const {
    const auto bp=std::uint32_t(tex0)&0x3fffu, bw=std::uint32_t(tex0>>14)&63u;
    const auto tw=std::uint32_t(tex0>>26)&15u, th=std::uint32_t(tex0>>30)&15u;
    // CLD neither supplies bytes nor changes the source layout. Ignore it
    // for this format check, but bind the exact raw TEX0 to the observation.
    if (!tracking() || shadow_revision_exhausted_ || ((tex0>>20)&63u)!=0x24u ||
        ((tex0>>51)&0x3ffu) || !bw || tw>10 || th>10) return std::nullopt;
    const auto width=1u<<tw, height=1u<<th;
    if (width>bw*64u || r.x>=width || r.y>=height || !r.width || !r.height ||
        r.width>width-r.x || r.height>height-r.y || r.width*r.height>fringe_shadow_texel_limit) return std::nullopt;

    FringeShadowObservation o(this,tex0,r);
    const auto remember_page=[](FringeShadowObservation::Pages &pages, std::uint32_t word) {
        const auto p=word/page_words;
        pages[p/64]|=std::uint64_t{1}<<(p%64);
    };
    const auto cbp=std::uint32_t(tex0>>37)&0x3fffu;
    for (std::uint32_t i=0;i<o.palette_.size();++i) {
        const auto l=locate_(0,cbp,1,i&7u,i>>3);
        if (l.shift!=0 || l.mask!=~0u || l.word>=memory_words) return std::nullopt;
        bool known=true;
        const auto rgba=read(l,known);
        if (!known) return std::nullopt;
        o.palette_[i]=rgba;
        o.alpha_max_=std::max(o.alpha_max_,std::uint8_t(rgba>>24));
        remember_page(o.clut_pages_,l.word);
    }
    for (auto y=r.y;y<r.y+r.height;++y) for (auto x=r.x;x<r.x+r.width;++x) {
        const auto l=locate_(0x24,bp,bw,x,y);
        if (l.shift!=24 || l.mask!=15u || l.word>=memory_words ||
            (valid_[l.word]&fringe_index_mask)!=fringe_index_mask) return std::nullopt;
        remember_page(o.index_pages_,l.word);
    }
    o.stamp_=fringe_shadow_stamp(o);
    return o;
}
bool Consumer::fringe_shadow_unchanged(const FringeShadowObservation &o, std::uint64_t tex0, TextureRect r) const {
    // Reset clears every page stamp. Re-establishing known bits receives
    // newer globally increasing stamps, even if the bytes match again.
    return tracking() && !shadow_revision_exhausted_ && o.owner_==this &&
           o.tex0_==tex0 && o.rect_==r && o.stamp_!=0 && fringe_shadow_stamp(o)==o.stamp_;
}
void Consumer::upload(const std::uint32_t *r, std::span<const std::uint8_t> bytes) {
    if (!tracking() || !r[5]) return;
    // Unknown GS interpretations cannot establish asset evidence. Keep the real
    // transfer untouched; only abandon this optional shadow.
    if (!known_transfer_psm(r[2])) {
        invalidate(0,std::uint64_t(memory_words)*4); return;
    }
    const auto bpp=r[10]&255u;
    require(bpp && bpp<=32 && std::uint64_t(r[9])+std::uint64_t(r[7])*bpp<=bytes.size()*8,"HD upload input bounds");
    if (!r[7]) return;
    bool changed=false;
    const auto upload_rows=[&](auto value_at) {
        for (std::uint32_t i=0;i<r[7];) {
            const auto p=r[6]+i, column=p%r[5], y=(r[4]+p/r[5])&2047u;
            // The original cursor is uint32_t. A packet crossing its wrap
            // starts again at row/column zero, even at an odd stride.
            const auto count=std::min<std::uint64_t>(std::min(r[7]-i,r[5]-column),(1ull<<32)-p);
            const auto end=i+std::uint32_t(count);
            auto x=r[3]+column;
            for (;i<end;++i,++x) {
                const auto value=value_at(i);
                auto l=locate_(r[2],r[0],r[1],x&2047u,y);
                l.word&=memory_words-1;
                const auto mask=l.mask<<l.shift, v=(value&l.mask)<<l.shift;
                const auto old=memory_[l.word], valid=valid_[l.word];
                const auto delta=((old^v)|~valid)&mask;
                if (!delta) continue; // known identical lanes need neither stores nor stamps
                const auto page=l.word/page_words;
                touch_page(page,delta);
                if (!valid) ++known_words_[page];
                known_bits_[page]|=mask;
                memory_[l.word]=(old&~mask)|v; valid_[l.word]=valid|mask;
                changed=true;
            }
        }
    };
    // Dispatch once per packet. The normal byte-aligned transfers don't need
    // the variable-width, up-to-five-byte unpacker in every texel.
    if ((r[9]&7u)==0) {
        const auto *data=bytes.data()+r[9]/8;
        switch (bpp) {
        case 8: upload_rows([&](std::size_t i){ return data[i]; }); break;
        case 16: upload_rows([&](std::size_t i){ std::uint16_t v; std::memcpy(&v,data+2*i,2); return v; }); break;
        case 24: upload_rows([&](std::size_t i){
            const auto *p=data+3*i; // no fourth-byte read at the exact packet tail
            return p[0] | (std::uint32_t(p[1])<<8) | (std::uint32_t(p[2])<<16);
        }); break;
        case 32: upload_rows([&](std::size_t i){ std::uint32_t v; std::memcpy(&v,data+4*i,4); return v; }); break;
        default: upload_rows([&](auto i){ return upload_value(bytes,std::uint64_t(r[9])+std::uint64_t(i)*bpp,bpp); }); break;
        }
    } else {
        upload_rows([&](auto i){ return upload_value(bytes,std::uint64_t(r[9])+std::uint64_t(i)*bpp,bpp); });
    }
    if (changed) advance_revision();
}
void Consumer::invalidate(std::uint64_t lo, std::uint64_t hi, std::uint32_t mask) {
    if (!tracking() || hi<=lo || !mask) return;
    // Ranges conservatively cover words/pages; only possibly written bitplanes
    // lose validity. Skip already-unknown pages and keep full-word clears fast.
    // Divide before rounding so hi==UINT64_MAX cannot overflow into an empty range.
    const auto first=lo/4, end=hi/4+(hi%4!=0);
    auto left=std::min<std::uint64_t>(end-first,memory_words);
    auto at=std::uint32_t(first&(memory_words-1));
    bool changed=false;
    while (left) {
        const auto offset=at%page_words;
        const auto count=std::uint32_t(std::min<std::uint64_t>(left,page_words-offset));
        auto &known=known_words_[at/page_words];
        auto &bits=known_bits_[at/page_words];
        if (known && (bits&mask)) {
            if (mask==~0u && !offset && count==page_words) {
                std::fill_n(valid_.begin()+at,page_words,0u);
                touch_page(at/page_words,~0u);
                known=0; bits=0; changed=true;
            } else {
                std::uint32_t remaining=0;
                for (auto w=at;w<at+count;++w) {
                    if (const auto removed=valid_[w]&mask) {
                        touch_page(at/page_words,removed);
                        valid_[w]&=~mask;
                        if (!valid_[w]) --known;
                        changed=true;
                    }
                    remaining|=valid_[w];
                }
                if (!offset && count==page_words) bits=remaining;
                else if (!known) bits=0; // otherwise retain a safe overestimate
            }
        }
        left-=count; at=(at+count)&(memory_words-1);
    }
    if (changed) advance_revision();
}
void Consumer::local_copy(const std::uint32_t *from, const std::uint32_t *to) {
    if (!tracking() || !from[5] || !from[6]) return;
    if (!known_transfer_psm(from[2]) || !known_transfer_psm(to[2])) {
        invalidate(0,std::uint64_t(memory_words)*4); return;
    }
    // The native scratch buffer holds 2 Mi logical words (copy + two fields).
    // Read the whole source snapshot first, including overlap and TRXPOS DIR.
    const auto count=std::min<std::uint64_t>(std::uint64_t(from[5])*from[6],2u<<20);
    struct Pixel { std::uint32_t value; bool valid; };
    std::vector<Pixel> pixels(static_cast<std::size_t>(count));
    for (std::size_t i=0;i<count;++i) {
        bool ok=true; const auto l=locate_(from[2],from[0],from[1],(from[3]+unsigned(i%from[5]))&2047u,(from[4]+unsigned(i/from[5]))&2047u);
        pixels[i]={read(l,ok),ok};
    }
    bool changed=false;
    for (std::uint64_t i=0;i<std::uint64_t(to[5])*to[6];++i) {
        const auto x=unsigned(i%to[5]), y=unsigned(i/to[5]);
        const auto sx=(to[7]&1u)?to[5]-1-x:x, sy=(to[7]&2u)?to[6]-1-y:y;
        const auto at=std::uint64_t(sy)*to[5]+sx;
        if (at>=count) continue; // native copy_write also skips outside scratch
        const auto p=pixels[std::size_t(at)];
        auto l=locate_(to[2],to[0],to[1],(to[3]+x)&2047u,(to[4]+y)&2047u); l.word&=memory_words-1;
        const auto mask=l.mask<<l.shift,v=(p.value&l.mask)<<l.shift,valid=p.valid?mask:0u;
        const auto delta=((memory_[l.word]^v)|(valid_[l.word]^valid))&mask;
        if (delta) { touch_page(l.word/page_words,delta); changed=true; }
        const auto next_valid=(valid_[l.word]&~mask)|valid;
        auto &known=known_words_[l.word/page_words];
        if (!valid_[l.word] && next_valid) ++known;
        else if (valid_[l.word] && !next_valid) --known;
        auto &bits=known_bits_[l.word/page_words];
        if (!known) bits=0;
        else bits|=next_valid;
        memory_[l.word]=(memory_[l.word]&~mask)|v; valid_[l.word]=next_valid;
    }
    if (changed) advance_revision();
}
void Consumer::palette_load(const std::uint32_t *r) {
    if (!tracking()) return;
    if (r[3]!=0 && r[3]!=1 && r[3]!=2 && r[3]!=10) {
        auto &destination=palettes_[r[1]%slots];
        destination={};
        destination.revision=revision_+1;
        advance_revision(); return;
    }
    auto next=palettes_[r[0]%slots];
    const auto count=r[6]?256u:16u, start=r[4]?(r[5]*16u)&511u:r[6]?0u:(r[5]&15u)*16u;
    for (unsigned k=0;k<count;++k) {
        auto x=k&7u,y=k>>3;
        if (r[4]) x=r[8]*16+k,y=r[9];
        else if (r[6]) { const auto j=(k&~24u)|((k&8u)<<1)|((k&16u)>>1); x=j&15; y=j>>4; }
        const auto l=locate_(r[3],r[2],r[4]?r[7]:1u,x,y); bool ok=true;
        const auto j=(start+k)&511u; next.value[j]=read(l,ok); next.valid[j]=ok?1u:0u;
    }
    auto &destination=palettes_[r[1]%slots];
    // Inherited entries are part of the latched palette as well. Loading
    // identical values/validity must not invalidate an unchanged asset proof.
    next.revision=(next.value==destination.value && next.valid==destination.valid)
        ? destination.revision : revision_+1;
    destination=next; advance_revision();
}
std::size_t Consumer::RequestHash::operator()(const Request &r) const noexcept {
    // Hash named fields only: Request has padding, which is not part of its
    // identity. Equality still compares every field after a hash collision.
    const std::array<std::uint64_t,4> fields{
        r.tex0,r.texa,r.clamp,std::uint64_t(r.slot)|(std::uint64_t(r.mipmapped)<<32)};
    return static_cast<std::size_t>(XXH3_64bits(fields.data(),sizeof(fields)));
}
std::size_t Consumer::SourceHash::operator()(const SourceKey &s) const noexcept {
    const std::array<std::uint64_t,3> fields{s.layout,
        std::uint64_t(s.x)|(std::uint64_t(s.y)<<32),
        std::uint64_t(s.width)|(std::uint64_t(s.height)<<32)};
    return static_cast<std::size_t>(XXH3_64bits(fields.data(),sizeof(fields)));
}
std::size_t Consumer::NativeHash::operator()(const NativeKey &key) const noexcept {
    return static_cast<std::size_t>(XXH3_64bits(key.data(),sizeof(key)));
}
std::size_t Consumer::NativeHash::operator()(const NativeSourceKey &key) const noexcept {
    return static_cast<std::size_t>(XXH3_64bits(key.data(),sizeof(key)));
}
std::string Consumer::hash(const Request &r) {
    const auto psm=std::uint32_t((r.tex0>>20)&63), tw=std::uint32_t((r.tex0>>26)&15), th=std::uint32_t((r.tex0>>30)&15);
    const auto count=stream::palette_entries(psm), cpsm=std::uint32_t((r.tex0>>51)&15);
    if ((!count && psm!=0) || tw>10 || th>10 || r.mipmapped ||
        (count && cpsm!=0 && cpsm!=1 && cpsm!=2 && cpsm!=10)) { ++stats_.unsupported; return {}; }
    const auto region=stream::source_region(r.tex0,r.clamp);
    const auto bp=std::uint32_t(r.tex0&16383), bw=std::uint32_t((r.tex0>>14)&63);
    // Only physical layout and the CURRENT source region own this digest.
    // Bind actual stream callback pages once, not an approximate page formula:
    // raw T4/T8 blocks consume all 64 words; CT32 regions use the pinned byte offset.
    const SourceKey source_desc{r.tex0&((1ull<<34)-1),
        region.x,region.y,region.width,region.height};
    auto found=sources_.find(source_desc);
    if (found==sources_.end()) {
        if (sources_.size()>=2048) sources_.clear();
        found=sources_.emplace(source_desc,SourceMemo{}).first;
    }
    auto &source=found->second;
    const auto mask=psm==0x1b?0xff000000u:psm==0x24?0x0f000000u:psm==0x2c?0xf0000000u:~0u;
    bool reusable=!source.pages.empty();
    for (const auto &p:source.pages)
        if (p.revision!=source_revision(p.page,mask)) { reusable=false; break; }
    bool ok=true;
    if (!reusable) {
        const bool bind=source.pages.empty();
        std::array<bool,memory_words/page_words> used{};
        XXH3_state_t tex; XXH3_64bits_reset(&tex);
        // Unwind only this hash's callbacks on unknown bits. Neither publish a
        // prefix nor swallow unrelated locator exceptions. Failed hashes never
        // refresh dependency stamps or certify an old digest as current.
        struct IncoherentSource {};
        stream::Result res;
        try {
            const auto pixel=[&](auto x,auto y){
                const auto l=locate_(psm,bp,bw,x,y);
                if (bind) used[(l.word&(memory_words-1))/page_words]=true;
                const auto value=read(l,ok);
                if (!ok) throw IncoherentSource{};
                return value;
            };
            const auto block=[&](auto x,auto y){
                const auto block=locate_(psm,bp,bw,x,y).word&~63u;
                if (bind) used[block/page_words]=true;
                for (unsigned i=0;i<64;++i)
                    if (valid_[block+i]!=0xffffffffu) throw IncoherentSource{};
                return std::span<const std::uint8_t,256>(reinterpret_cast<const std::uint8_t *>(memory_.data()+block),256);
            };
            const auto update=[&](auto b){ XXH3_64bits_update(&tex,b.data(),b.size()); };
            res=count ? stream::stream_indexed_level(psm,tw,th,region,pixel,block,update) :
                        stream::stream_color32_level(tw,th,region,pixel,block,update);
        } catch (const IncoherentSource &) { ++stats_.incoherent; return {}; }
        if (res!=stream::Result::ok) { ++stats_.unsupported; return {}; }
        if (bind) {
            std::vector<SourcePage> pages;
            pages.reserve(std::count(used.begin(),used.end(),true));
            for (std::uint32_t page=0;page<used.size();++page)
                if (used[page]) pages.push_back({page,source_revision(page,mask)});
            source.pages=std::move(pages); // publish only a complete binding
        } else {
            for (auto &p:source.pages) p.revision=source_revision(p.page,mask);
        }
        source.digest=XXH3_64bits_digest(&tex);
    }
    const auto texture_hash=source.digest;
    if (!count) {
        return artonelico::hd::ReplacementKey::from_compatible_hashes(texture_hash,0,r.tex0,r.texa,region.width,region.height).lookup_name();
    }
    const auto &slot=palettes_[r.slot%slots];
    const auto start=count==256?0u:std::uint32_t((r.tex0>>56)&15)*16;
    const auto *valid=slot.valid.data()+start;
    if (std::find(valid,valid+count,0u)!=valid+count) { ++stats_.incoherent; return {}; }
    const auto *values=slot.value.data()+start;
    std::uint64_t palette_hash;
    // stream_palette serializes contiguous logical entries as little-endian
    // words (asserted for this TU). CT32/24 need no intermediate copies;
    // CT16(S) still applies the request's TEXA/AEM before hashing.
    if (cpsm==2 || cpsm==10) {
        const auto ta0=std::uint32_t(r.texa&255),ta1=std::uint32_t((r.texa>>32)&255);
        std::array<std::uint32_t,256> expanded;
        for (unsigned i=0;i<count;++i) {
            const auto v=values[i];
            const auto a=(v&0x8000)?ta1:((r.texa&0x8000) && !(v&0x7fff))?0:ta0;
            expanded[i]=((v&31)<<3)|(((v>>5)&31)<<11)|(((v>>10)&31)<<19)|(a<<24);
        }
        palette_hash=XXH3_64bits(expanded.data(),count*sizeof(std::uint32_t));
    } else palette_hash=XXH3_64bits(values,count*sizeof(std::uint32_t));
    return artonelico::hd::ReplacementKey::from_compatible_hashes(texture_hash,palette_hash,r.tex0,r.texa,region.width,region.height).lookup_name();
}
const std::string &Consumer::compatible_key(const Request &r) {
    auto found=memo_.find(r);
    if (found==memo_.end()) {
        // The bound limits insertions, not reuse: a full cache must keep an
        // existing hot descriptor until a genuinely new request needs space.
        if (memo_.size()>=2048) memo_.clear();
        found=memo_.emplace(r,Memo{}).first;
    }
    auto &m=found->second;
    if (m.revision!=revision_) { m.key=hash(r); m.revision=revision_; }
    return m.key;
}
namespace {
namespace owned_image = ps2::gs::gpu::hw::native_image;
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
        std::uint64_t(image->width)*image->height==image->samples.size();
}
}
std::string Consumer::native_hash(const Request &r,const owned_image::Texture &texture) {
    const auto psm=std::uint32_t((r.tex0>>20)&63),tw=std::uint32_t((r.tex0>>26)&15),th=std::uint32_t((r.tex0>>30)&15);
    const auto count=stream::palette_entries(psm),cpsm=texture.palette_format;
    if ((!count && psm!=0) || tw>10 || th>10 || r.mipmapped || texture.levels!=1 ||
        (count && cpsm!=0 && cpsm!=1 && cpsm!=2 && cpsm!=10)) { ++stats_.unsupported; return {}; }
    const auto &image=*texture.images[0];
    const auto region=stream::source_region(r.tex0,r.clamp);
    const NativeSourceKey source_key{image.id,image.revision,(r.tex0>>20)&0x3fffu,r.clamp};
    auto found=native_sources_.find(source_key);
    if (found==native_sources_.end() || !same_native_owner(found->second.image,texture.images[0])) {
        XXH3_state_t state; XXH3_64bits_reset(&state);
        std::array<std::uint32_t,64> words{};
        struct IncompleteImage {};
        const auto pixel=[&](unsigned x,unsigned y) {
            if (x>=image.width || y>=image.height) throw IncompleteImage{};
            return image.samples[std::size_t(y)*image.width+x];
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
                const auto at=locate_(psm,0,1,column,row);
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
        if (found==native_sources_.end() && native_sources_.size()>=2048) native_sources_.clear();
        found=native_sources_.insert_or_assign(source_key,
            NativeSourceMemo{texture.images[0],XXH3_64bits_digest(&state)}).first;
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
    return artonelico::hd::ReplacementKey::from_compatible_hashes(found->second.digest,palette_hash,
        r.tex0,texa,region.width,region.height).lookup_name();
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
    const auto pixel=[&](unsigned i) {return image.samples[std::size_t(i/width)*image.width+i%width];};
    const auto shortlist=bucket->second.find(tim2_probe(width*height,pixel));
    if (shortlist==bucket->second.end()) return {};
    const auto bits=count==16 ? 4u : count ? 8u : color16 ? 16u : psm==1 ? 24u : 32u;
    SourceMatch result;
    for (const auto &candidate:shortlist->second) {
        bool same=true;
        for (unsigned k=0;same && k<count;++k) {
            const auto logical=texture.palette_first+k;
            const auto stored=count==256 ? (k&~24u)|((k&8u)<<1)|((k&16u)>>1) : k;
            same=texture.palette->valid[logical] && texture.palette->entries[logical]==u32(candidate.clut,stored*4);
        }
        for (unsigned i=0;same && i<width*height;++i)
            same=pixel(i)==tim2_pixel(candidate.image,i,bits);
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
Consumer::NativeMemo &Consumer::native_memo(const Request &r,const owned_image::Texture &texture) {
    NativeKey key{};
    const auto identity=texture.key();
    std::copy(identity.begin(),identity.end(),key.begin());
    key[21]=((r.tex0>>20)&0x3fffu)|(std::uint64_t(r.mipmapped)<<14);
    key[22]=r.clamp;
    auto found=native_memo_.find(key);
    if (found==native_memo_.end()) {
        if (native_memo_.size()>=2048) native_memo_.clear();
        found=native_memo_.try_emplace(key).first;
    }
    auto &memo=found->second;
    // Registries can be replaced while retained materials stay alive.
    // Numeric IDs alone cannot conflate two independent owner domains.
    if (!same_native_owner(memo.image,texture.images[0]) || !same_native_owner(memo.palette,texture.palette)) {
        memo={}; memo.image=texture.images[0]; memo.palette=texture.palette;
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
                                                             std::string *computed_key,bool *refused) {
    if (refused) *refused=false;
    if (computed_key) computed_key->clear();
    if (!enabled_) return {};
    ++stats_.lookup;
    const bool try_compatible=computed_key || overrides_.may_have_compatible_key(r.tex0);
    const bool try_source=overrides_.source_keys();
    if (!try_compatible && !try_source) return {};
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
            return {};
        }
        return lookup_resolved(memo.key,memo.source_key,refused);
    } catch (const std::bad_alloc &) {
        if (refused) *refused=true;
        ++stats_.cache_pressure; ++stats_.reject; return {};
    }
}
std::shared_ptr<const Image> Consumer::lookup(const Request &r,std::string *computed_key) {
    return lookup_selected(r,computed_key,nullptr);
}
std::shared_ptr<const Image> Consumer::lookup_observed(const Request &r,SourceMatch &observed) {
    observed=source_match(r);
    return lookup_selected(r,nullptr,nullptr,&observed);
}
std::shared_ptr<const Image> Consumer::lookup_selected(const Request &r,std::string *computed_key,bool *refused,const SourceMatch *observed) {
    if (refused) *refused=false;
    if (computed_key) computed_key->clear();
    if (!enabled_) return {};
    if (!tracking()) { if (refused) *refused=true; return {}; }
    ++stats_.lookup;
    // Normal draws need the legacy digest only if an installed key can match.
    // Diagnostics still ask for the complete key, independent of the index.
    const bool try_compatible=computed_key || overrides_.may_have_compatible_key(r.tex0);
    const bool try_source=overrides_.source_keys();
    if (!try_compatible && !try_source) return {};
    const std::string no_key;
    const auto &key=try_compatible?compatible_key(r):no_key;
    if (computed_key) *computed_key=key;
    std::string source_key;
    if (try_source) try {
        const auto source=observed?*observed:source_match(r);
        if (source.status==SourceMatch::Status::unique_package_content)
            source_key="asset-"+source.asset->asset_id.substr(4);
    } catch (const std::bad_alloc &) {
        if (refused) *refused=true;
        ++stats_.cache_pressure; ++stats_.reject; return {};
    }
    // The legacy GS key and exact source evidence are independent selectors.
    // In particular CT16/CT24 have no admitted PCSX2 hash implementation here;
    // do not invent a CT32 alias or block their proven source-named replacement.
    if (key.empty() && source_key.empty()) {
        if (try_compatible) ++stats_.reject;
        return {};
    }
    return lookup_resolved(key,source_key,refused);
}
std::shared_ptr<const Image> Consumer::lookup_resolved(const std::string &key,const std::string &source_key,bool *refused) {
    const auto *file=overrides_.resolve(key,source_key); if (!file) return {};
    frame_requested_=true;
    // Native UI needs to distinguish no replacement from an explicit selection
    // whose payload cannot be used. A null image alone cannot express that.
    if (refused) *refused=true;
    const auto &cache_key=file->key;
    ++stats_.hit;
    auto it=cache_.find(cache_key);
    if (it!=cache_.end() && it->second.waiting_for_bytes) {
        const auto used_through=worker_ && file->layer==OverrideLayer::user_hd ? previous_frame_clock_ : ~std::uint64_t{};
        if (it->second.waiting_payload_revision==payload_revision_ &&
            !can_fit(it->second.waiting_for_bytes,used_through)) {
            if (refused && worker_ && file->layer==OverrideLayer::user_hd) *refused=false;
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
            if (worker_ && file->layer==OverrideLayer::user_hd) {
                if (!worker_->enqueue(*file)) {
                    cache_.erase(it);
                    if (refused) *refused=false;
                    ++stats_.queue_full;
                    return {};
                }
                c.pending=true;
            } else {
                auto intake=Intake::read_with(*file,[this](dds::File &input) {
                    const auto bytes=input.layout().bytes;
                    if (bytes>budget_) return BlockPayload{};
                    return can_fit(bytes) ? Intake::read_blocks(input) : Intake::share_blocks(input,payloads_);
                });
                if (!finish_intake(c, *file, std::move(intake))) {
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
    it->second.used=++clock_;
    // A pending optional image can still use the certified original snapshot.
    // A corrupt selected image retains the existing GS fallback contract.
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
    const auto digest=intake.image ? XXH3_64bits(intake.image->blocks.data(),n) : 0;
    if (intake.image) payload=matching_payload(payloads_,intake.image->blocks,digest);
    if (!intake.image || (!payload && !can_fit(n,used_through))) {
        entry.waiting_for_bytes=n;
        entry.waiting_payload_revision=payload_revision_;
        ++stats_.cache_pressure; ++stats_.reject;
        return true;
    }
    const bool fresh=!payload;
    try {
        if (!payload) payload=retain_payload(payloads_,intake.image->blocks,digest);
        payload->reserve_user();
    } catch (const std::bad_alloc &) {
        ++stats_.cache_pressure; ++stats_.reject;
        return false;
    }
    // Publish only a fully validated image. The worker cannot evict anything,
    // and arrivals cannot displace the source frame's visible working set
    // merely because its payload has already been copied into a GPU arena.
    while (fresh && stats_.cachebytes-locale_extra_ > budget_-n) {
        std::shared_ptr<Payload> victim;
        auto victim_index=payloads_.end();
        for (auto it=payloads_.begin();it!=payloads_.end();++it) {
            if (auto candidate=it->second.lock(); candidate && candidate->evictable(used_through) &&
                (!victim || candidate->last_used()<victim->last_used())) {
                victim=std::move(candidate);
                victim_index=it;
            }
        }
        require(bool(victim),"HD cache ownership changed during admission");
        // The whole payload group is retired together. Erase exactly its
        // index node, not all colliding digests or unrelated residents.
        payloads_.erase(victim_index);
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
    entry.used=++clock_;
    ++stats_.load;
    if (stats_.load<=16)
        std::fprintf(stderr,"[native-hd] load key=%s size=%ux%u format=%s layer=%s\n",source.key.c_str(),entry.image->width,entry.image->height,
                     dds::format_info(entry.image->format).name,
                     override_layer_name(source.layer));
    return true;
}
std::shared_ptr<const TextureSnapshot> Consumer::snapshot(const Request &r,SnapshotStatus *status) {
    return snapshot_region(r,nullptr,status);
}
std::shared_ptr<const TextureSnapshot> Consumer::snapshot(const Request &r,TextureRect required,SnapshotStatus *status) {
    return snapshot_region(r,&required,status);
}
std::shared_ptr<const TextureSnapshot> Consumer::snapshot_region(const Request &r,const TextureRect *required,SnapshotStatus *status) {
    const auto fail=[&](SnapshotStatus why)->std::shared_ptr<const TextureSnapshot> {
        if (status) *status=why;
        return {};
    };
    if (!tracking()) return fail(SnapshotStatus::tracking_disabled);
    if (r.mipmapped) return fail(SnapshotStatus::unsupported_mipmap);
    const auto psm=std::uint32_t((r.tex0>>20)&63), cpsm=std::uint32_t((r.tex0>>51)&15);
    const auto count=stream::palette_entries(psm);
    if ((!count && psm!=0 && psm!=1 && psm!=2 && psm!=10) ||
        (count && cpsm!=0 && cpsm!=1 && cpsm!=2 && cpsm!=10))
        return fail(SnapshotStatus::unsupported_format);
    if (count && r.slot>=slots) return fail(SnapshotStatus::invalid_palette);
    const auto tw=std::uint32_t((r.tex0>>26)&15), th=std::uint32_t((r.tex0>>30)&15);
    if (tw>10 || th>10) return fail(SnapshotStatus::invalid_dimensions);
    const auto source_width=1u<<tw, source_height=1u<<th;
    if (required && (!required->width || !required->height ||
        required->x>=source_width || required->y>=source_height ||
        required->width>source_width-required->x || required->height>source_height-required->y))
        return fail(SnapshotStatus::invalid_region);
    const auto bp=std::uint32_t(r.tex0&16383), bw=std::uint32_t((r.tex0>>14)&63);
    const auto ta0=std::uint32_t(r.texa&255), ta1=std::uint32_t((r.texa>>32)&255);
    const bool aem=(r.texa&0x8000)!=0;
    const auto expand16=[&](std::uint32_t v) {
        const auto a=(v&0x8000)?ta1:(aem && !(v&0x7fff))?0:ta0;
        return ((v&31)<<3)|(((v>>5)&31)<<11)|(((v>>10)&31)<<19)|(a<<24);
    };
    try {
        bool refused=false;
        auto replacement=lookup_selected(r,nullptr,&refused);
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
        auto result=std::make_shared<TextureSnapshot>();
        result->width=width; result->height=height;
        result->source_width=source_width; result->source_height=source_height;
        result->source_rect=rect;
        if (!replacement) result->pixels.reserve(std::size_t(width)*height);
        // Even a cached DDS must still have coherent source texels. The legacy
        // key can read different padding/bytes from the texels a GS draw uses;
        // neither that key nor a prior snapshot certifies GPU-written memory.
        for (std::uint32_t y=0;y<used.height;++y) for (std::uint32_t x=0;x<used.width;++x) {
            bool known=true;
            auto v=read(locate_(psm,bp,bw,used.x+x,used.y+y),known);
            if (!known) return fail(SnapshotStatus::unknown_texel);
            if (count) {
                const auto index=count==256?(v&255u):(((std::uint32_t(r.tex0>>56)&15)*16+(v&15u))&511u);
                const auto &palette=palettes_[r.slot];
                if (!palette.valid[index]) return fail(SnapshotStatus::unknown_palette);
                v=palette.value[index];
                if (cpsm==2 || cpsm==10) v=expand16(v);
                // CPSM24 is the raw latched entry, matching convert() in both
                // production shaders; TEXA is not reapplied to its high byte.
            } else if (psm==1) {
                v=(v&0xffffffu)|((aem && !(v&0xffffffu)?0:ta0)<<24);
            } else if (psm==2 || psm==10) v=expand16(v);
            if (!replacement) result->pixels.push_back(v);
        }
        if (replacement) {
            result->source=replacement->source;
            result->art_profile=replacement->art_profile;
            result->pixels.reserve(std::size_t(width)*height);
            for (std::uint32_t y=0;y<height;++y) for (std::uint32_t x=0;x<width;++x)
                result->pixels.push_back(decode_texel(*replacement,pixels.x+x,pixels.y+y));
        }
        if (status) *status=SnapshotStatus::ready;
        return result;
    } catch (const std::bad_alloc &) { return fail(SnapshotStatus::allocation_failure); }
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
                auto value=image.samples[std::size_t(used.y+y)*image.width+used.x+x];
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
            for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x)
                result->pixels.push_back(decode_texel(*replacement,pixels.x+x,pixels.y+y));
        }
        if (status) *status=SnapshotStatus::ready;
        return result;
    } catch (const std::bad_alloc &) { return fail(SnapshotStatus::allocation_failure); }
}
bool Consumer::matches_indexed_source(const Request &r, std::span<const std::uint8_t> indices,
                                      std::span<const std::uint8_t> palette) const {
    const auto psm=unsigned(r.tex0>>20)&63u, tw=unsigned(r.tex0>>26)&15u, th=unsigned(r.tex0>>30)&15u;
    const auto cld=unsigned(r.tex0>>61);
    if (!tracking() || r.clamp || r.mipmapped || (psm!=0x13 && psm!=0x1b) ||
        tw>10 || th>10 || ((r.tex0>>51)&1023u) || cld>1 ||
        indices.size()!=std::size_t(1u<<tw)*(1u<<th) || palette.size()!=256*4) return false;
    const auto bp=unsigned(r.tex0)&16383u, bw=unsigned(r.tex0>>14)&63u;
    for (unsigned y=0; y<(1u<<th); ++y) for (unsigned x=0; x<(1u<<tw); ++x) {
        bool known=true;
        if (read(locate_(psm,bp,bw,x,y),known)!=indices[std::size_t(y)*(1u<<tw)+x] || !known)
            return false;
    }
    const auto cbp=unsigned(r.tex0>>37)&16383u;
    for (unsigned k=0; k<256; ++k) {
        const auto stored=(k&~24u)|((k&8u)<<1)|((k&16u)>>1);
        bool known=true;
        const auto value=cld ? read(locate_(0,cbp,1,stored&15u,stored>>4),known) : palettes_[r.slot%slots].value[k];
        if (!cld) known=palettes_[r.slot%slots].valid[k];
        if (!known || value!=u32(palette,stored*4)) return false;
    }
    return true;
}
SourceMatch Consumer::source_match(const Request &r) {
    if (!tracking() || !source_catalog_ || r.mipmapped) return {};
    const auto psm=std::uint32_t((r.tex0>>20)&63), tw=std::uint32_t((r.tex0>>26)&15), th=std::uint32_t((r.tex0>>30)&15);
    const bool four=psm==0x14 || psm==0x24 || psm==0x2c;
    const bool eight=psm==0x13 || psm==0x1b;
    const bool color16=psm==2 || psm==10;
    if ((!four && !eight && !color16 && psm!=0 && psm!=1) || tw>10 || th>10) return {};
    if ((four || eight) && ((r.tex0>>51)&31)) return {}; // CT32 CSM1 only
    const auto region=stream::source_region(r.tex0,r.clamp);
    if (region.x || region.y || region.width || region.height) return {}; // no inferred crop
    auto it=matches_.find(r);
    const auto palette_revision=(four || eight) ? palettes_[r.slot%slots].revision : 0;
    if (!shadow_revision_exhausted_ && it!=matches_.end()) {
        auto &memo=it->second;
        if (memo.revision==revision_) return memo.match;
        if (memo.palette_revision==palette_revision &&
            std::ranges::all_of(memo.pages,[&](const MatchPage &p) {
                return p.revision==source_revision(p.page,p.mask);
            })) {
            memo.revision=revision_;
            return memo.match;
        }
    }
    SourceMatch result;
    // The shortlist and every compared texel are the proof, including
    // unknown bits or an early mismatch in a negative/ambiguous result.
    // Bind only their actual physical pages and bitplanes on a cold search.
    std::array<std::uint32_t,memory_words/page_words> observed{};
    const auto width=1u<<tw, height=1u<<th, bits=four?4u:eight?8u:color16?16u:psm==1?24u:32u;
    const auto bp=std::uint32_t(r.tex0&16383), bw=std::uint32_t((r.tex0>>14)&63);
    const auto observe=[&](unsigned x,unsigned y,bool &known) {
        const auto l=locate_(psm,bp,bw,x,y);
        observed[(l.word&(memory_words-1))/page_words]|=l.mask<<l.shift;
        return read(l,known);
    };
    const auto bucket=source_shapes_.find(tim2_shape(tim2_psm_class(psm),tw,th));
    // Shape and a handful of texels only shortlist candidates. Full bytes
    // and the latched CLUT remain the proof at the same shadow revision.
    const std::vector<Tim2Candidate> *candidates=nullptr;
    if (bucket!=source_shapes_.end()) {
        bool known=true;
        const auto probe=tim2_probe(width*height,[&](unsigned pixel) {
            return observe(pixel%width,pixel/width,known);
        });
        const auto content=known?bucket->second.find(probe):bucket->second.end();
        if (content!=bucket->second.end()) candidates=&content->second;
    }
    if (candidates) for (const auto &candidate:*candidates) {
        bool same=true;
        for (std::uint32_t y=0;same && y<height;++y) for (std::uint32_t x=0;same && x<width;++x) {
            const auto pixel=y*width+x;
            // CT24 never owns the high byte and indexed identity is not
            // palette-expanded RGBA or TEXA-dependent display colour.
            const auto expected=tim2_pixel(candidate.image,pixel,bits);
            bool known=true;
            same=observe(x,y,known)==expected && known;
        }
        const auto &palette=palettes_[r.slot%slots];
        const unsigned csa=(r.tex0>>56)&15u;
        for (unsigned k=0;same && k<(four?16u:eight?256u:0u);++k) {
            const auto logical=four?csa*16+k:k;
            const auto stored=eight?(k&~24u)|((k&8u)<<1)|((k&16u)>>1):k;
            same=palette.valid[logical] && palette.value[logical]==u32(candidate.clut,stored*4);
        }
        if (same) {
            if (result.status!=SourceMatch::Status::unresolved) {
                result={SourceMatch::Status::ambiguous,nullptr,0}; break;
            }
            result={SourceMatch::Status::unique_package_content,candidate.asset,0};
        }
    }
    try {
        if (!shadow_revision_exhausted_) {
            MatchMemo memo{revision_,result,palette_revision,{}};
            for (std::uint32_t page=0;page<observed.size();++page)
                if (const auto mask=observed[page])
                    memo.pages.push_back({page,mask,source_revision(page,mask)});
            if (it==matches_.end() && matches_.size()>=2048) matches_.clear();
            matches_.insert_or_assign(r,std::move(memo));
        }
    } catch (const std::bad_alloc &) {} // diagnostic memo is never a draw requirement
    return result;
}
bool Consumer::can_fit(std::size_t bytes,std::uint64_t used_through) const {
    if (bytes>budget_) return false;
    const auto accounted=stats_.cachebytes-locale_extra_;
    const auto allowed=budget_-bytes;
    if (accounted<=allowed) return true;
    auto needed=accounted-allowed;
    for (const auto &[digest,weak]:payloads_) {
        (void)digest;
        if (auto payload=weak.lock(); payload && payload->evictable(used_through)) {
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
    std::fprintf(stderr,"[native-hd] lookup=%llu hit=%llu load=%llu draw=%llu reject=%llu cachebytes=%zu incoherent=%llu unsupported=%llu bad_dds=%llu evict=%llu cache_pressure=%llu over_budget=%llu dds_read_bytes=%llu streamed=%llu queue_full=%llu\n",
        (unsigned long long)s.lookup,(unsigned long long)s.hit,(unsigned long long)s.load,(unsigned long long)s.draw,(unsigned long long)s.reject,s.cachebytes,
        (unsigned long long)s.incoherent,(unsigned long long)s.unsupported,(unsigned long long)s.bad_dds,(unsigned long long)s.evict,
        (unsigned long long)s.cache_pressure,(unsigned long long)s.over_budget,(unsigned long long)s.dds_read_bytes,
        (unsigned long long)s.streamed,(unsigned long long)s.queue_full);
}
} // namespace at1::hd
