#ifndef PS2_AT1_GEOMETRY_HPP
#define PS2_AT1_GEOMETRY_HPP
#include <array>
#include <algorithm>
#include <atomic>
#include "at1_room_visibility.hpp"
#include "at1_source_ram_view.hpp"
#include "ps2/ram_address.hpp"
#include "scene_registry_revision.hpp"
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace ps2::renderer { struct State; }
namespace ps2 { struct Cpu; }
namespace ps2::at1_geometry {
// Source-owned world resources use the same ordered renderer owner without
// producing a GIF envelope. The producer completes pending material writes
// before calling this boundary. The callee must retain an owned copy before
// returning; immutable geometry remains shared across source frames.
using WorldSubmit=bool (*)(Cpu &,unsigned,const scene_source::WorldDraw &);
inline std::atomic<WorldSubmit> world_submit{};
// The decoded Shape owns mesh topology. One live node contributes its pose,
// camera, animation and the material/program changes at exact mesh ordinals.
inline constexpr unsigned world_model_block_rows=256;
// ModelRoster and the dynamic Shape writer both split large parts at this
// boundary. Keep only the block's actual storage when a builder overreserved.
template<class Row>
std::vector<Row> seal_model_block(std::vector<Row> rows) {
    if(rows.empty() || rows.size()>world_model_block_rows)throw std::invalid_argument("invalid HiP block extent");
    if(rows.capacity()>world_model_block_rows)
        return {std::make_move_iterator(rows.begin()),std::make_move_iterator(rows.end())};
    return rows;
}
struct WorldModelMeshes {
    struct Mesh {
        std::uint64_t resource;
        std::shared_ptr<const scene_source::WorldGeometry> geometry;
        unsigned primitive;
    };
    static constexpr unsigned capacity=world_model_block_rows;
    const unsigned first;
    const std::uint64_t lifetime;
    const std::vector<Mesh> rows;
    WorldModelMeshes(unsigned start,std::uint64_t version,std::vector<Mesh> input)
        : first(start),lifetime(version),rows(seal_model_block(std::move(input))) {
        if(!lifetime ||
           first>std::numeric_limits<unsigned>::max()-rows.size() ||
           !std::ranges::all_of(rows,[](const Mesh &mesh) {
               return mesh.resource && (!mesh.geometry || scene_source::valid_lease(*mesh.geometry));
           }))throw std::invalid_argument("invalid HiP mesh block");
    }
};
struct WorldModelBatch {
    struct Span {
        unsigned first,end; // first local mesh, exclusive cumulative number of submitted rows
        std::shared_ptr<const scene_source::WorldModelState> program;
        scene_source::WorldMaterialLease material; // first row only
    };
private:
    std::shared_ptr<const WorldModelMeshes> meshes_;
    std::vector<Span> spans_;
    unsigned count_{};
    bool geometry_{},material_only_{},surface_{};
public:
    WorldModelBatch()=default;
    WorldModelBatch(WorldModelBatch &&) noexcept=default;
    WorldModelBatch &operator=(WorldModelBatch &&) noexcept=default;
    WorldModelBatch(std::shared_ptr<const WorldModelMeshes> meshes,unsigned owner,unsigned common,unsigned node,
                   const scene_source::Camera &view,const scene_source::Matrix &pose,
                   std::shared_ptr<const scene_source::WorldAnimation> clip)
        : meshes_(std::move(meshes)),record(owner),attributes(common),joint(node),
          camera(view),model(pose),animation(std::move(clip)) {}
    bool uses(const std::shared_ptr<const WorldModelMeshes> &block) const noexcept {return meshes_==block;}
    unsigned size() const noexcept {return meshes_ ? count_ : 0;}
    bool has_geometry() const noexcept {return geometry_;}
    bool reads_surface() const noexcept {return surface_;}
    bool has_material_only() const noexcept {return material_only_;}
    const std::vector<Span> &spans() const noexcept {return spans_;}
    unsigned record{},attributes{},joint{};
    scene_source::Camera camera;
    scene_source::Matrix model;
    std::shared_ptr<const scene_source::WorldAnimation> animation;

