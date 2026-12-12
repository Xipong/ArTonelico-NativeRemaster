#pragma once

#include "raster.hpp"
#include <at1/vulkan_upload_stream.hpp>

namespace ps2::renderer::gpu::hw {

namespace live {
namespace local {}
using namespace local;
struct SurfaceLayout {
    std::uint64_t color_resource{},depth_resource{};
    std::uint32_t color_format{},depth_format{};
    std::uint32_t logical_w{},logical_h{},width{},height{},scale{1},x_projection{};
    bool color{},depth{};
    bool valid() const noexcept {return color_resource && depth_resource && logical_w && logical_h && width && height;}
    auto key() const noexcept {return std::pair{color_resource,depth_resource};}
};
extern std::uint64_t g_scene_shadow_bytes;

struct ResourcePrefixStamp {
    std::uint64_t epoch{},layout{};
    bool operator==(const ResourcePrefixStamp &) const = default;
};
struct SeedDepthValue {
    std::uint16_t raw{};
    bool float_known{};
};
struct SeedDepthPrefix {
    ResourcePrefixStamp stamp;
    std::uint64_t revision{};
    std::optional<SeedDepthValue> value;
    std::optional<SeedDepthValue> at(ResourcePrefixStamp current,std::uint64_t version) const noexcept {
        if(stamp==current && revision==version) return value;
        return {};
    }
};
std::optional<SeedDepthValue> full_z16s_seed(std::span<const Vtx> vertices,
        std::span<const std::uint32_t,4> scissor,unsigned w,unsigned h,unsigned lw,unsigned lh,
        unsigned zpsm,unsigned mask,unsigned origin,bool sloped,bool fragment_z) noexcept;
// A frozen read owns an independent sampled image. Allocate it only when an
// ordered copy will populate it, using the extent of its source attachment.
At1VkTexture feedback_image(At1VkDevice device,unsigned width,unsigned height,At1VkTextureFormat format,bool snapshot=true);

struct Gen;
struct OwnedScene;
enum class DepthAuthority { paired, paired_from_raster, raster, raster_and_raw_ceiling };

constexpr bool raw_depth_pending(DepthAuthority value) noexcept {
    return value==DepthAuthority::raster || value==DepthAuthority::raster_and_raw_ceiling;
}
struct SceneDepth {
    // Z owns its immutable recipe independently of any color generation.
    // A still-dirty color may share one replay with the depth consumer; this
    // hint never supplies the recipe's lifetime or proves that Z was read.
    Gen *pending_color{};
    std::shared_ptr<const OwnedScene> pending_recipe;
    void clear_pending() {
        pending_color=nullptr;
        pending_recipe.reset();
    }
    std::shared_ptr<const SceneSurfaceValue> saved;
    std::array<SceneCheckpointPlane,2> checkpoint_z;
    bool backdrop_depth_clear{};
    std::uint64_t resource{},last_writer_color{};
    // The same physical Z plane can be shared by several color banks.
    std::uint64_t motion_revision{};
    ResourcePrefixStamp motion_clean_z; // proved overwrite, before any marked writer
    SeedDepthPrefix seed_depth_prefix;
    // Set only by a complete paired import/clear. Reconciliation from an
    // authored float or fixed-pipeline raster depth does not prove this map.
    bool exact_float_view = false;
    bool z16_range = false; // compatible native/raw depth domain, independent of exact float quantization
    bool z24_range = false;
    // D32 is authoritative after a native material/effect write. The integer
    // plane is an export for materials that actually consume integer depth,
    // not a second output of every native draw.
    DepthAuthority authority = DepthAuthority::paired;
    // An output can retain a uniform raw baseline without a physical R32
    // image. Native D32 writers describe their changes through the ordinary
    // dirty regions; the first raw attachment/read initializes that baseline.
    std::optional<std::uint32_t> deferred_integer_clear;
    bool sampled_integer_ = false;
    // Empty while pending means the source may have changed anywhere.
    scene_snapshot_batch::Rect dirty_integer_{};
    // With independent raw inputs, the untouched gap between two writers is
    // still owned by R32. Its samples cannot be exported from a bounding box.
    std::vector<scene_snapshot_batch::Rect> independent_writes;
    // A regional export can divide the pending raster-derived area. Keep
    // its disjoint remainder so another reader can use the exported pixels.
    std::vector<scene_snapshot_batch::Rect> raster_export_regions;
    // These samples are all reconstructible from D32. A conservative
    // envelope bounds the recorder's work if tiny reads fragment it.
    static constexpr std::size_t raster_export_region_limit=64;
    bool integer_pending() const noexcept { return raw_depth_pending(authority); }
    bool integer_pending_in(scene_snapshot_batch::Rect region) const noexcept {
        if (!integer_pending()) return false;
        if (!region.area() || !dirty_integer_.area()) return true;
        if (!scene_snapshot_batch::intersection(dirty_integer_,region).area()) return false;
        const auto &regions=authority==DepthAuthority::raster ? raster_export_regions : independent_writes;
        return regions.empty() || std::ranges::any_of(regions,[&](auto pending) {
            return scene_snapshot_batch::intersection(pending,region).area()!=0;
        });
    }
    void reset_dirty_integer(scene_snapshot_batch::Rect bounds={}) {
        dirty_integer_=bounds;
        independent_writes.clear();
        raster_export_regions.clear();
    }
    bool raster_supplies_integer() const noexcept {
        return authority==DepthAuthority::raster || authority==DepthAuthority::paired_from_raster ||
            (authority==DepthAuthority::paired && exact_float_view && z24_range);
    }
    void adopt_copied_depth(const SceneDepth &source) {
        checkpoint_z={};
        backdrop_depth_clear=source.backdrop_depth_clear;
        authority=source.authority;
        dirty_integer_=source.dirty_integer_;
        independent_writes=source.independent_writes;
        raster_export_regions=source.raster_export_regions;
        exact_float_view=source.exact_float_view;
        z16_range=source.z16_range;
        z24_range=source.z24_range;
        deferred_integer_clear.reset();
    }
    std::uint32_t raw_upper_bound() const noexcept {
        return z16_range ? 0xffffu : z24_range ? 0xffffffu : ~0u;
    }
    bool raw_fits_mask(std::uint32_t mask) const noexcept {
        return mask==~0u || (mask==0xffffu && z16_range) || (mask==0xffffffu && z24_range);
    }
    bool supports_native_compare(std::uint32_t mask) const noexcept {
        // Ordinary materials order the canonical D32 values directly. A
        // fractional authored depth need not have an equivalent integer.
        return z16_range || (mask==0xffffffu && z24_range);
    }
    bool needs_depth_bounds(scene_snapshot_batch::Rect scissor) const noexcept {
        // A later raw read must keep independent values outside a bounded writer
        // even if this depth owner has not yet served its first integer read.
        if ((authority==DepthAuthority::paired && !raster_supplies_integer()) || !independent_writes.empty())return true;
        if (!sampled_integer_ || !integer_pending()) return sampled_integer_ && exact_float_view;
        const auto dirty=dirty_integer_;
        if (!dirty.area()) return false;
        return scissor.x<dirty.x || scissor.y<dirty.y ||
            scissor.x+scissor.w>dirty.x+dirty.w || scissor.y+scissor.h>dirty.y+dirty.h;
    }
    void mark_native_depth_write(std::uint32_t mask=0xffffffu,bool quantized=false,
                                 scene_snapshot_batch::Rect bounds={}) {
        checkpoint_z={};
        backdrop_depth_clear=false;
        if (!integer_pending()) {
            const bool derive=raster_supplies_integer() || (!bounds.area() && z24_range);
            authority=derive ? DepthAuthority::raster : DepthAuthority::raster_and_raw_ceiling;
            reset_dirty_integer(bounds);
            if (!derive && bounds.area()) independent_writes.push_back(bounds);
        } else if (dirty_integer_.area()) {
            if (!raster_export_regions.empty()) {
                using scene_snapshot_batch::intersection;
                if (!bounds.area() || intersection(dirty_integer_,bounds)==dirty_integer_)
                    raster_export_regions.clear();
                else if (std::ranges::none_of(raster_export_regions,[&](auto region) {
                    return intersection(region,bounds)==bounds;
                })) {
                    auto prior=std::move(raster_export_regions);
                    raster_export_regions={bounds};
                    for (const auto region:prior)
                        scene_snapshot_batch::outside(region,bounds,[&](auto rest){raster_export_regions.push_back(rest);});
                    if (raster_export_regions.size()>raster_export_region_limit) raster_export_regions.clear();
                }
            }
            dirty_integer_=bounds.area() ? scene_snapshot_batch::unite(dirty_integer_,bounds) : scene_snapshot_batch::Rect{};
            if (!bounds.area()) independent_writes.clear();
            else if (!independent_writes.empty()) {
                auto &last=independent_writes.back();
                const auto both=scene_snapshot_batch::unite(last,bounds);
                const auto overlap=scene_snapshot_batch::intersection(last,bounds);
                if (both.area()==last.area()+bounds.area()-overlap.area()) last=both;
                else independent_writes.push_back(bounds);
            }
        }
        exact_float_view &= quantized;
        z16_range &= mask<=0xffffu;
        z24_range &= mask<=0xffffffu;
    }
    bool allocate_integer(unsigned width,unsigned height,std::uint64_t trace_source=0,At1VkEncoder encoder=nullptr);
    // Create storage for an attachment without unnecessarily publishing
    // pending D32 changes that this attachment does not read or overwrite.
    // A complete raw read can initialize directly from an authoritative D32
    // plane instead of clearing a baseline that it immediately overwrites.
    void materialize_integer(At1VkEncoder,unsigned width,unsigned height,At1VkTexture floating=nullptr,
                             bool full_raster_read=false);
    // The caller must close attachment passes first. Replay supplies its
    // private D32 output; its exact-depth owner has no second float texture.
    void ensure_integer(At1VkEncoder,unsigned width,unsigned height,At1VkTexture floating=nullptr,
                        scene_snapshot_batch::Rect requested={});
    // Field writes quantized 16-bit depth to both planes. A deferred 24-bit
    // export therefore remains valid across the complete ordered fold.
    bool field_reads_raster(At1VkEncoder encoder,unsigned width,unsigned height,At1VkTexture floating,
                           scene_snapshot_batch::Rect bounds,bool gather_now) {
        if (gather_now && authority==DepthAuthority::raster &&
            (at1VkTextureGetUsage(floating)&At1VkTextureUsage_TextureBinding))return true;
        ensure_integer(encoder,width,height,floating,bounds);
        return false;
    }
    bool world_attachment_compare(std::uint32_t mask) const noexcept {
        // Z32 can saturate but still orders above a certified Z16 destination.
        return exact_float_view && supports_native_compare(mask);
    }
    void native_write(bool paired,std::uint32_t upper_bound,bool complete=false) noexcept {
        checkpoint_z={};
        backdrop_depth_clear=complete && paired && !upper_bound;
        if (complete) {
            // The raw writer replaced every old integer and D32 sample.
            // Neither deferred exports nor the old input's range constrain
            // this new paired result.
            authority=DepthAuthority::paired;
            reset_dirty_integer();
            deferred_integer_clear.reset();
            exact_float_view=paired;
            z16_range=upper_bound<=0xffffu;
            z24_range=upper_bound<=0xffffffu;
            return;
        }
        if (authority==DepthAuthority::paired_from_raster && (!paired || upper_bound>0xffffffu))
            authority=DepthAuthority::paired;
        exact_float_view &= paired;
        z16_range &= upper_bound<=0xffffu;
        z24_range &= upper_bound<=0xffffffu;
    }
    void native_clear() noexcept {
        checkpoint_z={};
        exact_float_view=z16_range=z24_range=true;
        reset_dirty_integer();
        authority=DepthAuthority::paired;
        deferred_integer_clear=integer ? std::nullopt : std::optional<std::uint32_t>{0};
    }
    At1VkTexture texture{};
    At1VkTexture integer{}, snapshot{};
    // A deferred allocation can survive the private recording that first
    // requested it. Its initial layout belongs to this image, even when that
    // encoder or upload stream is abandoned before submission.
    ::at1::vulkan::UploadReceipt integer_initialization;
    // Until that initialization is submitted, the first clear/export belongs
    // to its recorder too. Keep the virtual representation so a different
    // recorder can retry the contents in this same allocation after an abort.
    struct IntegerMaterialization {
        std::uint64_t recording;
        DepthAuthority authority;
        std::optional<std::uint32_t> deferred_clear;
        bool sampled;
        bool exact_float_view,z16_range,z24_range,backdrop_depth_clear;
        scene_snapshot_batch::Rect dirty;
        std::vector<scene_snapshot_batch::Rect> independent_writes,export_regions;
        IntegerMaterialization(const SceneDepth &depth,std::uint64_t id)
            :recording(id),authority(depth.authority),deferred_clear(depth.deferred_integer_clear),
             sampled(depth.sampled_integer_),exact_float_view(depth.exact_float_view),
             z16_range(depth.z16_range),z24_range(depth.z24_range),backdrop_depth_clear(depth.backdrop_depth_clear),
             dirty(depth.dirty_integer_),
             independent_writes(depth.independent_writes),export_regions(depth.raster_export_regions) {}
        static void restore(SceneDepth &depth,IntegerMaterialization saved) noexcept {
            depth.authority=saved.authority;depth.deferred_integer_clear=saved.deferred_clear;
            depth.sampled_integer_=saved.sampled;depth.dirty_integer_=saved.dirty;
            depth.exact_float_view=saved.exact_float_view;depth.z16_range=saved.z16_range;
            depth.z24_range=saved.z24_range;depth.backdrop_depth_clear=saved.backdrop_depth_clear;
            depth.independent_writes=std::move(saved.independent_writes);
            depth.raster_export_regions=std::move(saved.export_regions);
        }
    };
    std::unique_ptr<IntegerMaterialization> integer_materialization;
    At1VkTexture snapshot_destination() {
        if (!snapshot) snapshot=feedback_image(g_gpu.ctx->device,at1VkTextureGetWidth(integer),
            at1VkTextureGetHeight(integer),At1VkTextureFormat_R32Uint);
        return snapshot;
    }
    At1VkDescriptorSet local_input{};
    NativeDepthSync::CachedGroup export_binding;
    ~SceneDepth() {
        if (local_input)at1VkDescriptorSetRelease(local_input);
        export_binding.reset();
        if (snapshot) at1VkTextureRelease(snapshot);
        if (integer) at1VkTextureRelease(integer);
        if (texture) at1VkTextureRelease(texture);
    }
};

bool screen_writes_zero_depth(const Run &run,const std::uint32_t *setup) noexcept;

inline std::uint32_t screen_depth_upper_bound(const std::uint32_t *setup) noexcept {
    // A flat Screen primitive writes its clamped integer origin. A wide
    // Z format alone does not invalidate a previously certified Z16 plane.
    return setup[49] ? setup[23] : std::min(setup[48],setup[23]);
}

template<unsigned Ways,unsigned Sets> class DescriptorBindings;
using SceneBindings=DescriptorBindings<8,1>;
struct WorldFloorClip;

using SceneBuffer=std::shared_ptr<std::remove_pointer_t<At1VkBuffer>>;

// Reservations in the same unpublished page suffix share one initialization.
// The ticket becomes immutable when that suffix is uploaded at record finish.
struct WorldGeometryUpload {
    at1::vulkan::UploadReceipt receipt;
    std::uint64_t admitted_recording{};
    bool ready{};
};
using WorldGeometryTicket=std::shared_ptr<WorldGeometryUpload>;

// Published ranges are immutable. A page may acquire a new suffix while old
// recordings retain its prefix; rollover releases only the writer's owner.
// Local words and vertex indices share the same page so a material binding
// can consume many distinct meshes without rebinding either geometry stream.
class WorldGeometryPages {
    At1VkDevice device_{};
    SceneBuffer page_;
    std::unique_ptr<std::uint32_t[]> words_;
    std::unique_ptr<at1::vulkan::UploadStream> uploads_;
    WorldGeometryTicket pending_;
    std::size_t used_{},published_{},capacity_{},cpu_capacity_{};
public:
    struct Reservation {
        SceneBuffer storage;
        WorldGeometryTicket initialization;
        std::uint32_t first_word{};
        std::span<std::uint32_t> words;
    };
    void reset() {
        page_.reset();words_.reset();used_=published_=capacity_=cpu_capacity_=0;
        pending_.reset();uploads_.reset();
        device_=nullptr;
    }
    void flush() {
        if(published_==used_)return;
        auto capture=uploads_->capture();
        if(!at1VkUploadBuffer(device_,page_.get(),published_*sizeof(std::uint32_t),
            words_.get()+published_,(used_-published_)*sizeof(std::uint32_t)))
            throw std::runtime_error("Cannot initialize resident world geometry page");
        pending_->receipt=capture.seal();
        pending_->ready=true;
        pending_.reset();
        published_=used_;
    }
    static std::uint64_t word_limit(At1VkDevice device) {
        auto limits=AT1_VK_LIMITS_INIT;
        if(at1VkDeviceGetLimits(device,&limits)!=At1VkStatus_Success)
            throw std::runtime_error("Cannot query resident world geometry limits");
        return std::min(limits.maxBufferSize,limits.maxStorageBufferBindingSize)/sizeof(std::uint32_t);
    }
    void make_room(At1VkDevice device,std::size_t count) {
        constexpr auto preferred=1u<<18;
        if(device_!=device) {reset();device_=device;}
        if(!uploads_)uploads_=std::make_unique<at1::vulkan::UploadStream>(device);
        if(!page_ || count>capacity_-used_) {
            flush();
            const auto maximum=word_limit(device);
            if(count>maximum)throw std::runtime_error("Resident world geometry exceeds storage binding limit");
            const auto capacity=std::max<std::uint64_t>(count,std::min<std::uint64_t>(maximum,preferred));
            auto desc=AT1_VK_BUFFER_DESCRIPTOR_INIT;
            desc.label=sv("world geometry page");desc.size=capacity*sizeof(std::uint32_t);
            desc.usage=At1VkBufferUsage_Storage|At1VkBufferUsage_CopyDst;
            SceneBuffer page(at1VkDeviceCreateBuffer(device,&desc),at1VkBufferRelease);
            if(!page)throw std::runtime_error("Cannot allocate resident world geometry page");
            if(cpu_capacity_<capacity) {
                words_=std::make_unique_for_overwrite<std::uint32_t[]>(capacity);
                cpu_capacity_=static_cast<std::size_t>(capacity);
            }
            page_=std::move(page);capacity_=static_cast<std::size_t>(capacity);
            used_=published_=0;
        }
    }
    // The render owner packs this reservation completely before another
    // reservation, rollover or upload can observe it.
    Reservation reserve(std::size_t count) {
        assert(count<=capacity_-used_);
        if(!pending_)pending_=std::make_shared<WorldGeometryUpload>();
        const auto first=used_;
        used_+=count;
        return {page_,pending_,static_cast<std::uint32_t>(first),{words_.get()+first,count}};
    }
};
extern WorldGeometryPages world_geometry_pages;

// Preserve batched page uploads while recording only the dependencies this
// encoder actually reads. A canceled recording leaves the immutable ticket
// with its meshes, ready for a later source or visual consumer.
class WorldGeometryReads {
    At1VkEncoder encoder_;
    WorldGeometryReads *parent_,*owner_;
    std::uint64_t recording_;
    std::vector<WorldGeometryTicket> pending_;
    inline static thread_local WorldGeometryReads *current_{};
    static void admit(const WorldGeometryTicket &ticket,At1VkEncoder encoder,std::uint64_t recording) {
        // All meshes in an immutable page suffix share this dependency.
        // Publishing it once to the encoder is sufficient for every later
        // draw and UV reader; none needs another native receipt traversal.
        if(recording && ticket->admitted_recording==recording)return;
        ticket->receipt.use(encoder);
        ticket->admitted_recording=recording;
    }
public:
    explicit WorldGeometryReads(At1VkEncoder encoder) : encoder_(encoder),parent_(current_),
        owner_(parent_ && parent_->encoder_==encoder ? parent_->owner_ : this),
        recording_(owner_==this ? at1VkEncoderGetRecordingId(encoder) : owner_->recording_) { current_=this; }
    WorldGeometryReads(const WorldGeometryReads &)=delete;
    WorldGeometryReads &operator=(const WorldGeometryReads &)=delete;
    ~WorldGeometryReads() { current_=parent_; }
    static void use(const WorldGeometryTicket &ticket,At1VkEncoder encoder) {
        if(!ticket)return;
        auto *owner=current_ && current_->encoder_==encoder ? current_->owner_ : nullptr;
        const auto recording=owner ? owner->recording_ : at1VkEncoderGetRecordingId(encoder);
        if(ticket->ready) { admit(ticket,encoder,recording);return; }
        if(owner) {
            auto &pending=owner->pending_;
            // Only the current page suffix can be unpublished. Rollover
            // seals the previous ticket before another one can be reserved.
            if(pending.empty() || pending.back()!=ticket)pending.push_back(ticket);
        } else {
            world_geometry_pages.flush();
            admit(ticket,encoder,recording);
        }
    }
    void finish() {
        if(owner_!=this || pending_.empty())return;
        world_geometry_pages.flush();
        for(const auto &ticket:pending_) {
            if(!ticket->ready)throw std::logic_error("Unpublished World geometry reader");
            admit(ticket,encoder_,recording_);
        }
        pending_.clear();
    }
};

struct WorldIndexStream {
    SceneBuffer buffer;
    unsigned capacity{};
};
extern std::array<WorldIndexStream, 4> world_index_streams;

// CPU line rejection owns the exact local positions admitted with the GPU
// mesh. It does not borrow a vertex array at a later sampled presentation.
struct WorldLineClip {
    bool strip{};
    std::vector<scene_source::Vector> endpoints;