    void append(unsigned ordinal,const std::shared_ptr<const scene_source::WorldModelState> &program,
                const scene_source::WorldMaterialLease &material,unsigned length=1) {
        if(!meshes_ || !length || length>WorldModelMeshes::capacity-count_ || ordinal<meshes_->first)
            throw std::out_of_range("HiP model batch extent");
        const auto local=ordinal-meshes_->first;
        const auto &mesh=meshes_->rows.at(local);
        if(length>meshes_->rows.size()-local || (!mesh.geometry && (length!=1 || !material)))
            throw std::invalid_argument("empty or truncated HiP model run");
        const auto begin=spans_.size()<2 ? 0 : spans_[spans_.size()-2].end;
        if(!spans_.empty() && !material && spans_.back().program==program &&
           spans_.back().first+count_-begin==local) {
            spans_.back().end=count_+length;
        } else {
            // Some standard libraries grow a 211-slot vector to 316. Pin the
            // final reservation to the authenticated 256-row block extent.
            if(spans_.size()==spans_.capacity() && spans_.capacity()>WorldModelMeshes::capacity/2)
                spans_.reserve(WorldModelMeshes::capacity);
            spans_.push_back({local,count_+length,mesh.geometry ? program : nullptr,material});
        }
        surface_|=material.reads_surface();
        count_+=length;
        if(mesh.geometry)geometry_=true;
        else material_only_=true;
    }
    // Only the first row of a span can change the inherited texture binding.
    // Its primitive selects the context independently of the material registers.
    [[nodiscard]] scene_source::WorldDraw binding(const Span &span) const {
        const auto &mesh=meshes_->rows[span.first];
        scene_source::WorldDraw draw;
        draw.material=span.material;
        draw.material_only=!mesh.geometry;
        draw.prim=mesh.primitive|attributes;
        return draw;
    }
    [[nodiscard]] scene_source::WorldDraw operator[](unsigned index) const {
        if(index>=size())throw std::out_of_range("HiP model draw index");
        const auto span=std::upper_bound(spans_.begin(),spans_.end(),index,
            [](unsigned i,const Span &s){return i<s.end;});
        const auto offset=index-(span==spans_.begin() ? 0 : std::prev(span)->end);
        const auto ordinal=span->first+offset;
        const auto &mesh=meshes_->rows[ordinal];
        scene_source::WorldDraw draw;
        draw.resource=mesh.resource;
        draw.instance=(std::uint64_t(record)<<32)|(meshes_->first+ordinal+1);
        draw.lifetime=meshes_->lifetime;
        draw.frame=camera.sample;
        if(!offset)draw.material=span->material;
        if(mesh.geometry) {
            draw.geometry=mesh.geometry;draw.space=scene_source::WorldSpace::world;
            draw.model=model;draw.animation=animation;draw.animation_joint=joint;
            draw.source.version=scene_source::qmap_version;draw.source.kind=scene_source::qmap_quad;
            draw.source.camera=camera;draw.prim=mesh.primitive|attributes;
            draw.program=span->program;
            draw.resolve_joint_model();
        } else draw.material_only=true;
        return draw;
    }
};
using WorldBatchSubmit=bool (*)(Cpu &,unsigned,WorldModelBatch &&);
inline std::atomic<WorldBatchSubmit> world_batch_submit{};
// Unlike a field roster, an ordered World batch can inherit the previous
// material binding or contain material-only rows.
class WorldBatchLease {
public:
    using Draws=std::vector<std::shared_ptr<const scene_source::WorldDraw>>;
    explicit WorldBatchLease(Draws draws,const WorldBatchLease *previous=nullptr,
                             std::shared_ptr<const WorldModelMeshes> mesh_block={})
        : draws_(seal_model_block(std::move(draws))),mesh_block_(mesh_block) {
        const bool prior_valid=previous && previous->draws_.size()==draws_.size() &&
            previous->mesh_block_.lock()==mesh_block;
        for(std::size_t i=0;i<draws_.size();++i) {
            const auto &draw=draws_[i];
            if(draw) {
                surface_|=draw->material.reads_surface();
                if(draw->material || draw->tex0 || draw->image_source || draw->palette_source ||
                   std::ranges::any_of(draw->mip_sources,[](auto x){return bool(x);}))
                    material_rows_.push_back(static_cast<std::uint8_t>(i));
            }
            if(prior_valid && previous->draws_[i]==draw)continue;
            if(!draw || !scene_source::valid(*draw))throw std::invalid_argument("invalid retained World batch");
            if(mesh_block && draw->geometry) {
                // A row declared to derive from a Shape block must name its exact mesh.
                const auto ordinal=std::uint32_t(draw->instance);
                if(ordinal<=mesh_block->first || ordinal-1-mesh_block->first>=mesh_block->rows.size() ||
                   draw->lifetime!=mesh_block->lifetime)
                    throw std::invalid_argument("retained World row has no matching mesh block");
                const auto &mesh=mesh_block->rows[ordinal-1-mesh_block->first];
                if(mesh.resource!=draw->resource || mesh.geometry!=draw->geometry)
                    throw std::invalid_argument("retained World row has different mesh backing");
            }
        }
    }
    bool reads_surface() const noexcept {return surface_;}
    std::span<const std::uint8_t> material_rows() const noexcept {return material_rows_;}
    const Draws &draws() const noexcept {return draws_;}
private:
    Draws draws_;
    std::vector<std::uint8_t> material_rows_;
    bool surface_{};
    // Validation provenance only. Each row already owns its actual mesh.
    std::weak_ptr<const WorldModelMeshes> mesh_block_;
};

using WorldRetainedSubmit=bool (*)(Cpu &,unsigned,const std::shared_ptr<const WorldBatchLease> &,
                                   const scene_source::Camera &,std::uint64_t frame);
inline std::atomic<WorldRetainedSubmit> world_retained_submit{};
using WorldPlacementSubmit=bool (*)(Cpu &,unsigned,
    const std::shared_ptr<const scene_source::WorldDraw> &,
    const std::shared_ptr<const scene_source::Camera> &,bool coalesce);
inline std::atomic<WorldPlacementSubmit> world_placement_submit{};
// A battle actor can append validated, consecutive parts to its current
// ordered marker. Source frame and actor identity are independent of camera.
using WorldOrderedPartSubmit=bool (*)(Cpu &,unsigned actor,
    const std::shared_ptr<const scene_source::WorldDraw> &,
    const std::shared_ptr<const scene_source::Camera> &,std::uint64_t frame);
inline std::atomic<WorldOrderedPartSubmit> world_ordered_part_submit{};
// A retained roster contains validated, complete placements. The producer
// can publish a different camera without rebuilding or copying the roster.
using WorldPlacementRoster=std::vector<std::shared_ptr<const scene_source::WorldDraw>>;
using WorldPlacementBatchSubmit=bool (*)(Cpu &,unsigned,
    const std::shared_ptr<const WorldPlacementRoster> &,
    const std::shared_ptr<const scene_source::Camera> &,std::uint64_t frame);
inline std::atomic<WorldPlacementBatchSubmit> world_placement_batch_submit{};
// Geometry and source order belong to the room lifetime. Rebinding one
// texture publishes only its values; queued draws retain their own version.
struct WorldRoomRoster {
    struct Binding {
        std::uint64_t tex0;
        scene_source::ImageSource image;
        scene_source::PaletteSource palette;
        bool operator==(const Binding &) const =default;
    };
    std::shared_ptr<const scene_source::RoomVisibility> room;
    std::vector<std::optional<Binding>> bindings;

    [[nodiscard]] std::size_t size() const noexcept {return room->size();}
    static scene_source::WorldDraw placement(const scene_source::RoomPlacement &p,const Binding &binding) {
        scene_source::WorldDraw draw;
        draw.geometry=p.mesh.geometry;
        draw.resource=p.mesh.resource;
        draw.lifetime=p.mesh.lifetime;
        draw.instance=p.instance;
        draw.prim=p.primitive;
        draw.source.version=scene_source::qmap_version;
        draw.source.kind=p.kind;
        draw.anchor=p.anchor;
        draw.tint=(draw.tint&0xffffffu)|(unsigned(p.alpha)<<24);
        draw.atlas_cell=p.atlas_cell;
        draw.tex0=binding.tex0;
        draw.image_source=binding.image;
        draw.palette_source=binding.palette;
        return draw;
    }
    [[nodiscard]] scene_source::WorldDraw operator[](std::size_t i) const {
        const auto &p=room->placement(i);
        return placement(p,bindings[p.binding].value());
    }
};
using WorldRoomSubmit=bool (*)(Cpu &,
    const std::shared_ptr<const WorldRoomRoster> &,
    const std::shared_ptr<const scene_source::Camera> &,unsigned,unsigned,const scene_source::WorldRoomView &);
inline std::atomic<WorldRoomSubmit> world_room_submit{};
using WorldActorSubmit=bool (*)(Cpu &,unsigned,const std::shared_ptr<const WorldPlacementRoster> &,
    const std::shared_ptr<const scene_source::Camera> &,std::uint64_t frame,const scene_source::WorldActorPose &);
inline std::atomic<WorldActorSubmit> world_actor_submit{};
using FinishWorldPlacements=void (*)();
inline std::atomic<FinishWorldPlacements> finish_world_placements{};
using WorldMaterial=bool (*)(Cpu &,unsigned,const scene_source::WorldMaterial &);
inline std::atomic<WorldMaterial> world_material{};
using WorldRetire=void (*)(std::uint32_t,unsigned);
inline std::atomic<WorldRetire> world_retire{};
using WorldUvPrepare=bool (*)(Cpu &,unsigned,const std::shared_ptr<scene_source::WorldUvValue> &);
inline std::atomic<WorldUvPrepare> world_uv_prepare{};
inline auto &world_epoch=scene_source::world_epoch;

// CPU ownership of immutable authored meshes. Revisions follow writes to the
// actual source resource, independently of camera, packet, and render frames.
// Ordinary lookups do not read or copy the vertex bytes again.
class WorldResources {
public:
    // The writer and all users of the revision belong to the EE owner.
    // Zero invalidates a lease when its allocation or RAM epoch ends.
    struct InputRevision { std::uint64_t value{1}; };
    // A snapshot is valid only for this allocation and this exact write.
    // Re-reading a dirty but still live input needs no new range binding.
    struct InputSnapshot {
        std::shared_ptr<const InputRevision> revision;
        std::uint64_t sampled{};
        InputSnapshot()=default;
        explicit InputSnapshot(std::shared_ptr<const InputRevision> input):revision(std::move(input)) {
            if(!revision)throw std::runtime_error("Invalid World source range");
            sample();
        }
        bool bound() const noexcept {return revision && revision->value;}
        bool changed() const noexcept {return !bound() || sampled!=revision->value;}
        void sample() noexcept {sampled=revision ? revision->value : 0;}
    };
    struct InputChange { bool pending{}; };
private:
    // A source allocation can have distinct decoded types and input contexts.
    template<class T> inline static const unsigned char type_id_{};
    struct GeometryView {};
    struct MaterialView {};
    template<class T> struct Attachment {};
    template<class T> struct ObservedInput {};
    struct ViewKey {
        const void *type{};
        std::uint64_t context{};
        bool operator==(const ViewKey &) const = default;
        bool operator<(const ViewKey &other) const noexcept {
            return type!=other.type ? std::less<const void *>{}(type,other.type) : context<other.context;
        }
    };
    template<class T> static ViewKey key(std::uint64_t context=0) noexcept {
        return {&type_id_<T>,context};
    }
    struct MaterialRecord final : scene_source::WorldMaterialSource {
        using Decode=std::function<void(scene_source::WorldMaterial &,std::span<const std::uint8_t>)>;
        const std::uint64_t revision;
        const std::vector<std::uint8_t> bytes;
        const Decode decode;
        scene_source::DeferredResult<scene_source::WorldMaterial> result;
        // Decoded static records reference image assets. Screen feedback
        // is supplied separately by the capture author as a concrete lease.
        bool reads_surface() const noexcept override {return false;}
        MaterialRecord(std::uint64_t revision,std::span<const std::uint8_t> input,Decode decode)
            :revision(revision),bytes(input.begin(),input.end()),decode(std::move(decode)) {}
        const scene_source::WorldMaterial &read() const override {
            return result.get([&] {
                scene_source::WorldMaterial out;
                decode(out,bytes);
                out.revision=revision;
                return out;
            });
        }
    };
    struct MaterialOverlay final : scene_source::WorldMaterialSource {
        const std::uint64_t revision;
        const scene_source::WorldMaterialLease parent,child;
        scene_source::DeferredResult<scene_source::WorldMaterial> result;
        bool reads_surface() const noexcept override {return parent.reads_surface() || child.reads_surface();}
        MaterialOverlay(std::uint64_t revision,scene_source::WorldMaterialLease parent,
                        scene_source::WorldMaterialLease child)
            :revision(revision),parent(std::move(parent)),child(std::move(child)) {}
        const scene_source::WorldMaterial &read() const override {
            return result.get([&] {
                const auto &base=*parent;
                const auto &next=*child;
                if(base.values.empty() && !base.image_source && !base.palette_source)return next;
                scene_source::WorldMaterial out;
                out.values=base.values;
                out.values.overlay(next.values);
                const bool replaces_image=next.values.replaces_image();
                out.image_source=next.image_source ? next.image_source :
                    replaces_image ? scene_source::ImageSource{} : base.image_source;
                out.palette_source=next.palette_source ? next.palette_source :
                    replaces_image ? scene_source::PaletteSource{} : base.palette_source;
                out.mip_sources=(next.image_source || replaces_image) ? next.mip_sources : base.mip_sources;
                out.revision=revision;
                return out;
            });
        }
    };
    struct View {
        unsigned bytes{};
        unsigned dirty_first{},dirty_last{};