    WorldLineClip()=default;
    explicit WorldLineClip(const scene_source::WorldGeometry &geometry) {
        using Topology=scene_source::WorldTopology;
        strip=geometry.topology==Topology::line_strip;
        if(!strip && geometry.topology!=Topology::lines)return;
        if(!scene_source::valid_lease(geometry))return;
        endpoints.reserve(geometry.count);
        for(unsigned i=0;i<geometry.count;++i)
            endpoints.push_back(geometry.vertex(i).local);
    }

    std::span<const scene_source::Vector> verified(unsigned raster_count) const noexcept {
        const auto count=endpoints.size();
        if(count<2 || (!strip && count%2) || raster_count%6 ||
           raster_count/6!=(strip ? count-1 : count/2))return {};
        return std::span(endpoints);
    }
};
struct WorldSkinPrefix {
    std::shared_ptr<const scene_source::WorldNormalPrefixPlan> plan;
    std::size_t group{};
    unsigned count{},source_count{};
    mutable std::optional<WorldSkinPrefixPack> packing;
    mutable SceneBuffer storage;
    mutable WorldGeometryTicket initialization;
    mutable std::uint32_t first_vec4{};
    const WorldSkinPrefixPack &pack() const {
        if(!packing)packing.emplace(plan->resolve(group).first(count),source_count);
        return *packing;
    }
    bool present() const { return pack().size()!=0; }
    void admit(At1VkDevice device,At1VkEncoder encoder) const {
        if(!present())return;
        if(!storage) {
            world_geometry_pages.make_room(device,pack().size());
            auto reservation=world_geometry_pages.reserve(pack().size());
            pack().pack(reservation.words);
            first_vec4=reservation.first_word/4u;
            initialization=std::move(reservation.initialization);
            storage=std::move(reservation.storage);
        }
        WorldGeometryReads::use(initialization,encoder);
    }
};
struct WorldMesh : WorldMeshTraits {
    std::shared_ptr<const scene_source::WorldGeometry> source;
    WorldLineClip line_clip;
    std::unique_ptr<WorldMeshPack> packing;
    mutable SceneBuffer storage,indices;
    mutable WorldGeometryTicket initialization;
    std::uint32_t count{};
    mutable std::uint32_t local_words{};
    mutable std::unique_ptr<WorldFloorClip> floor_clip;
    mutable std::shared_ptr<SceneBindings> uv_bindings;
    mutable std::shared_ptr<const WorldSkinPrefix> skin;