        bool dirty() const noexcept {return dirty_first<dirty_last;}
        void mark_dirty(unsigned first,unsigned last) noexcept {
            if(input_revision) {
                if(input_revision->value)++input_revision->value;
                std::erase_if(changes,[](const auto &subscriber) {
                    if(auto input=subscriber.lock()) {input->pending=true;return false;}
                    return true;
                });
                return;
            }
            if(dirty())first=std::min(first,dirty_first);
            dirty_first=first;
            dirty_last=std::max(last,dirty_last);
        }
        void mark_clean() noexcept {dirty_first=dirty_last=0;}
        bool matches(std::span<const std::uint8_t> input,std::span<const std::uint8_t> prior) const noexcept {
            return prior.size()==input.size() && (!dirty() ||
                std::memcmp(input.data()+dirty_first,prior.data()+dirty_first,dirty_last-dirty_first)==0);
        }
        bool matches(std::span<const std::uint8_t> input) const noexcept {return matches(input,source);}

        std::vector<std::uint8_t> source;
        std::shared_ptr<const scene_source::WorldGeometry> geometry;
        std::shared_ptr<const MaterialRecord> material;
        std::shared_ptr<const void> object;
        std::vector<std::pair<std::uint32_t,unsigned>> geometry_ranges;
        std::shared_ptr<InputRevision> input_revision;
        std::vector<std::weak_ptr<InputChange>> changes;
        ~View() {
            if(input_revision)input_revision->value=0;
            for(const auto &subscriber:changes)
                if(auto input=subscriber.lock())input->pending=true;
        }
        std::vector<std::weak_ptr<const MaterialOverlay>> material_variants;
    };
    struct Entry {
        unsigned bytes{}; // union of the live views
        std::uint64_t lifetime{};
        std::vector<std::pair<ViewKey,std::unique_ptr<View>>> views;

        auto position(ViewKey key) const noexcept {
            return std::lower_bound(views.begin(),views.end(),key,
                [](const auto &item,ViewKey target){return item.first<target;});
        }
        View *find(ViewKey key) const noexcept {
            const auto it=position(key);
            return it!=views.end() && !(key<it->first) ? it->second.get() : nullptr;
        }
    };
    struct PageEntry {
        std::uint32_t source{};
        std::shared_ptr<Entry> entry;
    };
    static constexpr unsigned cell_shift=8;
    static constexpr unsigned cells_per_page=1u<<(scene_source::world_page_shift-cell_shift);
    static constexpr unsigned linear_page_limit=8;
    struct CellIndex {
        std::array<unsigned,cells_per_page+1> offsets{};
        std::vector<unsigned> members;
        bool dirty{};
    };
    struct Page {
        std::vector<PageEntry> entries;
        std::unique_ptr<CellIndex> index;
    };
    // Sorted entries retain exact source lookup. A cold-built cell index lets
    // small stores visit only local candidates, including long enclosing parts,
    // without walking unrelated meshes or allocating on the notification path.
    // Stable entries survive nested decoders registering child resources.
    std::array<Page,scene_source::world_page_count> pages_;
    const scene_source::WorldWriteObserver observer_;
    std::uint64_t epoch_{}, revision_{}, lifetime_{};