    unsigned rigid_ordinal(unsigned index) const noexcept {
        assert(index<rigid_triangles);
        return remapped_triangles ? packing->rigid_ordinal(index) : index;
    }

    void admit(At1VkDevice device,At1VkEncoder encoder,bool raster=true) const;

    std::shared_ptr<const WorldSkinPrefix> skin_at(const scene_source::WorldGeometry &geometry) const {
        if(!geometry.normal_plan)return {};
        if(skin && skin->plan==geometry.normal_plan && skin->group==geometry.normal_group &&
            skin->count==geometry.count)return skin;
        auto prefix=std::make_shared<WorldSkinPrefix>();
        prefix->plan=geometry.normal_plan;prefix->group=geometry.normal_group;prefix->count=geometry.count;
        prefix->source_count=source_count;
        return skin=std::move(prefix);
    }
};
struct WorldImage {
    SceneReplacement source;
    bool exact_alpha{};
    // Admission owns the selected immutable pixels, not a sampled allocation.
    // The graphics owner resolves this shared image only when a consumer
    // needs its opacity or texels; unpublished/replaced scenes do no decoding.
    mutable std::shared_ptr<DecodedTexture> texture;
};
struct WorldMaterialPlan {
    pc_material::Material material;
    std::optional<pc_material::Proof> proof;
    // Borrowed from g_gpu.pc_pipelines. Every plan retires with its material
    // before the device clears that cache.
    mutable std::array<std::array<At1VkRenderPipeline,4>,world_path_count> pipelines{};
    mutable std::array<At1VkRenderPipeline,4> paired_repeat{};
    // Ordered coverage first pass, by [path][floating_input][repeat].
    mutable std::array<std::array<std::array<At1VkRenderPipeline,2>,2>,world_path_count> covered{};
    // Literal paired vertices, and local rosters by [signed_over][literal].
    mutable At1VkRenderPipeline paired_literal{};
    mutable std::array<std::array<At1VkRenderPipeline,2>,2> paired_roster{};
};
struct WorldMaterial {
    std::array<std::uint32_t,kHwSetup> setup{};
    Look look;
    pc_material::AuthoredRaster authored;
    std::optional<std::array<unsigned,4>> atlas_taps;
    pc_material::AlphaRange atlas_alpha;
    std::optional<qmap_alpha_support::Chart> qmap_chart;
    std::shared_ptr<const scene_source::WorldGeometry> qmap_geometry;
    std::unique_ptr<const qmap_alpha_support::LocalCoverage> qmap_support;
    // GPU setup ranges are admitted with the first raster consumer. Source
    // publication and exact material proofs keep only the CPU words above.
    SceneBuffer buffer;
    std::uint32_t setup_words{};
    // Source-pixel constants are only bound for this exact decoded lease.
    SceneBuffer uniform_texel_buffer;
    std::uint32_t uniform_texel_words{};
    std::shared_ptr<DecodedTexture> texture;
    native_image::TextureLease native_image;
    std::shared_ptr<const WorldImage> replacement;
    // Route preconditions of setup, native image and replacement. Those inputs
    // are fixed for a material's lifetime: a changed source builds a new one.
    // resolve_world_texture derives them once, before the first consumer.
    struct Routes {
        bool resolved{};
        bool stock_level_zero{};
        bool repeat_texture{};  // stock decoded view addressed by repeating ST/Q
        bool repeat_modulate{}; // stock owner half of repeat_modulate_material
        bool repeat_over{};     // signed source-over over repeat_texture
        bool repeat_roster{};   // repeat_over with the full RGB mask
        bool covered_repeat{};  // ordered coverage over repeat_texture
    };
    Routes routes;
    // Keep the source and sampled pass layouts resident when a fade crosses
    // a threshold. A changed proof within the same layout keeps its PSOs.
    struct Plans {
        std::array<WorldMaterialPlan,2> variants;
        unsigned current{};
    };
    Plans visual_plans;
    std::unique_ptr<Plans> physical_plans;
    Plans &plans(bool physical) {
        if (!physical)return visual_plans;
        if (!physical_plans) {
            physical_plans=std::make_unique<Plans>();
            if (!authored.pose_dependent())
                physical_plans->variants[0].material=pc_material::compile(authored);
        }
        return *physical_plans;
    }
};
// Immutable descriptors share an append-only storage page. An indirect
// candidate selects its own descriptor; equivalent raster state does not
// require a new bucket just because source sampling/coverage data differ.
// Instances retain the page independently of this bounded weak index.
using WorldMaterialWords=std::array<std::uint32_t,kHwSetup>;
struct WorldMaterialSlot {
    std::weak_ptr<std::remove_pointer_t<At1VkBuffer>> buffer;
    std::uint32_t words{};
};
extern std::map<WorldMaterialWords, WorldMaterialSlot> world_material_buffers;
extern NativeParameterArena<kHwSetup, At1VkBufferUsage_Storage, At1VkMemory_Upload, 1024> world_materials;
extern WorldMaterialWords world_material_cursor;
extern At1VkDevice world_material_device;
// The ordinary Field raster can carry its composed chart in the billboard slot.
inline constexpr unsigned world_field_chart_bit=512u;
inline constexpr unsigned world_model_axes_bit=1024u,world_model_identity_bit=2048u,world_billboard_axes_bit=4096u;
inline constexpr unsigned camera_world_chart_bit=1u,camera_billboard_chart_bit=2u,camera_alternate_axes_bit=4u;
inline constexpr scene_source::Matrix world_chart_identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
struct WorldUniform {
    std::array<float,4> rect{};
    scene_source::Matrix model{},billboard{};
    std::array<float,4> xy_kind{},tint{},uv_transform{};
    std::array<float,3> parameters{};
    std::uint32_t source_count{};
    // Active planes, source corners, auxiliary vec4 offset (clipped polygon
    // or skin prefix), and the immutable geometry's local word offset.
    // Unmodeled billboards can use the third word for constant RGBA.
    std::array<std::uint32_t,4> floor_info{};
    bool operator==(const WorldUniform &other) const {return !std::memcmp(this,&other,sizeof(*this));}
};
static_assert(sizeof(WorldUniform)==kWorldUniformBytes);
extern NativeParameterArena<sizeof(WorldUniform) / sizeof(std::uint32_t), At1VkBufferUsage_Uniform | At1VkBufferUsage_Storage> world_parameters;
class RigidTriangleChart {
    using Matrix=scene_source::Matrix;
    Matrix camera_{},local_{},chart_{};
    bool initialized_{},admitted_{},anchor_only_{};
    static bool ordinary(const Matrix &matrix,bool identity_product=false) {
        for(const auto &column:matrix)for(const auto value:column) {
            const auto magnitude=std::bit_cast<std::uint32_t>(value)&0x7fffffffu;
            if(!magnitude)continue;
            if(identity_product) {
                if(magnitude<0x00800000u || magnitude>=0x7f800000u)return false;
            } else if(magnitude<0x30800000u || magnitude>0x4e800000u)return false;
        }
        return true;
    }
public:
    const Matrix *sample(const Matrix &camera,const Matrix &local,bool anchor_only=false) {
        if(!initialized_ || anchor_only_!=anchor_only || std::memcmp(&camera,&camera_,sizeof(camera)) ||
           std::memcmp(&local,&local_,sizeof(local))) {
            initialized_=true;camera_=camera;local_=local;anchor_only_=anchor_only;
            // With nonzero operands between 2^-30 and 2^30, every product
            // and intermediate sum is normal or zero. The smallest quantum
            // of the rounded products is 2^-83. Device denorm modes agree.
            // The retail map mostly uses identity locals. Its products retain
            // all normal camera exponents, including very small rotations.
            const bool identity_product=local==world_chart_identity;
            admitted_=std::fegetround()==FE_TONEAREST && ordinary(camera,identity_product) &&
                (identity_product || ordinary(local));
            // Billboard axes are already in view space. Transform only the
            // anchor, not the three authored axes.
            if(anchor_only)chart_=local;
            if(admitted_)for(unsigned col=anchor_only ? 3u : 0u;col<4;++col)for(unsigned row=0;row<4;++row) {
                volatile float first=camera[0][row]*local[col][0];
                float sum=first;
                for(unsigned axis=1;axis<4;++axis) {
                    // GLSL model_product marks every multiply and add precise.
                    volatile float term=camera[axis][row]*local[col][axis];
                    sum=sum+term;
                }
                chart_[col][row]=sum;
            }
        }
        return admitted_ ? &chart_ : nullptr;
    }
};

struct WorldCameraUniform {
    scene_source::Matrix view{},projection{};
    bool operator==(const WorldCameraUniform &other) const {return !std::memcmp(this,&other,sizeof(*this));}
};
static_assert(sizeof(WorldCameraUniform)==128);
struct WorldDrawParameters : WorldUniform {
    WorldCameraUniform particle_camera;
    std::array<scene_source::Vector,scene_source::floor_clip_capacity> floor_planes{};
    bool operator==(const WorldDrawParameters &other) const {
        return WorldUniform::operator==(other) && particle_camera==other.particle_camera &&
            !std::memcmp(floor_planes.data(),other.floor_planes.data(),floor_info[0]*sizeof(floor_planes[0]));
    }
};
// Shared by every object that samples this numeric camera and basis. Keep
// the raw 128-byte camera in pose comparisons and particle preparation.
struct WorldRasterCameraUniform {
    WorldCameraUniform source;
    scene_source::Matrix identity_chart{};
    scene_source::Basis projected_axes{};
    std::array<std::uint32_t,4> flags{};
};
static_assert(sizeof(WorldRasterCameraUniform)==kWorldCameraUniformBytes);
static_assert(offsetof(WorldRasterCameraUniform,identity_chart)==128 &&
              offsetof(WorldRasterCameraUniform,projected_axes)==192 &&
              offsetof(WorldRasterCameraUniform,flags)==240);
extern NativeParameterArena<sizeof(WorldRasterCameraUniform) / sizeof(std::uint32_t), At1VkBufferUsage_Uniform | At1VkBufferUsage_Storage> world_cameras;
struct WorldCameraLease {
    WorldCameraUniform state;
    NativeBufferSlice slice;
    std::shared_ptr<std::remove_pointer_t<At1VkDescriptorSet>> group;
    scene_source::Basis axes{};
    unsigned chart_flags{};
    bool share_charts{},alternate_axes{};
};
extern std::array<WorldCameraLease, 8> world_camera_leases;
extern unsigned int next_world_camera;
extern unsigned int last_world_camera;
struct WorldModelUniform {
    std::array<std::uint32_t,4> info{};
    scene_source::Matrix camera{},normal{};
    scene_source::Vector eye{},fog{},clip{},color{};
    std::array<scene_source::Vector,4> coefficients{};
    scene_source::Basis lights{};
    std::array<scene_source::Vector,4> light_color{};
    std::array<scene_source::Matrix,4> blend{};
    bool reads_uv_buffer() const { return (info[3]&0x80000000u)!=0; }
    bool operator==(const WorldModelUniform &other) const {return !std::memcmp(this,&other,sizeof(*this));}
};
static_assert(sizeof(WorldModelUniform)==640);
// Several World instances can sample one camera at the same game time. Only
// its numeric chart feeds P*V; identity, generation and time stay in receipts.
struct SampledModelCamera {
    scene_source::Matrix view{},projection{},product{};
    bool valid{};
    const scene_source::Matrix &get(const scene_source::Camera &camera) {
        if(!valid || std::memcmp(&camera.view,&view,sizeof(view)) ||
           std::memcmp(&camera.projection,&projection,sizeof(projection))) {
            view=camera.view;projection=camera.projection;
            product=scene_camera::multiply(projection,view);
            valid=true;
        }
        return product;
    }
};

extern NativeParameterArena<sizeof(WorldModelUniform) / sizeof(std::uint32_t), At1VkBufferUsage_Uniform> world_models;
inline constexpr unsigned floor_polygon_capacity=scene_source::floor_corner_capacity+scene_source::floor_clip_capacity;
struct FloorCorner {
    scene_source::Vector position,stq;
};
using FloorPolygon=std::array<FloorCorner,floor_polygon_capacity>;
static_assert(sizeof(FloorCorner)==32);
inline constexpr auto floor_polygon_words=sizeof(FloorPolygon)/sizeof(std::uint32_t);
using FloorPolygonWords=std::array<std::uint32_t,floor_polygon_words>;
extern NativeParameterArena<floor_polygon_words, At1VkBufferUsage_Storage> world_floor_polygons;
extern SceneBuffer world_floor_indices;
extern SceneBuffer world_identity_roster;
// Only the operation words are immutable CPU data. UV values can be
// produced by compute and must not be overwritten by a deferred upload.
extern NativeParameterArena<4, At1VkBufferUsage_Uniform> world_uv_operations;
extern NativeParameterArena<4, At1VkBufferUsage_Storage | At1VkBufferUsage_CopySrc> world_uv_constants;
inline void flush_world_parameters() {
    world_materials.flush();
    world_parameters.flush();world_models.flush();world_cameras.flush();world_floor_polygons.flush();
    world_uv_operations.flush();world_uv_constants.flush();
}
extern std::array<NativeParameterArena<4, At1VkBufferUsage_Storage | At1VkBufferUsage_CopySrc, At1VkMemory_Device>, 2> world_uv_values;
struct WorldParameters {
    NativeBufferSlice slice;
    SceneBuffer owner;
    explicit operator bool() const {return bool(owner);}
};
// Source publications share immutable numerical coefficients. The graphics
// owner adds a GPU slice only when a raster consumer selects these exact
// bytes; sampled palettes and encoder-local UV values never enter this lease.
struct WorldProgram {
    const WorldModelUniform state;
    // A model's parts share the full coefficient block and its image key.
    const std::uint64_t content=XXH3_64bits(&state,sizeof(state));
    mutable WorldParameters uniform;
    explicit WorldProgram(WorldModelUniform value) : state(std::move(value)) {}
};
struct WorldFloorClip {
    scene_source::Matrix model;
    std::array<scene_source::Vector,scene_source::floor_clip_capacity> planes;
    unsigned plane_count{},count{};
    WorldParameters polygon;
    WorldUniform raster_state{};
    WorldParameters raster_uniform;

    bool matches(const WorldDrawParameters &state) const {
        return plane_count==state.floor_info[0] &&
            !std::memcmp(&model,&state.model,sizeof(model)) &&
            !std::memcmp(planes.data(),state.floor_planes.data(),plane_count*sizeof(planes[0]));
    }
};
// Only source-visible resident UV leases need deferred destruction.
// A transient sampled encoder value stays entirely on graphics.
extern GraphicsReleaseQueue world_uv_releases;
struct WorldUvNumber {
    unsigned arena{};
    WorldParameters value;
};
struct WorldUvResident final : scene_source::WorldUvLease {
    At1VkDevice device{};
    unsigned arena{};
    WorldParameters value;
    std::shared_ptr<const WorldUvNumber> number;
    std::shared_ptr<const scene_source::WorldUvExpression> sampled_source;
};
extern std::map<std::array<std::uint32_t, 2>, std::weak_ptr<const WorldUvNumber>> world_uv_literals;
extern std::array<std::uint32_t, 2> world_uv_literal_cursor;
extern std::shared_ptr<const WorldProgram> field_model_parameters;
struct WorldPreparedNative;
struct WorldPanoramaSample {
    scene_source::Matrix view,projection;
    std::optional<WorldUniform> panel;
};
struct WorldDrawPreparation {
    // Publication inputs of a pooled instance. Each group resets its readers;
    // an unchanged publication keeps the whole preparation.
    enum Change : unsigned {
        native_inputs=1u,   // scissor, room visibility, target extent: prepared paint
        material_inputs=2u, // material, images, sampled surface, model: and opacity proof
        pose_inputs=4u,     // source pose, motion, geometry, chart: every pose-bound field
        all_inputs=native_inputs|material_inputs|pose_inputs,
    };
    WorldDrawParameters state;
    WorldParameters uniform;
    std::optional<scene_source::Matrix> uploaded_chart;
    std::unique_ptr<WorldPanoramaSample> panorama;
    float uploaded_edge{};
    bool uploaded_field_chart{};
    std::optional<pc_material::Proof> source_pc_proof;
    std::shared_ptr<WorldPreparedNative> prepared_native;
    std::optional<bool> held_local;
    bool pending_source_pose{true};
    void republish(unsigned changes=all_inputs);
};
struct WorldDrawPreparations {
    WorldDrawPreparation visual;
    std::unique_ptr<WorldDrawPreparation> physical;
    // An authored copy may replace its texture, chart or scissor.
    WorldDrawPreparations()=default;
    WorldDrawPreparations(const WorldDrawPreparations &) {}
    WorldDrawPreparations &operator=(const WorldDrawPreparations &) {
        visual={};physical.reset();return *this;
    }
};
// Borrow the selected author's coefficients and the numeric observation.
// Geometry/material/target remain in WorldInstance; a sample cannot replace
// those owners by copying a draw and then restoring selected source fields.
struct SampledWorld {
    const scene_source::WorldDraw &author;
    const scene_source::WorldPose &pose;
    const scene_source::Camera &camera;
    const scene_source::WorldModelState *program;
    const scene_source::Matrix *normal{};
    const scene_source::SkinPalette *skin{};
    bool camera_driven{};
    SampledWorld(const scene_source::WorldDraw &source,const scene_source::WorldPose &value,
                 const scene_source::Camera &view,const scene_source::WorldSample *evaluated=nullptr,
                 const scene_source::WorldMotion *placement=nullptr)
        :author(source),pose(value),camera(view),program(source.program.get()),
         normal(evaluated && evaluated->normal ? &*evaluated->normal : nullptr),
         skin(evaluated ? evaluated->skin.get() : nullptr),
         camera_driven(source.visual || source.visual_updates ||
            (placement ? placement->placement_visual : source.placement_visual) ||
            (placement ? placement->placement_updates : source.placement_updates)) {}
    scene_source::WorldModelSample model() const noexcept {
        scene_source::WorldModelSample result;
        result.program=program;result.camera=camera_driven ? &camera : nullptr;
        result.normal=normal;result.skin=skin;
        return result;
    }
};
struct WorldInstance {
    SceneWorldDraw source;
#ifdef _WIN32
    std::uint64_t player_qa_source{};
#endif
    std::shared_ptr<const WorldMesh> mesh;
    std::shared_ptr<const WorldSkinPrefix> skin_prefix;
    std::shared_ptr<WorldMaterial> material;
    // The paint owns exact sampled color; the cached material owns only its chart.
    SceneColorRead sampled_surface;
    std::shared_ptr<DecodedTexture> texture;
    const std::shared_ptr<DecodedTexture> &sampled_texture() const {
        return texture ? texture : material->texture;
    }
    // Proofs, recording and retained receipts must name the same image.
    const std::shared_ptr<DecodedTexture> &resolved_texture() const {
        return material->replacement ? material->replacement->texture : sampled_texture();
    }
    bool resident_material() const {
        return !sampled_surface && sampled_texture()==material->texture;
    }
    std::array<std::uint32_t,4> scissor{};
    std::shared_ptr<const WorldProgram> program;
    const WorldModelUniform &program_state() const {
        static const WorldModelUniform empty;
        return program ? program->state : empty;
    }
    mutable WorldDrawPreparations preparations;
    WorldDrawPreparation &preparation(bool physical) const {
        if (!physical)return preparations.visual;
        if (!preparations.physical)preparations.physical=std::make_unique<WorldDrawPreparation>();
        return *preparations.physical;
    }
};
void reset_world_preparation(WorldInstance &);

} // namespace live
} // namespace ps2::renderer::gpu::hw