    static unsigned page_at(std::uint32_t address) noexcept {
        return address>>scene_source::world_page_shift;
    }
    static auto position(auto &page,std::uint32_t address) {
        return std::lower_bound(page.begin(),page.end(),address,
            [](const PageEntry &item,std::uint32_t key){return item.source<key;});
    }
    static auto covered_cells(unsigned number,unsigned source,unsigned bytes) noexcept {
        const auto begin=number<<scene_source::world_page_shift;
        const auto end=begin+(1u<<scene_source::world_page_shift);
        return std::pair{(std::max(begin,source)-begin)>>cell_shift,
            (std::min(end,source+bytes)-1-begin)>>cell_shift};
    }
    static unsigned cell_count(unsigned number,unsigned source,unsigned bytes) noexcept {
        if(!bytes)return 0;
        const auto [first,last]=covered_cells(number,source,bytes);
        return last-first+1;
    }
    static void reindex(Page &page,unsigned number) noexcept {
        if(!page.index)return;
        auto &index=*page.index;
        index.offsets.fill(0);
        for(const auto &entry:page.entries) {
            const auto [first,last]=covered_cells(number,entry.source,entry.entry->bytes);
            for(auto cell=first;cell<=last;++cell)++index.offsets[cell+1];
        }
        for(unsigned cell=1;cell<index.offsets.size();++cell)index.offsets[cell]+=index.offsets[cell-1];
        // Membership capacity is reserved before changing source ownership.
        index.members.resize(index.offsets.back());
        auto cursor=index.offsets;
        for(unsigned i=0;i<page.entries.size();++i) {
            const auto &entry=page.entries[i];
            const auto [first,last]=covered_cells(number,entry.source,entry.entry->bytes);
            for(auto cell=first;cell<=last;++cell)index.members[cursor[cell]++]=i;
        }
        index.dirty=false;
    }
    static void update_extent(Page &page,unsigned number,unsigned source,unsigned old_bytes,unsigned new_bytes) noexcept {
        if(!page.index)return;
        const auto previous=cell_count(number,source,old_bytes), count=cell_count(number,source,new_bytes);
        if(previous==count)return;
        // Reserve the exact storage used by the next write before publishing
        // this source. Indexing each intermediate registry would repeatedly
        // walk the same leases during room or model admission.
        auto &index=*page.index;
        index.members.resize(index.members.size()-previous+count);
        index.dirty=true;
    }
    // Exact-address reads dominate a stable scene. Pages still own every lease
    // and index overlapping *writes*. This bounded read cursor never retains an
    // allocation or bypasses its dirty/extent checks. Entries and Views are
    // heap-stable while registered; release and clear discard their cursors.
    struct Cursor {
        std::uint32_t address{};
        Entry *entry{};
        ViewKey key{};
        View *view{};
    };
    static constexpr unsigned cursor_bits=9;
    mutable std::array<Cursor,1u<<cursor_bits> cursors_{};
    Cursor &cursor(std::uint32_t address) const noexcept {
        return cursors_[(address*0x9e3779b9u)>>(32-cursor_bits)];
    }
    Entry *find(std::uint32_t address) const noexcept {
        if(page_at(address)>=pages_.size())return nullptr;
        auto &slot=cursor(address);
        if(slot.address==address && slot.entry)return slot.entry;
        const auto &page=pages_[page_at(address)].entries;
        const auto it=position(page,address);
        if(it==page.end() || it->source!=address)return nullptr;
        slot={address,it->entry.get(),{},nullptr};
        return slot.entry;
    }
    void remove_page(unsigned page,std::uint32_t address) noexcept {
        auto &owner=pages_[page];
        auto &leases=owner.entries;
        const auto it=position(leases,address);
        if(it!=leases.end() && it->source==address) {
            leases.erase(it);
            reindex(owner,page);
        }
        if(observer_ && leases.empty())scene_registry_revision::watch_world_page(page,false);
    }
public:
    explicit WorldResources(scene_source::WorldWriteObserver observer=nullptr) noexcept
        : observer_(observer) {}
    // One EE owner keeps the page registry and its non-owning cursors together.
    WorldResources(const WorldResources &)=delete;
    WorldResources &operator=(const WorldResources &)=delete;
    std::uint64_t lifetime(std::uint32_t source) const noexcept {
        const auto entry=find(ram_address::offset(source));
        return entry ? entry->lifetime : 0;
    }
    void clear() noexcept {
        cursors_.fill({});
        for(unsigned page=0;page<pages_.size();++page) {
            auto &owner=pages_[page];
            if(owner.entries.empty())continue;
            owner.entries.clear();
            if(owner.index){owner.index->members.clear();owner.index->offsets.fill(0);owner.index->dirty=false;}
            if(observer_)scene_registry_revision::watch_world_page(page,false);
        }
        epoch_=world_epoch.load(std::memory_order_acquire);
    }
    void written(std::uint32_t address,unsigned bytes) noexcept {
        const auto begin=ram_address::offset(address);
        const auto end=std::min(std::uint64_t(begin)+bytes,std::uint64_t(ram_address::kSize));
        if(!bytes || begin>=end)return;
        const auto first=page_at(begin),last=page_at(unsigned(end-1));
        for(auto page=first;page<=last;++page) {
            auto &owner=pages_[page];
            const auto &leases=owner.entries;
            if(leases.empty())continue;
            auto visit=[&](const PageEntry &at) {
                const auto source=at.source;
                auto &entry=*at.entry;
                // A bulk write meets each lease at most once.
                if(page!=first && page_at(source)!=page)return;
                for(const auto &[_,value]:entry.views) {
                    auto &view=*value;
                    const auto lo=std::max(begin,source);
                    const auto hi=std::min(end,std::uint64_t(source)+view.bytes);
                    if(lo>=hi)continue;
                    if(view.geometry_ranges.empty()) {
                        view.mark_dirty(lo-source,unsigned(hi-source));
                    } else for(const auto &[at,size]:view.geometry_ranges) {
                        const auto from=std::max(lo,at);
                        const auto to=std::min(hi,std::uint64_t(at)+size);
                        if(from<to)view.mark_dirty(from-source,unsigned(to-source));
                    }
                }
            };
            const auto page_begin=page<<scene_source::world_page_shift;
            const auto cell_first=(std::max(begin,page_begin)-page_begin)>>cell_shift;
            const auto cell_last=(std::min(unsigned(end),page_begin+(1u<<scene_source::world_page_shift))-1-page_begin)>>cell_shift;
            if(!owner.index || cell_last-cell_first>1) {
                // Bulk DMA sees each page lease once; walking cell membership
                // would revisit large model parts in every covered cell.
                for(const auto &item:leases) {
                    if(item.source>=end)break;
                    if(item.source+item.entry->bytes>begin)visit(item);
                }
            } else {
                if(owner.index->dirty)reindex(owner,page);
                const auto &index=*owner.index;
                for(auto cell=cell_first;cell<=cell_last;++cell) {
                    for(auto i=index.offsets[cell];i<index.offsets[cell+1];++i) {
                        const auto &item=leases[index.members[i]];
                        if(item.source>=end)break;
                        if(item.source+item.entry->bytes<=begin ||
                           (cell!=cell_first && item.source<page_begin+(cell<<cell_shift)))continue;
                        visit(item);
                    }
                }
            }
        }
    }
    void release(std::uint32_t address,unsigned bytes) noexcept {
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        const auto begin=ram_address::offset(address);
        if(!bytes || begin==ram_address::kSize)return;
        bytes=std::min(bytes,ram_address::kSize-begin);
        if(const auto retire=world_retire.load(std::memory_order_acquire))retire(begin,bytes);
        const auto end=begin+bytes;
        const auto first=page_at(begin),last=page_at(unsigned(end-1));
        auto owner_first=first,owner_last=last;
        auto extent=[&](const PageEntry &lease) {
            owner_first=std::min(owner_first,page_at(lease.source));
            owner_last=std::max(owner_last,page_at(lease.source+lease.entry->bytes-1));
        };
        for(auto page=first;page<=last;++page) {
            const auto &leases=pages_[page].entries;
            for(const auto &lease:leases) {
                if(lease.source>=end)break;
                if(lease.source+lease.entry->bytes>begin)extent(lease);
            }
        }
        // Retire a source allocation as one index transaction. Long parent
        // resources may begin before or end after the freed block; the exact
        // overlap predicate removes all their page references. Compact and
        // rebuild each affected page once, not once for every child mesh.
        for(auto page=owner_first;page<=owner_last;++page) {
            auto &owner=pages_[page];
            auto &leases=owner.entries;
            if(std::erase_if(leases,[&](const PageEntry &lease) {
                if(lease.source>=end || begin>=lease.source+lease.entry->bytes)return false;
                if(page==page_at(lease.source)) {
                    auto &slot=cursor(lease.source);
                    if(slot.address==lease.source)slot={};
                }
                return true;
            })) {
                reindex(owner,page);
                if(observer_ && leases.empty())scene_registry_revision::watch_world_page(page,false);
            }
        }
    }
    std::uint64_t next_revision() noexcept {return ++revision_;}
    // Observe the exact source ranges which contribute to an owner's value.
    // A shared revision lets all placements of one pose or texture inspect a
    // write once, without the RAM writer visiting every dependent placement.
    template<class T>
    std::shared_ptr<const InputRevision> watch_input(std::uint32_t source,unsigned bytes,
            std::initializer_list<std::pair<std::uint32_t,unsigned>> ranges={},
            const std::shared_ptr<InputChange> &change={}) {
        return watch_input<T>(source,bytes,std::span(ranges.begin(),ranges.end()),change);
    }
    template<class T>
    std::shared_ptr<const InputRevision> watch_input(std::uint32_t source,unsigned bytes,
            std::span<const std::pair<std::uint32_t,unsigned>> ranges,
            const std::shared_ptr<InputChange> &change={}) {
        const auto address=ram_address::offset(source);
        for(const auto &[first,count]:ranges)
            if(first<address || !count || std::uint64_t(first)+count>std::uint64_t(address)+bytes)return {};
        const auto [view,_]=source_view(address,bytes,key<ObservedInput<T>>(bytes));
        if(!view)return {};
        if(!view->input_revision) {
            view->geometry_ranges.assign(ranges.begin(),ranges.end());
            view->input_revision=std::make_shared<InputRevision>();
            view->mark_clean();
        } else if(!std::equal(ranges.begin(),ranges.end(),view->geometry_ranges.begin(),view->geometry_ranges.end())) {
            view->geometry_ranges.assign(ranges.begin(),ranges.end());
            view->mark_dirty(0,bytes);
        }
        if(change) {
            std::erase_if(view->changes,[](const auto &other){return other.expired();});
            if(std::ranges::none_of(view->changes,[&](const auto &other){return other.lock()==change;}))
                view->changes.push_back(change);
        }
        return view->input_revision;
    }
    // An attachment belongs to an existing source allocation, without
    // observing extra bytes or creating another independently retired owner.
    template<class T>
    std::pair<std::shared_ptr<const T>,std::uint64_t> get_attachment(std::uint32_t source,std::uint64_t context) {
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        auto *entry=find(ram_address::offset(source));
        if(!entry)return {};
        const auto id=key<Attachment<T>>(context);
        const auto at=entry->position(id);
        if(at!=entry->views.end() && !(id<at->first))
            return {std::static_pointer_cast<const T>(at->second->object),entry->lifetime};
        auto value=std::make_shared<T>();
        auto view=std::make_unique<View>();
        view->object=value;
        entry->views.emplace(at,id,std::move(view));
        return {std::move(value),entry->lifetime};
    }
    template<class T,class Visit> void visit_attachments(Visit &&visit) const {
        const auto id=key<Attachment<T>>();
        for(unsigned page=0;page<pages_.size();++page) {
            for(const auto &[source,entry]:pages_[page].entries) {
                if(page_at(source)!=page)continue;
                if(const auto *view=entry->find(id))
                    visit(source,*std::static_pointer_cast<const T>(view->object));
            }
        }
    }
    template<class T> std::shared_ptr<const T> find_object(std::uint32_t source,std::uint64_t context=0) {
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        const auto *entry=find(ram_address::offset(source));
        const auto *view=entry ? entry->find(key<T>(context)) : nullptr;
        return view && !view->dirty() ?
            std::static_pointer_cast<const T>(view->object) : std::shared_ptr<const T>{};
    }
    template<class T,class Read,class Decode>
    std::shared_ptr<const T> get_object(std::uint32_t source,unsigned bytes,Read &&read,Decode &&decode,
                                      std::uint64_t context=0) {
        const auto [lease,_]=source_view(source,bytes,key<T>(context));
        if(!lease)return {};
        auto &view=*lease;
        if(!view.dirty() && view.object)return std::static_pointer_cast<const T>(view.object);
        const std::span<const std::uint8_t> input=read();
        if(input.size()!=bytes)return {};
        if(view.object && view.matches(input)) {
            view.mark_clean();return std::static_pointer_cast<const T>(view.object);
        }
        auto value=std::make_shared<T>();
        if(!decode(*value,input))return {};
        view.source.assign(input.begin(),input.end());view.object=value;view.mark_clean();
        return value;
    }
    struct SparseInput {
        unsigned extent{};
        std::vector<unsigned> offsets;
    };
    // Compound records can contain other owners' data, including unresolved
    // guest capture bytes. Keep a packed witness of only the named inputs.
    template<class T,class Read,class Build>
    std::shared_ptr<const T> get_sparse_object(std::uint32_t source,unsigned bytes,Read read,Build build,
                                               std::uint64_t context) {
        source=ram_address::offset(source);
        const auto [view,_]=source_view(source,bytes,key<T>(context));
        if(!view)return {};
        const auto previous=std::static_pointer_cast<const T>(view->object);
        if(previous && !view->dirty())return previous;
        const auto &prior=view->geometry_ranges;
        const auto equal=[&](std::size_t i,unsigned start,unsigned end) {
            start=std::max(start,source+view->dirty_first);
            end=std::min(end,source+view->dirty_last);
            if(start>=end)return true;
            const auto prior_offset=previous->input.offsets[i]+(start-prior[i].first);
            const auto current=read(start,end-start);
            return current.size()==end-start &&
                std::memcmp(current.data(),view->source.data()+prior_offset,current.size())==0;
        };
        if(previous && previous->input.extent==bytes) {
            std::size_t i=0;
            while(i<prior.size() && equal(i,prior[i].first,prior[i].first+prior[i].second))++i;
            if(i==prior.size()) {view->mark_clean();return previous;}
        }
        const auto unchanged=[&](unsigned offset,unsigned length) {
            if(!previous || offset>bytes || length>bytes-offset)return false;
            const auto first=source+offset,end=first+length;
            const auto it=std::lower_bound(prior.begin(),prior.end(),first,
                [](const auto &range,unsigned at){return range.first+range.second<=at;});
            return it!=prior.end() && it->first<=first && end<=it->first+it->second &&
                equal(std::size_t(it-prior.begin()),first,end);
        };
        auto next=std::make_shared<T>();
        decltype(view->geometry_ranges) ranges;
        if(!build(*next,previous,unchanged,ranges))return {};
        std::vector<std::uint8_t> snapshot;
        next->input.extent=bytes;
        next->input.offsets.reserve(ranges.size());
        unsigned end=source,total=0;
        for(const auto &[at,count]:ranges) {
            if(at<end || at>source+bytes || count>source+bytes-at)
                throw std::logic_error("Invalid sparse source range");
            next->input.offsets.push_back(total);
            total+=count;end=at+count;
        }
        snapshot.reserve(total);
        for(const auto &[at,count]:ranges) {
            const auto current=read(at,count);
            if(current.size()!=count)return {};
            snapshot.insert(snapshot.end(),current.begin(),current.end());
        }
        view->geometry_ranges=std::move(ranges);view->source=std::move(snapshot);
        view->object=next;view->mark_clean();
        return next;
    }
    template<class Read,class Decode>
    scene_source::WorldMaterialLease get_material(
            std::uint32_t source,unsigned bytes,Read &&read,Decode &&decode,
            scene_source::WorldMaterialLease parent={},std::uint64_t context=0) {
        static_assert(std::is_void_v<std::invoke_result_t<Decode &,scene_source::WorldMaterial &,std::span<const std::uint8_t>>>);
        const auto [lease,_]=source_view(source,bytes,key<MaterialView>(context));
        if(!lease)return {};
        auto &view=*lease;
        if(view.dirty() || !view.material) {
            const std::span<const std::uint8_t> input=read();
            if(input.size()!=bytes)return {};
            if(!view.material || !view.matches(input,view.material->bytes)) {
                view.material=std::make_shared<const MaterialRecord>(++revision_,input,std::forward<Decode>(decode));
                view.material_variants.clear();
            }
            view.mark_clean();
        }
        if(!parent)return view.material;
        std::erase_if(view.material_variants,[](const auto &ref){return ref.expired();});
        for(const auto &ref:view.material_variants)
            if(auto overlay=ref.lock();overlay && overlay->parent==parent)return overlay;
        auto overlay=std::make_shared<const MaterialOverlay>(++revision_,std::move(parent),view.material);
        view.material_variants.push_back(overlay);
        return overlay;
    }
    template<class Read,class Resolve>
    std::shared_ptr<const scene_source::WorldGeometry> get_geometry(
            std::uint32_t source,unsigned bytes,Read &&read,Resolve &&resolve,std::uint64_t context=0) {
        const auto lease=source_view(source,bytes,key<GeometryView>(context)).first;
        if(!lease)return {};
        auto &view=*lease;
        if(!view.dirty() && view.geometry)return view.geometry;
        const std::span<const std::uint8_t> input=read();
        if(input.size()!=bytes)return {};
        if(view.geometry && view.matches(input)) {
            view.mark_clean();return view.geometry;
        }
        auto geometry=resolve(input);
        if(!geometry || !scene_source::valid(*geometry))return {};
        view.source.assign(input.begin(),input.end());
        view.geometry=std::move(geometry);view.mark_clean();
        return view.geometry;
    }
    template<class Read,class Decode>
    std::shared_ptr<const scene_source::WorldGeometry> get(
            std::uint32_t source,unsigned bytes,Read &&read,Decode &&decode) {
        return get_geometry(source,bytes,std::forward<Read>(read),[&](auto input)
                ->std::shared_ptr<const scene_source::WorldGeometry> {
            auto geometry=std::make_shared<scene_source::WorldGeometry>();
            if(!decode(*geometry,input))return {};
            geometry->revision=next_revision();
            return geometry;
        });
    }
private:
    std::pair<View *,std::uint64_t> source_view(std::uint32_t source,unsigned bytes,ViewKey id) {
        const auto address=ram_address::offset(source);
        if(!bytes || address==ram_address::kSize || bytes>ram_address::kSize-address)return {};
        if(epoch_!=world_epoch.load(std::memory_order_acquire))clear();
        const auto first=page_at(address);
        auto &page=pages_[first].entries;
        auto *known=find(address);
        auto &slot=cursor(address);
        auto *view=known ? (slot.key==id ? slot.view : known->find(id)) : nullptr;
        if(view && view->bytes==bytes) {
            slot.key=id;slot.view=view;
            return {view,known->lifetime};
        }

        const auto entry=known ? position(page,address)->entry : std::make_shared<Entry>();
        auto extent=std::max(bytes,entry->bytes);
        if(view && view->bytes==entry->bytes && bytes<entry->bytes) {
            extent=bytes;
            for(const auto &[_,other]:entry->views)
                if(other.get()!=view)extent=std::max(extent,other->bytes);
        }
        const auto prior_last=known ? page_at(address+entry->bytes-1) : first;
        const auto last=page_at(address+extent-1);

        // Reserve before changing membership so allocation failure retains the
        // old extent. Heap-owned views remain stable across nested decoders.
        for(auto page_index=first;page_index<=last;++page_index) {
            auto &owner=pages_[page_index];
            auto &leases=owner.entries;
            if((!known || page_index>prior_last) && leases.size()==leases.capacity())
                leases.reserve(2*leases.capacity()+1);
            if(!owner.index) {
                // Sparse pages are cheaper to visit in address order. Start
                // indexing once this page owns enough overlapping candidates.
                if(leases.size()<linear_page_limit)continue;
                auto index=std::make_unique<CellIndex>();
                unsigned members=0;
                for(const auto &lease:leases)
                    members+=cell_count(page_index,lease.source,lease.entry->bytes);
                index->members.reserve(members+cells_per_page);
                index->members.resize(members);
                index->dirty=true;
                owner.index=std::move(index);
            }
            auto &members=owner.index->members;
            if(members.size()+cells_per_page>members.capacity())
                members.reserve(2*members.capacity()+cells_per_page);
        }
        if(!view) {
            auto value=std::make_unique<View>();
            view=value.get();
            entry->views.emplace(entry->position(id),id,std::move(value));
        }
        const auto insert=[&](unsigned page_index) {
            auto &owner=pages_[page_index];
            auto &leases=owner.entries;
            const bool untracked=leases.empty();
            const auto at=position(leases,address);
            leases.insert(at,PageEntry{address,entry});
            update_extent(owner,page_index,address,0,extent);
            if(observer_ && untracked)scene_registry_revision::watch_world_page(page_index,true);
        };
        // All potentially throwing reservations and view allocation completed
        // above. Refresh every retained page as well as newly covered pages:
        // growth/shrink within one page also changes its interval bound.
        const auto previous_extent=entry->bytes;
        entry->bytes=extent;
        if(!known) {
            entry->lifetime=++lifetime_;
            if(observer_)scene_source::world_write_observer.store(observer_,std::memory_order_relaxed);
            insert(first);
        }
        if(known && previous_extent!=extent)for(auto page_index=first;page_index<=std::min(last,prior_last);++page_index) {
            update_extent(pages_[page_index],page_index,address,previous_extent,extent);
        }
        for(auto page_index=prior_last+1;page_index<=last;++page_index)insert(page_index);
        for(auto page_index=last+1;page_index<=prior_last;++page_index)remove_page(page_index,address);
        view->bytes=bytes;
        view->dirty_first=0;
        view->dirty_last=bytes;
        slot={address,entry.get(),id,view};
        return {view,entry->lifetime};
    }
};
inline void world_resource_written(std::uint32_t address,unsigned bytes);
inline WorldResources world_resources{world_resource_written};
inline void world_resource_written(std::uint32_t address,unsigned bytes) {
    world_resources.written(address,bytes);
}
// The SDK free owner supplies the actual chunk extent before coalescing.
// Native meshes are retired with that allocation, including same-address
// reuse whose source bytes happen to be identical.
inline void world_allocation_freed(std::uint32_t allocation,::at1::source_ui::SourceRamView ram) {
    const auto address=ram_address::offset(allocation);
    if(address==ram_address::kSize || address<8 || address>ram.size() || ram.size()-address<4)return;
    const auto bytes=ram.u32(address-4)&~1u;
    if(bytes<8 || bytes>ram.size()-(address-8))return;
    ram_revision::written(address-8,bytes);
    world_resources.release(address-8,bytes);
}
} // namespace ps2::at1_geometry
#endif // PS2_AT1_GEOMETRY_HPP
