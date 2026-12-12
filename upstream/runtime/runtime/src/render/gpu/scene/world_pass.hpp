#pragma once

#include "world_commands.hpp"
#include <cstdlib>
#include <string_view>

namespace ps2::renderer::gpu::hw {
namespace live {


// Preserve the two original Field matrix groupings: P*(V*M) for World
// space, and P*basis(V*anchor) followed by M*local for billboards. The
// independently certified products also cache consecutive shared inputs.
class FieldProjectionChart {
    RigidTriangleChart view_,projection_;
public:
    const scene_source::Matrix *sample(const WorldUniform &state,const scene_source::Camera &camera) {
        const bool billboard=(unsigned(state.xy_kind[2])&1u)==0;
        const auto *basis=view_.sample(camera.view,billboard ? state.billboard : state.model,billboard);
        return basis ? projection_.sample(camera.projection,*basis) : nullptr;
    }
};
inline bool camera_chart_enabled() {
    static const bool enabled=[] {
        const auto *value=std::getenv("AT1_VK_CAMERA_CHART");
        return !value || std::string_view(value)!="0";
    }();
    return enabled;
}
inline bool field_chart_enabled() {
    static const bool enabled=[] {
        const auto *value=std::getenv("AT1_VK_FIELD_CHART");
        return !value || std::string_view(value)!="0";
    }();
    return enabled;
}
// Different meshes can refer to the same local position in the same chart.
// Cache only quantities determined by these two inputs. A collision replaces
// its entry and leaves coordinate, material and submission order unchanged.
struct PackedCorner {
    rigid_math::ProjectedCorner bounds{};
    std::array<std::uint32_t,3> codes{};
    bool valid{},certified{};
};
class ProjectionCache {
    struct Slot {
        std::array<std::uint32_t,3> xyz{};
        std::uint32_t generation{};
        PackedCorner projection;
    };
    static constexpr unsigned slot_count=2048;
    std::vector<Slot> slots_;
    scene_source::Matrix chart_{};
    std::uint32_t generation_{};
public:
    void begin(const scene_source::Matrix &chart) {
        if (!generation_ || std::memcmp(&chart,&chart_,sizeof(chart))) {
            chart_=chart;
            if (++generation_==0) {
                slots_.clear();
                ++generation_;
            }
            if (slots_.empty()) slots_.resize(slot_count);
        }
    }
    const PackedCorner &project(const scene_source::Vector &v) {
        std::array<std::uint32_t,3> xyz;
        std::memcpy(xyz.data(),v.data(),sizeof(xyz));
        auto &slot=slots_[XXH32_position(xyz)%slot_count];
        if (slot.generation!=generation_ || slot.xyz!=xyz) {
            slot.xyz=xyz;
            slot.generation=generation_;
            auto &p=slot.projection;
            p.valid=rigid_math::projected_corner(chart_,v,p.bounds);
            p.certified=p.valid && rigid_math::packed_position(p.bounds,p.codes);
        }
        return slot.projection;
    }
};

// CPU rows are immutable recipes, independently retained by pending draws.
// GPU residency belongs to an ordered compatible run, not an individual mesh:
// a changed roster therefore still paints one contiguous range per bucket.
class PreparedVertexCache {
    using Index=std::uint16_t;
    // A repeating 1,100-instance source must survive one complete traversal
    // in both the probation FIFO and the active LRU. The byte cap still
    // limits larger geometry independently of the number of row recipes.
    static constexpr Index capacity=2048,bucket_count=1024,none=capacity;
public:
    struct Key {
        scene_source::Matrix chart;
        scene_source::Vector clip,color; // color only for programs 9 and 10
        std::uint64_t revision,variant;
        std::uint32_t program,si,flags,size,texel,smooth;
        bool operator==(const Key &other) const {return !std::memcmp(this,&other,sizeof(*this));}
    };
    static_assert(sizeof(Key)==sizeof(scene_source::Matrix)+2*sizeof(scene_source::Vector)+16+24);
    struct Entry {
        std::weak_ptr<const WorldMesh> mesh;
        Key key{};
        std::shared_ptr<PreparedWorldRows> rows;
        std::size_t retained{};
        std::uint64_t used{},hash{};
        Index hash_previous=none,hash_next=none,previous=none,next=none;
        bool valid{};
    };
private:
    static constexpr std::size_t retained_limit=32ull<<20;
    // A changed camera normally produces a one-use key. Do not expand and
    // certify all its triangles on the CPU merely to discover that the rows
    // never recur. This bounded probation table owns no geometry or pages;
    // cold keys keep the ordinary GPU vertex route and cannot evict useful
    // prepared rows. All slots share one FIFO: a crowded hash bucket must
    // not reject a recurring mesh forever while other buckets are empty.
    // The intrusive index owns no allocations or geometry. A full hash
    // collision can only admit extra preparation, never reuse another key.
    struct Observation {
        std::uint64_t hash{},recording{};
        Index previous=none,next=none;
    };
    std::array<Observation,capacity> observations_{};
    std::array<Index,capacity> observation_buckets_=[] {
        std::array<Index,capacity> heads;heads.fill(none);return heads;
    }();
    Index next_observation_{};
    std::unique_ptr<Entry[]> entries_;
    std::array<Index,bucket_count> buckets_;
    Index free_{},newest_=none,oldest_=none;
    std::size_t retained_{};
    std::uint64_t serial_{},row_identity_{};
    static Index bucket(std::uint64_t hash) { return (hash^(hash>>32))%bucket_count; }
    bool recurring(std::uint64_t hash,std::uint64_t recording) {
        assert(recording);
        const auto head=(hash^(hash>>32))%observation_buckets_.size();
        for(auto index=observation_buckets_[head];index!=none;index=observations_[index].next) {
            auto &seen=observations_[index];
            if(seen.hash==hash) {
                const bool repeated=seen.recording!=recording;
                seen.recording=recording;
                return repeated;
            }
        }
        const auto index=next_observation_;
        next_observation_=(index+1)%observations_.size();
        auto &slot=observations_[index];
        if(slot.recording) {
            const auto prior=(slot.hash^(slot.hash>>32))%observation_buckets_.size();
            if(slot.previous!=none)observations_[slot.previous].next=slot.next;
            else observation_buckets_[prior]=slot.next;
            if(slot.next!=none)observations_[slot.next].previous=slot.previous;
        }
        slot={hash,recording,none,observation_buckets_[head]};
        if(slot.next!=none)observations_[slot.next].previous=index;
        observation_buckets_[head]=index;
        return false;
    }
    void unlink_recent(Index index) {
        auto &entry=entries_[index];
        if(entry.previous!=none)entries_[entry.previous].next=entry.next;
        else newest_=entry.next;
        if(entry.next!=none)entries_[entry.next].previous=entry.previous;
        else oldest_=entry.previous;
        entry.previous=entry.next=none;
    }
    void link_recent(Index index) {
        auto &entry=entries_[index];
        entry.previous=none;entry.next=newest_;
        if(newest_!=none)entries_[newest_].previous=index;
        else oldest_=index;
        newest_=index;
    }
    void unlink(Index index) {
        auto &entry=entries_[index];
        if(entry.hash_previous!=none)entries_[entry.hash_previous].hash_next=entry.hash_next;
        else buckets_[bucket(entry.hash)]=entry.hash_next;
        if(entry.hash_next!=none)entries_[entry.hash_next].hash_previous=entry.hash_previous;
        entry.hash_previous=entry.hash_next=none;
        unlink_recent(index);
    }
    void discard(Index index) {
        unlink(index);
        auto &entry=entries_[index];
        retained_-=entry.retained;entry=Entry{};
        entry.hash_next=free_;free_=index;
    }
    void touch(Index index) {
        if(newest_!=index) {unlink_recent(index);link_recent(index);}
    }
    void evict_resident() {
        auto &pages=LV.world_vertex_pages;
        const auto oldest=std::ranges::min_element(pages.resident,{},&WorldVertexPages::Resident::used);
        pages.resident_bytes-=oldest->capacity;
        pages.resident.erase(oldest);
    }
    void trim() {
        auto &pages=LV.world_vertex_pages;
        while(!pages.resident.empty() && retained_+pages.run_bytes+pages.resident_bytes>retained_limit)
            evict_resident();
        while(retained_+pages.run_bytes>retained_limit) {
            assert(oldest_!=none);
            discard(oldest_);
        }
    }

    bool promote(std::size_t slot) {
        auto &pages=LV.world_vertex_pages;
        auto &publication=pages.publications[slot];
        if(!pages.writable[slot] || !publication.bytes)return false;
        const auto required=retained_+pages.run_bytes+publication.capacity;
        if(required>retained_limit)return false;
        while(required+pages.resident_bytes>retained_limit)evict_resident();
        // Copy the owner before removing the writable slot. An allocation
        // failure leaves its sealed publication available for another try.
        pages.resident.push_back({pages.writable[slot],publication.generation,publication.capacity,++serial_});
        pages.resident_bytes+=publication.capacity;++pages.promotions;
        pages.writable[slot].reset();publication={};
        return true;
    }
    NativeBufferSlice reuse(const WorldVertexPages::Receipt &receipt,ReplayParameterSlab &recording,
                            bool recurring) {
        if(!receipt.generation)return {};
        auto &pages=LV.world_vertex_pages;
        const auto reused=[&](At1VkBuffer buffer) {
            pages.reused_bytes+=receipt.size;
            return NativeBufferSlice{buffer,receipt.offset,receipt.size};
        };
        // A recording can use its own unsealed rows without pinning a page.
        // Repeated keys at a new camera time are not cross-frame recurrence.
        if(const auto slice=recording.reuse(receipt);slice.buffer)return reused(slice.buffer);
        for(auto &page:pages.resident)if(page.generation==receipt.generation) {
            page.used=++serial_;
            return reused(page.storage.get());
        }
        for(std::size_t i=0;i<pages.writable.size();++i) {
            const auto &publication=pages.publications[i];
            if(publication.generation!=receipt.generation || receipt.offset>publication.bytes ||
               receipt.size>publication.bytes-receipt.offset)continue;
            if(!recurring)return reused(pages.writable[i].get());
            if(promote(i))return reused(pages.resident.back().storage.get());
        }
        return {};
    }
public:
    struct Usage {std::uint64_t cpu_bytes,resident_bytes,run_bytes,resident_pages,promotions,reused_bytes;};
    Usage usage() const {
        const auto &pages=LV.world_vertex_pages;
        return {retained_,pages.resident_bytes,pages.run_bytes,pages.resident.size(),pages.promotions,pages.reused_bytes};
    }
    // Only repeated observations admit a miss. Its old rows may be rewritten
    // only when no queued run still owns them. A cold result is not a cached
    // rejection: the same exact key can enter on a later recording.
    std::pair<Entry *,bool> lookup(const std::shared_ptr<const WorldMesh> &mesh,const Key &key,
                                   std::uint64_t recording) {
        const auto hash=XXH3_64bits(&key,sizeof(key)) ^
            (reinterpret_cast<std::uintptr_t>(mesh.get())*0x9e3779b97f4a7c15ull);
        const auto head=bucket(hash);
        Index index=entries_ ? buckets_[head] : none;
        for(;index!=none;index=entries_[index].hash_next) {
            auto &entry=entries_[index];
            if(entry.hash==hash && entry.key==key && !entry.mesh.owner_before(mesh) && !mesh.owner_before(entry.mesh)) {
                touch(index);
                if(entry.used) {
                    entry.used=++serial_;
                    return {&entry,true};
                }
                break; // a previous failed build must retry, not cache failure
            }
        }
        if(index==none) {
            if(!recurring(hash,recording))return {nullptr,false};
            if (!entries_) {
                entries_=std::make_unique<Entry[]>(capacity);
                buckets_.fill(none);
                for(Index i=0;i<capacity;++i)entries_[i].hash_next=i+1;
            }
            if(free_!=none) {index=free_;free_=entries_[index].hash_next;}
            else {index=oldest_;unlink(index);}
            auto &entry=entries_[index];
            entry.mesh=mesh;entry.key=key;entry.hash=hash;
            entry.hash_previous=none;entry.hash_next=buckets_[head];
            if(entry.hash_next!=none)entries_[entry.hash_next].hash_previous=index;
            buckets_[head]=index;link_recent(index);
        }
        auto &entry=entries_[index];
        // Keep the slot indexed while filling it, but publish readiness only
        // in retain(). Allocation/build exceptions therefore leave a retryable
        // key and never put one slot in both the free and active lists.
        entry.used=0;entry.valid=false;
        if(!entry.rows || entry.rows.use_count()!=1)entry.rows=std::make_shared<PreparedWorldRows>();
        if(!(entry.rows->identity=++row_identity_))throw std::runtime_error("Prepared row identity exhausted");
        return {&entry,false};
    }
    // The exact ordered IDs include duplicate meshes. Material bindings and
    // rotating uniform offsets bound a run but do not identify its row bytes.
    template<class Input>
    NativeBufferSlice upload(std::size_t count,const Input &input,std::uint64_t hash=0,std::uint64_t bytes=0) {
        assert(count);
        auto &recording=*input(0).recording;
        // The source recorder already accumulated these facts while forming
        // the run. Standalone callers can supply only their ordered inputs.
        if(!bytes) {
            hash=14695981039346656037ull;
            for(std::size_t i=0;i<count;++i) {
                const auto &value=input(i);
                assert(value && value.recording==&recording);
                hash=(hash^value.rows->identity)*1099511628211ull;
                bytes+=value.rows->bytes();
            }
        }
        assert(recording.fits_page(bytes));
        auto &pages=LV.world_vertex_pages;
        auto *set=pages.runs.data()+((hash^(hash>>32))%WorldVertexPages::run_sets)*WorldVertexPages::run_ways;
        auto *entry=set;
        bool hit=false;
        for(unsigned i=0;i<WorldVertexPages::run_ways;++i) {
            auto &candidate=set[i];
            if(candidate.used && candidate.rows.size()==count) {
                bool equal=true;
                for(std::size_t j=0;j<count && equal;++j)equal=candidate.rows[j]==input(j).rows->identity;
                if(equal) {entry=&candidate;hit=true;break;}
            }
            if(!candidate.used || (entry->used && candidate.used<entry->used))entry=&candidate;
        }
        const bool recurring=hit && entry->recording!=recording.recording();
        if(hit) {
            if(const auto slice=reuse(entry->upload,recording,recurring);slice.buffer) {
                entry->used=++serial_;entry->recording=recording.recording();
                return slice;
            }
        } else {
            const auto old=entry->rows.capacity()*sizeof(std::uint64_t);
            entry->rows.resize(count);
            pages.run_bytes=pages.run_bytes-old+entry->rows.capacity()*sizeof(std::uint64_t);
            for(std::size_t i=0;i<count;++i)entry->rows[i]=input(i).rows->identity;
            entry->upload={};entry->used=0;
            trim();
        }
        const auto slice=recording.append(bytes,bytes,[&](std::byte *out) {
            for(std::size_t i=0;i<count;++i) {
                const auto &rows=*input(i).rows;
                std::memcpy(out,rows.vertices.data(),rows.bytes());out+=rows.bytes();
            }
        });
        entry->upload=recording.receipt(slice);entry->used=++serial_;entry->recording=recording.recording();
        if(recurring)recording.mark_reused();
        return slice;
    }
    void promote_ready() {
        auto &pages=LV.world_vertex_pages;
        for(std::size_t i=0;i<pages.writable.size();++i)
            if(pages.publications[i].reused)promote(i);
    }
    // Cached CPU capacities, ordered-ID capacities and actual immutable GPU
    // page allocations share one budget. Pending/GPU readers own live inputs
    // independently through cancellation or their last submission fence.
    void retain(Entry &entry) {
        const auto bytes=entry.rows->vertices.capacity()*sizeof(PairedWorldVertex);
        retained_=retained_-entry.retained+bytes;entry.retained=bytes;
        entry.used=++serial_;
        trim();
    }
};
inline PreparedVertexCache &prepared_world_vertices() {
    // Like LV, this cache follows the quiescent renderer owner when it moves
    // between the graphics and SDL threads. IDs and the budget share its scope.
    static PreparedVertexCache cache;
    return cache;
}

struct VisualWorldUploads {
    const bool can_project=rigid_math::projection_environment();
    ProjectionCache projections;
    ReplayParameterSlab poses,vertices;
    struct SourceCorner : PackedCorner {
        std::array<float,3> stq;
        scene_source::Vector color;
        std::uint32_t rgba{};
        bool colored{};
    };
    std::vector<SourceCorner> projected;
    struct SourceTriangle {
        std::array<unsigned,3> corners;
        unsigned control;
    };
    std::vector<SourceTriangle> visible_triangles;
    // Only these sampled values and image bindings reach the paired stages.
    // Keep their floating-point bit patterns, including signed zeros and NaNs.
    struct PreparedUniforms {
        scene_source::Matrix chart;
        scene_source::Vector rect,tint,uv_transform,clip,gain,eye;
        std::array<float,2> xy;
        std::array<std::uint32_t,4> info;
        bool operator==(const PreparedUniforms &other) const {return !std::memcmp(this,&other,sizeof(*this));}
    };
    PreparedUniforms last_vertex_uniforms{};
    SceneBindingKey last_vertex_resources{};
    SceneBindings vertex_bindings;
    At1VkDescriptorSet last_vertex_group{};
    std::array<std::uint32_t,2> last_vertex_offsets{};

    // A draw without sampled surface inputs binds only resident pages and
    // its material image. Its group persists across recordings; the leased
    // last group survives eviction or texture retirement until replaced.
    void bind_vertices(WorldPaint &paint,const SceneBindingKey &key,const WorldUniform &view,
            const scene_source::Matrix &chart,const WorldModelUniform &model,
            const std::shared_ptr<DecodedTexture> *persistent_texture) {
        const PreparedUniforms uniforms{chart,view.rect,view.tint,view.uv_transform,model.clip,model.color,model.eye,
            {view.xy_kind[0],view.xy_kind[1]},model.info};
        SceneBindingKey resources{};
        resources.setup=key.setup;resources.arena=key.arena;resources.image=key.image;resources.sampler=key.sampler;
        resources.uv_left=key.uv_left;
        if (!last_vertex_group || !(last_vertex_uniforms==uniforms) || !(resources==last_vertex_resources)) {
            auto full=key;
            full.setup_offset=0;full.setup_size=AT1_VK_WHOLE_SIZE;
            // Vertex addresses and fragment setup offsets select immutable
            // rows in their resident pages; neither depends on this pose's
            // source mesh offset.
            bool hit=false;
            const auto create=[&]{return create_scene_material_group(full);};
            const auto group=persistent_texture ? world_vertex_bindings().get(full,*persistent_texture,create,hit) :
                vertex_bindings.get(full,create,hit);
            if (!group)throw std::runtime_error("Cannot bind prepared World vertices");
            at1VkDescriptorSetAddRef(group);
            if (last_vertex_group) at1VkDescriptorSetRelease(last_vertex_group);
            last_vertex_group=group;
            last_vertex_uniforms=uniforms;last_vertex_resources=resources;last_vertex_offsets=paint.material_offsets;
        }
        paint.material=last_vertex_group;paint.material_offsets=last_vertex_offsets;
    }

    SceneBindings materials;
    unsigned prepared_worlds{};
    std::int64_t time_ns{};
    WorldUvSamples uv_samples;
    RigidTriangleChart triangle_chart;
    FieldProjectionChart field_chart;
    bool precompose_field=field_chart_enabled();
    bool precompose_camera=camera_chart_enabled();

    PreparedVertexCache &prepared=prepared_world_vertices();

    // Equal sampled programs share the same dynamic offset in consecutive draw buckets.
    // The upload page stays reserved until this encoder retires.
    WorldModelUniform last_program{};
    NativeBufferSlice last_program_slice;

    NativeBufferSlice sampled_program(const WorldModelUniform &program) {
        if (!last_program_slice.buffer || program!=last_program) {
            last_program_slice=poses.append(program);
            std::memcpy(&last_program,&program,sizeof(program));
        }
        return last_program_slice;
    }

    VisualWorldUploads(At1VkDevice device,At1VkEncoder encoder,
                       std::int64_t game_time_ns)
        : poses(device,encoder,At1VkBufferUsage_Uniform|At1VkBufferUsage_Storage,LV.world_sample_pose_pages,"replay world uniform"),
          vertices(device,encoder,At1VkBufferUsage_Vertex,LV.world_vertex_pages.writable,"prepared World vertices",&LV.world_vertex_pages),
          time_ns(game_time_ns) {}
    VisualWorldUploads(const VisualWorldUploads &)=delete;
    ~VisualWorldUploads() { if (last_vertex_group) at1VkDescriptorSetRelease(last_vertex_group); }

    PreparedWorldInput prepare_vertices(const WorldInstance &node,const scene_source::Matrix &chart,
            const WorldModelUniform &model,std::uint32_t setup_words,const std::uint32_t *setup,bool uniform_texel) {
        const auto &geometry=*node.mesh->source;
        const auto emitted=std::uint64_t(node.mesh->rigid_triangles)*3u;
        if (!can_project || !emitted || !vertices.fits_page(emitted*sizeof(PairedWorldVertex)) ||
            !vertices.fits_page(std::uint64_t(geometry.count)*sizeof(SourceCorner))) return {};
        const auto program=model.info[0];
        std::uint32_t size=setup[15]&65535u,texel=setup[54];
        bool solid=setup[53]==3u;
        if (uniform_texel) {
            const auto &image=*node.material->texture;
            solid=image.alpha.known && image.alpha.minimum==image.alpha.maximum;
            texel=*image.uniform_rgb_texel;
        }
        if (solid) size|=65536u;
        PreparedVertexCache::Key key{};
        key.chart=chart;key.clip=model.clip;
        if (program==9 || program==10) key.color=model.color;
        key.revision=geometry.revision;key.variant=geometry.variant;
        key.program=program;key.size=size;key.texel=texel;key.smooth=setup[0]&1u;
        key.si=0x20000000u|setup_words|((setup[41]&1048576u) ? 0x80000000u : 0u);
        key.flags=unsigned(program==6 || program==9)*4u |
            unsigned((setup[0]&(64u|1u))==(64u|1u) && (setup[7]&7u)>1u)*16u |
            unsigned(program==7 || program==10)*256u |
            unsigned((setup[0]&2u)!=0)*512u;
        auto [entry,hit]=prepared.lookup(node.mesh,key,vertices.recording());
        if(!entry)return {};
        if(!hit) {
            entry->valid=build_vertices(node,key,entry->rows->vertices);
            if(!entry->valid)entry->rows->vertices.clear();
        }
        const auto rows=entry->valid ? entry->rows : nullptr;
        if(!hit)prepared.retain(*entry);
        return rows ? PreparedWorldInput{rows,&vertices,vertices.plan(rows->bytes())} : PreparedWorldInput{};
    }

    // Every input besides the resident mesh is read from key.
    bool build_vertices(const WorldInstance &node,const PreparedVertexCache::Key &key,
            std::vector<PairedWorldVertex> &rows) {
        const auto &geometry=*node.mesh->source;
        const auto program=key.program;
        const bool smooth=key.smooth;
        const auto si=key.si,flags=key.flags,size=key.size,texel=key.texel;
        projections.begin(key.chart);
        projected.resize(geometry.count);
        for (unsigned i=0;i<geometry.count;++i) {
            auto &entry=projected[i];const auto source=geometry.vertex(i);
            auto local=source.local;local[3]=1.f;
            entry.stq={source.uv[0],source.uv[1],source.q};entry.color=source.extra;
            entry.colored=false;
            static_cast<PackedCorner &>(entry)=projections.project(local);
        }
        const auto topology=world_index_pattern(geometry.topology);
        const auto color_vertex=[&](unsigned index) {
            auto &entry=projected[index];
            if(entry.colored) return true;
            const auto &source=entry.color;
            std::uint32_t rgba=0;
            for (unsigned channel=0;channel<4;++channel) {
                const float value=source[channel];
                auto code=rigid_math::model_fixed<0>(value);
                if ((program==9 || program==10) && key.color[channel]!=1.f) {
                    const auto product=rigid_math::mul(rigid_math::point(value),rigid_math::point(key.color[channel]));
                    if (!rigid_math::finite(product)) return false;
                    code=rigid_math::model_fixed<0>(product.low);
                    if (code!=rigid_math::model_fixed<0>(product.high)) return false;
                } else if ((program==9 || program==10) && !std::isfinite(value)) return false;
                rgba|=(code&255u)<<(8u*channel);
            }
            entry.rgba=rgba;entry.colored=true;
            return true;
        };
        visible_triangles.clear();
        // The resident mesh already discarded coincident XYZ. Its surviving
        // source ordinals retain strip winding and original vertex attributes.
        for (unsigned triangle=0;triangle<node.mesh->rigid_triangles;++triangle) {
            const auto ordinal=node.mesh->rigid_ordinal(triangle);
            const auto first=ordinal*3u;
            std::array<unsigned,3> idx;
            for (unsigned i=0;i<3;++i) idx[i]=world_source_index(topology,first+i);
            const bool odd=topology==WorldIndexPattern::strip && (ordinal&1u);
            auto control=flags|unsigned(odd)*8u;
            const auto &pa=projected[idx[0]],&pb=projected[idx[1]],&pc=projected[idx[2]];
            if (!pa.valid || !pb.valid || !pc.valid) return false;
            {
                const auto visibility=rigid_math::triangle_visibility(unsigned(geometry.topology)|unsigned(odd)*256u,
                    program,key.clip,{pa.bounds,pb.bounds,pc.bounds});
                if(visibility==rigid_math::Visibility::outside) continue;
                if(visibility==rigid_math::Visibility::inside && pa.certified && pb.certified && pc.certified) {
                    control|=32u;
                } else {
                    // The device performs the authored conversions itself on this triangle.
                    // All admissible inputs to signed float-to-int must fit the conversion.
                    for (const auto *point : {&pa,&pb,&pc})
                        for (const auto &range : point->bounds.gs)
                            if (range.low<=-0x1p27f || range.high>=0x1p27f) return false;
                }
            }
            if (!color_vertex(idx[0]) || !color_vertex(idx[1]) || !color_vertex(idx[2]))
                return false;
            visible_triangles.push_back({idx,control});
        }
        // A run may still own depth or an attachment transition. Preserve
        // its empty raster semantics with a single rejected triangle.
        if (visible_triangles.empty()) visible_triangles.push_back({{0,0,0},64u});
        rows.resize(visible_triangles.size()*3u);
        {
            auto *next=rows.data();
            for (const auto &[idx,control]:visible_triangles) {
                const auto &pa=projected[idx[0]];
                PairedWorldVertex v{};
                for(unsigned i=0;i<3;++i)v.sources[i]=node.mesh->local_words/4u+idx[i];
                // A constant quantized Z has no interpolated delta. Match the
                // ordinary model shader's tighter ceiling only in this case;
                // sloped and wrapped triangles retain the full Z16 bound.
                v.sources[3]=65535u;
                if((control&32u) && pa.codes[2]==projected[idx[1]].codes[2] && pa.codes[2]==projected[idx[2]].codes[2])
                    v.sources[3]=std::min(pa.codes[2],65535u);
                v.color={0u,(projected[idx[0]].rgba>>24u)|((projected[idx[1]].rgba>>24u)<<8u)|
                    ((projected[idx[2]].rgba>>24u)<<16u),size,texel};
                for(unsigned i=0;i<3;++i) {
                    const auto &stq=projected[idx[i]].stq;
                    v.color[0]=projected[idx[smooth ? i : 2u]].rgba;
                    v.stq={stq[0],stq[1],stq[2],0.f};
                    v.data={si,control|i,0u,0u};
                    if(control&32u) {
                        const auto &code=projected[idx[i]].codes;
                        v.data[2]=code[0]|(code[1]<<16u);v.data[3]=code[2];
                        v.stq[3]=float(pa.codes[2]);
                    }
                    *next++=v;
                }
            }
            assert(next==rows.data()+rows.size());
        }
        return true;
    }
    bool finish() {
        if(!poses.finish() || !vertices.finish())return false;
        prepared.promote_ready();
        return true;
    }
};

// Source and sampled World share one live attachment pass. Only effects
// that read destination data end it to capture an ordered snapshot.
class SceneRenderPass {
    At1VkRenderPass pass_{};
    At1VkEncoder pass_encoder_{};
    At1VkDescriptorSet ordered_targets_{};
    NativePassCommands commands_;
    // One recorder per scene encoding; ordinary attachment pass splits do
    // not end its ownership of the tagged World scratch interval.
    WorldFieldScratch field_scratch_;
    std::array<At1VkTexture,3> views_{};
    scene_snapshot_batch::Rect render_area_{};
    scene_snapshot_batch::DisjointRects interlock_depth_regions_;
    At1VkEncoder interlock_depth_encoder_{};
    std::array<At1VkTexture,2> interlock_depth_views_{};
    NativeDepthSync::CachedGroup interlock_depth_input_;
    bool contains_world_{},contains_effects_{},traced_visible_on_cpu_{};
    scene_snapshot_batch::AttachmentSnapshot<At1VkEncoder,At1VkTexture> color_snapshot_,exact_snapshot_;
    // Keep both native direct draws and visibility candidates in authored
    // order until an attachment dependency. A coverage gate is not a GPU
    // dependency and must not split visibility preparation into tiny passes.
    // Only bucket leaders need the full material and binding state. The
    // other instances contribute contiguous scalar inputs, and prepared
    // followers own exactly one immutable row lease until submission.
    static constexpr unsigned pending_limit=2048;
    using Words=std::array<std::uint32_t,4>;
    struct PendingCandidate {
        Words instance;
        WorldVisibilityInput visibility;
    };
    struct PendingPaint {
        WorldPaint paint;
        unsigned block{},candidate{},bucket{},capacity=1,draw_capacity=1,next{},first_command{},first_input{};
        std::uint64_t row_hash{},row_bytes{};
        explicit PendingPaint(const WorldPaint &run):paint(run) {}
    };
    struct PendingBlock {
        At1VkBuffer pose{},camera{};
        unsigned first{},last{},candidates{},buckets{},range_count{};
        bool needs_culling{};
        bool accepts(const WorldPaint &paint) const {
            return candidates<world_indirect_limit && pose==paint.pose_page && camera==paint.camera_page;
        }
    };
    std::vector<PendingPaint> pending_;
    std::vector<PendingCandidate> candidates_;
    std::vector<PreparedWorldInput> literal_followers_;
    std::array<PendingBlock,world_indirect_block_limit> pending_blocks_;
    WorldAttachments pending_target_{};
    At1VkEncoder pending_encoder_{};
    unsigned pending_block_count_{},pending_count_{};
    std::optional<ReplayParameterSlab> indirect_upload_;
    At1VkEncoder indirect_encoder_{};
    std::optional<WorldDrawBucketAudit> draw_audit_;

    void discard_pending() {
        for (const auto &item:pending_) {
            const auto &run=item.paint;
            at1VkDescriptorSetRelease(run.material);
            if(run.vertices)at1VkBufferRelease(run.vertices);
            if (run.camera) at1VkDescriptorSetRelease(run.camera);
            if (run.pose_page) at1VkBufferRelease(run.pose_page);
            if (run.camera_page) at1VkBufferRelease(run.camera_page);
        }
        pending_.clear();candidates_.clear();literal_followers_.clear();
        pending_encoder_=nullptr;
        pending_block_count_=pending_count_=0;
    }
    bool seal_indirect_input() {
        const bool ok=!indirect_upload_ || indirect_upload_->finish();
        indirect_upload_.reset();indirect_encoder_=nullptr;
        return ok;
    }
    template<class Write>
    NativeBufferSlice upload_indirect(At1VkEncoder encoder,std::size_t bytes,Write write) {
        if (indirect_encoder_!=encoder && !seal_indirect_input()) return {};
        if (!indirect_upload_) indirect_upload_.emplace(LV.ctx.device,encoder,At1VkBufferUsage_Storage|At1VkBufferUsage_Indirect|At1VkBufferUsage_CopySrc,
            LV.world_indirect_input_pages,"world candidate roster");
        indirect_encoder_=encoder;
        return indirect_upload_->append(bytes,sizeof(WorldIndirectBlock),write);
    }

    void publish_interlock_depth() {
        const auto regions=interlock_depth_regions_.parts();
        if(regions.empty())return;
        native_depth_sync.sync_raster_depth_regions(interlock_depth_encoder_,interlock_depth_views_[0],
            interlock_depth_views_[1],regions,interlock_depth_input_);
        ++pass_count;draw_count+=static_cast<unsigned>(regions.size());
        interlock_depth_regions_={};interlock_depth_encoder_=nullptr;interlock_depth_views_={};
    }
    void end_pass(unsigned reasons=world_split_order,bool publish_depth=true) {
        if(pass_) {
            if (draw_audit_) draw_audit_->frontier(reasons);
            at1VkRenderPassEnd(std::exchange(pass_,nullptr));
        }
        // Independent inputs can split Vulkan rendering without consuming
        // depth. Keep the R32 writes until the next attachment consumer.
        if(publish_depth)publish_interlock_depth();
        commands_.reset();
        pass_encoder_=nullptr;
        ordered_targets_=nullptr;
        contains_world_=contains_effects_=false;
    }
    void copies(At1VkEncoder encoder,const WorldAttachments &target,const WorldPaint &run) {
        const auto box=run.bounds;
        const bool color=run.copy_color && !color_snapshot_.covers(encoder,target.color,target.shadow,box);
        const bool depth=run.copy_depth && !exact_snapshot_.covers(encoder,target.exact,target.depth_snapshot,box);
        depth_snapshot_reuses+=run.copy_depth && !depth;
        if (!color && !depth) return;
        end_pass(world_split_order | (depth ? world_split_depth : 0u));
        if (color) {
            copy_snapshot_box(encoder,box,target.color,target.shadow,
                              depth ? target.exact : nullptr,target.depth_snapshot);
            color_snapshot_.record(encoder,target.color,target.shadow,box);
            ++color_copies;
        } else {
            copy_snapshot_box(encoder,box,target.exact,target.depth_snapshot);
        }
        if (depth) {
            exact_snapshot_.record(encoder,target.exact,target.depth_snapshot,box);
            ++depth_copies;
        }
        copied_bytes+=box.area()*4*(unsigned(color)+unsigned(depth));
    }
    bool begin(At1VkEncoder encoder,const WorldAttachments &target,scene_snapshot_batch::Rect area={}) {
        const std::array views{target.color,target.exact,target.depth};
        // Each feedback draw can load/store only its certified pixel region.
        // An ordinary user requires the full target and its original viewport.
        const bool outside=render_area_.area() && (!area.area() || area.x<render_area_.x || area.y<render_area_.y ||
            area.x+area.w>render_area_.x+render_area_.w || area.y+area.h>render_area_.y+render_area_.h);
        if (ordered_targets_!=target.local_inputs || pass_encoder_!=encoder || views_!=views || outside)
            end_pass(world_split_order | (views_[1]!=views[1] || views_[2]!=views[2] ? world_split_depth : 0u));
        if (!pass_) {
            std::array<At1VkRenderPassColorAttachment,2> colors{
                AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
            auto z=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
            auto desc=target.pass(colors,z);
            desc.snapshotFeedback=area.area()!=0;
            desc.renderArea[0]=area.x;desc.renderArea[1]=area.y;
            desc.renderArea[2]=area.w;desc.renderArea[3]=area.h;
            render_area_=area;
            pass_=target.local_inputs ? at1VkEncoderBeginColorInputsPass(encoder,&desc,desc.colorAttachmentCount) :
                memlog::begin_render(encoder,&desc);
            if (!pass_) return false;
            pass_encoder_=encoder;
            views_=views;
            ordered_targets_=target.local_inputs;
            commands_.reset(pass_);
            if (ordered_targets_) at1VkRenderPassSetDescriptorSet(pass_,2,ordered_targets_,0,nullptr);
        }
        return true;
    }

    struct PreparedIndirect {
        unsigned candidates{},buckets{};
        At1VkDescriptorSet input{};
        std::uint32_t offset{};
        NativeBufferSlice authored_commands;
        bool fixed{};
        ~PreparedIndirect() { at1VkDescriptorSetRelease(input); }
    };

    bool prepare_indirect(At1VkEncoder encoder,unsigned index,PreparedIndirect &prepared) {
        const auto &input_page=pending_blocks_[index];
        const auto count=input_page.candidates;
        // An always-admitted block has no bounds or scissor inputs to upload.
        const bool identity=!input_page.needs_culling;
        const unsigned candidate_words=identity ? 1u : 5u;
        const unsigned ranges_begin=candidate_words*count;
        const Words header{input_page.buckets,index,ranges_begin,count};
        // An uncullable roster already established every run of equal mesh
        // ranges while enqueuing. Publish those Vulkan commands next to its
        // pose indices. No shader needs to rediscover these boundaries.
        const bool pack=identity && input_page.range_count!=input_page.buckets;
        const auto command_offset=sizeof(header)+ranges_begin*sizeof(Words);
        const auto command_bytes=pack ? (input_page.range_count+input_page.buckets)*sizeof(Words) : 0;
        const auto bytes=command_offset+(identity ? command_bytes : input_page.buckets*sizeof(Words));
        const auto slice=upload_indirect(encoder,bytes,[&](std::byte *out) {
            std::memcpy(out,&header,sizeof(header));
            auto *instances=out+sizeof(header);
            auto *visibility=instances+count*sizeof(Words);
            auto *ranges=instances+ranges_begin*sizeof(Words);
            auto at=input_page.first;
            unsigned emitted=0;
            for(unsigned bucket=0;bucket<input_page.buckets;++bucket) {
                auto &item=pending_[at];
                const auto first=item.candidate;
                if (pack) {
                    item.first_command=emitted;
                    const Words counts{item.draw_capacity,item.capacity,first,0};
                    std::memcpy(ranges+(input_page.range_count+bucket)*sizeof(Words),&counts,sizeof(counts));
                } else if (!identity) {
                    const Words range{first,item.capacity,item.draw_capacity,0};
                    std::memcpy(ranges+bucket*sizeof(range),&range,sizeof(range));
                }
                Words draw{};
                for(unsigned j=0;j<item.capacity;++j) {
                    const auto &candidate=candidates_[item.first_input+j];
                    const auto i=first+j;
                    std::memcpy(instances+i*sizeof(Words),&candidate.instance,sizeof(Words));
                    if (pack) {
                        const auto &geometry=candidate.visibility.geometry;
                        if (!j || draw[0]!=geometry[0] || draw[2]!=geometry[1]) {
                            if (j) std::memcpy(ranges+emitted++*sizeof(Words),&draw,sizeof(draw));
                            draw={geometry[0],0,geometry[1],i};
                        }
                        ++draw[1];
                    } else if (!identity) {
                        const auto &input=candidate.visibility;
                        std::memcpy(visibility+i*sizeof(input),&input,sizeof(input));
                    }
                }
                if (pack) std::memcpy(ranges+emitted++*sizeof(Words),&draw,sizeof(draw));
                at=item.next;
            }
            assert(!pack || emitted==input_page.range_count);
        });
        if (!slice.buffer) return false;
        if (pack) prepared.authored_commands={slice.buffer,slice.offset+command_offset,input_page.range_count*sizeof(Words)};
        SceneBindingKey key{};
        key.arena=slice.buffer;key.view=input_page.pose;key.program=input_page.camera;
        bool hit=false;
        const auto create=[&] {
            std::array<At1VkDescriptorSetEntry,3> entries{
                AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT,AT1_VK_DESCRIPTOR_SET_ENTRY_INIT};
            entries[0].binding=3;entries[0].buffer=key.arena;entries[0].size=sizeof(WorldIndirectBlock);
            entries[1].binding=4;entries[1].buffer=key.view;entries[1].size=AT1_VK_WHOLE_SIZE;
            entries[2].binding=5;entries[2].buffer=key.program;entries[2].size=AT1_VK_WHOLE_SIZE;
            return make_group(LV.ctx.device,g_gpu.world_indirect_input,entries);
        };
        // A spill page belongs only to this recording. Keep persistent entries
        // for reusable roster pages and pin each selected set until submission.
        const bool reusable=indirect_upload_->cached();
        const auto input=reusable ? world_candidate_bindings().get(key,{},create,hit) : create();
        if (!input) return false;
        if (reusable) at1VkDescriptorSetAddRef(input);
        prepared.candidates=input_page.candidates;prepared.buckets=input_page.buckets;
        prepared.fixed=identity;
        prepared.input=input;prepared.offset=static_cast<std::uint32_t>(slice.offset);
        return true;
    }

    bool flush_pending() {
        if (pending_.empty()) return true;
        const auto encoder=pending_encoder_;
        std::array<PreparedIndirect,world_indirect_block_limit> prepared;
        const auto blocks=pending_block_count_;
        [[maybe_unused]] const auto draw_flush=draw_trace::current ? ++draw_trace::current->indirect_flushes : 0;
        // Admit each input block independently. One dynamic visibility
        // consumer must not send unrelated fixed rosters through compute.
        const auto input_blocks=std::span(pending_blocks_).first(blocks);
        const bool has_fixed=std::ranges::any_of(input_blocks,[](const PendingBlock &b){return !b.needs_culling;});
        At1VkBuffer identity{};
        if (has_fixed) {
            if (!world_identity_roster) {
                constexpr auto indices=[] {
                    std::array<std::uint32_t,world_indirect_limit> result{};
                    for (unsigned i=0;i<result.size();++i) result[i]=i;
                    return result;
                }();
                world_identity_roster=resident_buffer(std::span<const std::uint32_t>(indices),
                    At1VkBufferUsage_Vertex,"world identity roster");
            }
            identity=world_identity_roster.get();
        }
        const bool compute=std::ranges::any_of(input_blocks,&PendingBlock::needs_culling);
        if (compute) end_pass(world_split_block);
        // The fixed block's authored commands use its immutable input page;
        // compute blocks write only their separate output windows. Both
        // routes remain consumers of the original ordered raster sequence.
        for (unsigned i=0;i<blocks;++i)
            if (!prepare_indirect(encoder,i,prepared[i])) return false;
        if (compute) {
            // Every block owns a disjoint output window. The encoder records
            // their shared input/output dependency once before this batch.
            std::array<At1VkComputeDispatch,world_indirect_block_limit> dispatches{};
            // Roster, pose and camera are sealed host-upload pages retained by
            // the input set. Queue submission publishes their host writes.
            const At1VkComputeUse output{.buffer=g_gpu.world_indirect_commands,.writable=true};
            unsigned count=0;
            for (unsigned i=0;i<blocks;++i) {
                const auto &batch=prepared[i];
                if(batch.fixed)continue;
                auto &dispatch=dispatches[count++];
                dispatch.pipeline=g_gpu.world_indirect_compute;
                dispatch.sets[0]={g_gpu.world_indirect_output_group,0,nullptr};
                dispatch.sets[1]={batch.input,1,&batch.offset};
                dispatch.workgroups[0]=(batch.buckets+63)/64;
                dispatch.workgroups[1]=dispatch.workgroups[2]=1;
                indirect_candidates+=batch.candidates;
                indirect_buckets+=batch.buckets;++indirect_dispatches;
            }
            at1VkEncoderDispatch(encoder,dispatches.data(),count,&output,1);
            if (draw_trace::current) [[unlikely]] {
                std::array<draw_trace::Readback::BucketRange,world_indirect_block_limit> ranges;
                unsigned n=0;
                for (unsigned i=0;i<blocks;++i) {
                    if(prepared[i].fixed)continue;
                    ranges[n++]={prepared[i].buckets,prepared[i].candidates,
                        i*world_indirect_bytes+16ull*world_indirect_limit,
                        i*world_indirect_bytes+world_indirect_roster_offset,i};
                }
                draw_trace::pending().capture(LV.ctx.device,encoder,g_gpu.world_indirect_commands,
                    std::span(ranges).first(n),draw_flush);
            }
        }
        if (!begin(encoder,pending_target_)) return false;
        if (!contains_world_) {
            contains_world_=true;++pass_count;
            mixed_passes+=contains_effects_;
        }
        auto next_ordinal=draw_count-pending_count_;
        for (const auto &item:pending_) {
            const auto ordinal=next_ordinal;
            next_ordinal+=item.capacity;
            const auto &run=item.paint;
            if (run.literal) {
                const auto slice=prepared_world_vertices().upload(item.capacity,[&](std::size_t i)->const PreparedWorldInput & {
                    return i ? literal_followers_[item.first_input+i-1] : run.literal;
                },item.row_hash,item.row_bytes);
                commands_.pipeline(run.pipelines[0]);
                commands_.binding(0,run.material,run.material_offsets.data(),run.material_offsets.size());
                commands_.binding(1,run.camera,&run.camera_offset);
                commands_.vertices(0,slice.buffer,slice.offset,slice.size);
                commands_.scissor(run.scissor.data());
                commands_.draw(static_cast<unsigned>(slice.size/sizeof(PairedWorldVertex)),0);
                ++native_draws;
                if (draw_audit_) {
                    auto bound=run;bound.vertices=slice.buffer;
                    draw_audit_->direct(bound,ordinal,1,draw_flush);
                }
                continue;
            }
            if (!run.indirect) {
                const auto calls=run.paint(commands_);
                native_draws+=calls;
                if (draw_audit_) draw_audit_->direct(run,ordinal,calls,draw_flush);
                continue;
            }
            const auto &batch=prepared[item.block];
            run.paint_bucket(commands_,batch.input,batch.offset,item.candidate,item.capacity,item.draw_capacity,
                item.bucket,item.block*world_indirect_bytes,batch.fixed ? identity : nullptr,batch.authored_commands,item.first_command);
            const bool direct_instances=batch.fixed && !batch.authored_commands.buffer;
            if (batch.fixed && !direct_instances && draw_trace::current) {
                draw_trace::current->indirect_draws+=item.draw_capacity;
                draw_trace::current->indirect_visible+=item.capacity;
            }
            if (direct_instances) {
                ++native_draws;
                if (auto *frame=draw_trace::current) frame->uncullable_candidates-=item.capacity;
            }
            if (draw_audit_) draw_audit_->bucket(run,ordinal,item.capacity,
                draw_flush,item.block,item.bucket,direct_instances);
        }
        discard_pending();
        return true;
    }
    PendingPaint &append_leader(const WorldPaint &run) {
        // Most runs share a few bindings. If a fragmented scene outgrows
        // the first block, move those bindings only once before the flush.
        if (pending_.size()==pending_.capacity())
            pending_.reserve(pending_.empty() ? world_indirect_limit : pending_limit);
        return pending_.emplace_back(run);
    }
    bool enqueue_native(At1VkEncoder encoder,const WorldAttachments &target,const WorldPaint &run) {
        const auto views=std::array{target.color,target.exact,target.depth};
        const auto block_for=[&] {
            if (!run.indirect) return pending_block_count_;
            const auto compatible=[&](unsigned block) {
                const auto &b=pending_blocks_[block];
                return b.accepts(run) && b.needs_culling==run.cull;
            };
            if (!pending_.empty() && pending_.back().paint.indirect) {
                const auto block=pending_.back().block;
                if (compatible(block)) return block;
            }
            // Blocks collect matching input pages and visibility classes
            // across intervening draws. Only the preparation is reordered.
            for (auto block=pending_block_count_;block>0;--block)
                if (compatible(block-1)) return block-1;
            // Under block pressure prefer the former mixed roster over an
            // extra flush. It still generates exactly the authored order.
            if(pending_block_count_==world_indirect_block_limit)
                for(auto block=pending_block_count_;block>0;--block)
                    if(pending_blocks_[block-1].accepts(run))return block-1;
            return pending_block_count_;
        };
        auto block=block_for();
        if (!pending_.empty() &&
            (pending_encoder_!=encoder ||
             pending_target_.local_inputs!=target.local_inputs ||
             std::array{pending_target_.color,pending_target_.exact,pending_target_.depth}!=views ||
             pending_count_==pending_limit || (run.indirect && block==world_indirect_block_limit))) {
            const bool new_encoder=pending_encoder_!=encoder;
            if (!flush_pending()) return false;
            if (draw_audit_) {
                const bool new_depth=pending_target_.exact!=target.exact ||
                    pending_target_.depth!=target.depth;
                const bool new_output=new_encoder || pending_target_.color!=target.color;
                const unsigned reasons=(new_depth ? world_split_depth : 0u) |
                    (new_output ? world_split_order : 0u);
                draw_audit_->frontier(reasons ? reasons : world_split_block);
            }
            block=0;
        }
        if (pending_.empty()) {pending_target_=target;pending_encoder_=encoder;}
        ++pending_count_;
        if (run.literal) {
            assert(!run.indirect);
            const auto &previous=pending_.empty() ? run : pending_.back().paint;
            const bool joins=!pending_.empty() && previous.literal &&
                previous.literal.recording==run.literal.recording && previous.literal.window==run.literal.window &&
                previous.pipelines[0]==run.pipelines[0] && previous.scissor==run.scissor &&
                previous.material==run.material && previous.material_offsets==run.material_offsets;
            if(joins) {
                literal_followers_.push_back(run.literal);
                ++pending_.back().capacity;
            } else {
                auto &leader=append_leader(run);
                leader.first_input=static_cast<unsigned>(literal_followers_.size());
                leader.row_hash=14695981039346656037ull;
            }
            auto &leader=pending_.back();
            leader.row_hash=(leader.row_hash^run.literal.rows->identity)*1099511628211ull;
            leader.row_bytes+=run.literal.rows->bytes();
            if(joins)return true;
        } else if (run.indirect) {
            if (block==pending_block_count_) {
                pending_blocks_[block]={run.pose_page,run.camera_page};
                ++pending_block_count_;
            }
            auto &input_page=pending_blocks_[block];
            input_page.needs_culling |= run.cull;
            const auto candidate=input_page.candidates++;
            if (!candidates_.capacity()) candidates_.reserve(pending_limit);
            const auto first_input=static_cast<unsigned>(candidates_.size());
            candidates_.push_back({{run.material_offsets[0]/4,run.camera_offset/4,run.setup_words,run.instance},
                {run.mesh_bounds[0],run.mesh_bounds[1],run.scissor,{run.count,run.first,0,unsigned(run.cull)}}});
            if (!pending_.empty() && pending_.back().paint.indirect &&
                pending_.back().block==block && pending_.back().paint.same_bucket(run)) {
                auto &bucket=pending_.back();
                ++bucket.capacity;
                // Removing culled candidates cannot create more contiguous
                // vertex-range runs than the complete authored sequence.
                const auto &previous=candidates_[first_input-1].visibility.geometry;
                if (previous[1]!=run.first || previous[0]!=run.count) {
                    ++bucket.draw_capacity;
                    ++input_page.range_count;
                }
                return true;
            }
            // A block may recur after another material or visibility class.
            // Link only its buckets; each bucket's candidates are contiguous.
            const auto at=static_cast<unsigned>(pending_.size());
            auto &leader=append_leader(run);
            if (input_page.buckets) pending_[input_page.last].next=at;
            else input_page.first=at;
            input_page.last=at;
            leader.block=block;
            leader.candidate=candidate;
            leader.first_input=first_input;
            leader.bucket=input_page.buckets++;
            ++input_page.range_count;
        } else append_leader(run);
        // Bindings and arena pages can be evicted during subsequent source
        // admission. Keep exact resource identities until the encoder owns them.
        at1VkDescriptorSetAddRef(run.material);
        if(run.vertices)at1VkBufferAddRef(run.vertices);
        if (run.camera) at1VkDescriptorSetAddRef(run.camera);
        if (run.pose_page) at1VkBufferAddRef(run.pose_page);
        if (run.camera_page) at1VkBufferAddRef(run.camera_page);
        return true;
    }
public:
    unsigned pass_count{},draw_count{},native_draws{},effect_draws{},color_copies{},depth_copies{},mixed_passes{};
    unsigned indirect_candidates{},indirect_buckets{},indirect_dispatches{};
    unsigned depth_snapshot_reuses{};
    std::uint64_t copied_bytes{};
    WorldBindingTelemetry binding_audit;

    SceneRenderPass() {
        if (draw_trace::current) draw_audit_.emplace();
    }
    std::uint32_t prepare_world_field_samples(At1VkEncoder encoder,std::uint64_t base,std::uint64_t count) {
        if (base>UINT32_MAX || count>UINT32_MAX) throw std::logic_error("Invalid World field scratch size");
        return field_scratch_.prepare(encoder,static_cast<std::uint32_t>(base),static_cast<std::uint32_t>(count));
    }
    void audit_object(const WorldInstance &node,const SceneDepth &depth,const pc_material::Material &material,
                      WorldPaint *paint,unsigned vertices,unsigned instances,const char *decision) const {
        if (draw_audit_) draw_audit_->object(draw_count,node,depth,material,paint,vertices,instances,decision);
    }
    bool audits_draws() const { return draw_audit_.has_value(); }
    SceneRenderPass(const SceneRenderPass &) = delete;
    ~SceneRenderPass() { discard_pending();end_pass(); }
    void begin_object() { traced_visible_on_cpu_=false; }
    void interrupt_for_independent_input() {
        // UV compute and first-use parameter reservation do not touch the
        // attachments. End the native scope without invalidating snapshots
        // or draining the pending visibility/raster section.
        end_pass(world_split_order,false);
    }
    bool close(unsigned reasons=world_split_order) {
        const bool ok=flush_pending();
        end_pass(reasons);
        // External attachment users are outside this recorder's write proof.
        color_snapshot_.invalidate();
        exact_snapshot_.invalidate();
        return ok;
    }
    bool finish() {return close() && seal_indirect_input();}
    bool has_pass(At1VkEncoder encoder,At1VkTexture color,At1VkTexture exact,At1VkTexture depth) const {
        const auto views=std::array{color,exact,depth};
        if (!pending_.empty())
            return pending_encoder_==encoder &&
                std::array{pending_target_.color,pending_target_.exact,pending_target_.depth}==views;
        return pass_ && !ordered_targets_ && pass_encoder_==encoder && views_==views;
    }
    At1VkRenderPass open_effects(At1VkEncoder encoder,At1VkTexture color,At1VkTexture exact,
                                 At1VkTexture depth,bool writes_exact) {
        if (!flush_pending() || !begin(encoder,{.color=color,.exact=exact,.depth=depth})) return nullptr;
        if (draw_audit_) draw_audit_->frontier(world_split_order);
        if (!contains_effects_) {
            contains_effects_=true;
            mixed_passes+=contains_world_;
        }
        color_snapshot_.invalidate();
        if (writes_exact) exact_snapshot_.invalidate();
        // Painter supplies its own command state. Reassert World bindings
        // and dynamic state at the next resident draw.
        commands_.reset(pass_);
        return pass_;
    }
    bool continues_covered_field(At1VkEncoder encoder,const WorldAttachments &target,At1VkDescriptorSet input) const {
        return ordered_targets_==input && pass_encoder_==encoder && pending_.empty() &&
            views_==std::array{target.exact,target.color,target.depth};
    }
    bool begin_covered_field(At1VkEncoder encoder,const WorldAttachments &target,At1VkDescriptorSet input,
                             const At1VkColor *clear=nullptr) {
        const std::array views{target.exact,target.color,target.depth};
        if (!clear && continues_covered_field(encoder,target,input))return true;
        if (!close(world_split_order | world_split_depth))return false;
        std::array<At1VkRenderPassColorAttachment,2> colors{
            AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT,AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT};
        auto z=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        auto desc=target.pass(colors,z);
        if (clear) {
            colors[0].clearValue=*clear;
            colors[0].loadOp=colors[1].loadOp=z.depthLoadOp=At1VkLoadOp_Clear;
            z.depthClearValue=0.f;
        }
        std::swap(colors[0],colors[1]);
        desc.label=sv("World framebuffer-only coverage");
        pass_=at1VkEncoderBeginColorInputPass(encoder,&desc);
        if (!pass_)return false;
        pass_encoder_=encoder;views_=views;ordered_targets_=input;commands_.reset(pass_);
        at1VkRenderPassSetDescriptorSet(pass_,2,input,0,nullptr);
        ++pass_count;
        return true;
    }
    bool record_covered_field(At1VkEncoder encoder,const WorldAttachments &target,At1VkDescriptorSet input,
                              At1VkRenderPipeline pipeline,const WorldPaint &paint,unsigned vertices) {
        if (!begin_covered_field(encoder,target,input))return false;
        commands_.pipeline(pipeline);
        commands_.binding(0,paint.material,paint.material_offsets.data(),paint.material_offsets.size());
        commands_.binding(1,paint.camera,&paint.camera_offset);
        commands_.vertices(0,paint.vertices);commands_.scissor(paint.scissor.data());
        if (paint.blend)commands_.blend(paint.blend_constant);
        commands_.draw(vertices,paint.first,paint.instance);
        ++draw_count;++native_draws;
        if (auto *frame=draw_trace::current) ++frame->visible_on_cpu;
        if (draw_audit_)draw_audit_->direct(paint,draw_count-1,1);
        return true;
    }
    bool record_map_ordered(At1VkEncoder encoder,At1VkTexture depth_view,At1VkTexture color,At1VkTexture exact,
                            At1VkDescriptorSet targets,
                            const WorldPaint &run,bool writes_depth=true) {
        if (run.literal) {
            auto prepared=run;
            prepared.indirect=false;prepared.native=true;prepared.vertices=nullptr;
            prepared.count=static_cast<unsigned>(run.literal.rows->vertices.size());
            return record(encoder,{color,exact,depth_view,nullptr,nullptr,targets},prepared);
        }
        if (run.indirect) {
            return record(encoder,{color,exact,depth_view,nullptr,nullptr,targets},run);
        }
        if (g_gpu.map_ordered_local) {
            if (!flush_pending() || !begin(encoder,{color,exact,depth_view,nullptr,nullptr,targets})) return false;
            if (!contains_world_) { contains_world_=true; ++pass_count; }
        } else if (ordered_targets_!=targets || pass_encoder_!=encoder || views_!=std::array{color,exact,depth_view} ||
                   !pending_.empty()) {
            // Adjacent feedback draws share both live images. Close before
            // an ordinary attachment user or a different owner so the
            // Vulkan recorder can publish the required access transitions.
            if (!flush_pending()) return false;
            const bool resumes_depth=interlock_depth_encoder_==encoder &&
                interlock_depth_views_==std::array{exact,depth_view};
            end_pass(world_split_order | world_split_depth,!resumes_depth);
            color_snapshot_.invalidate();exact_snapshot_.invalidate();
            auto depth=AT1_VK_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
            depth.view=depth_view;
            depth.depthLoadOp=At1VkLoadOp_Load;
            depth.depthStoreOp=At1VkStoreOp_Store;
            depth.depthReadOnly=AT1_VK_TRUE;
            auto desc=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
            desc.label=sv("native World ordered feedback");
            desc.orderedColor=color;
            desc.orderedDepth=exact;
            desc.depthStencilAttachment=&depth;
            pass_=memlog::begin_render(encoder,&desc);
            if (!pass_) return false;
            pass_encoder_=encoder;
            views_={color,exact,depth_view};
            ordered_targets_=targets;
            commands_.reset(pass_);
            at1VkRenderPassSetDescriptorSet(pass_,2,targets,0,nullptr);
            ++pass_count;
        }
        if(!g_gpu.map_ordered_local && writes_depth) {
            const auto &s=run.scissor;
            const auto writes=scene_snapshot_batch::intersection(run.bounds,{s[0],s[1],s[2],s[3]});
            if(writes.area()) {
                interlock_depth_regions_.include(writes);
                interlock_depth_encoder_=encoder;interlock_depth_views_={exact,depth_view};
            }
        }
        commands_.pipeline(run.pipelines[0]);
        commands_.binding(0,run.material,run.material_offsets.data(),run.material_offsets.size());
        commands_.binding(1,run.camera,&run.camera_offset);
        commands_.vertices(0,run.vertices);
        commands_.scissor(run.scissor.data());
        commands_.draw(run.count,run.first);
        ++draw_count;
        if (run.native) ++native_draws;
        else ++effect_draws;
        if (auto *frame=draw_trace::current) ++frame->visible_on_cpu;
        if (draw_audit_) draw_audit_->direct(run,draw_count-1,1);
        return true;
    }
    bool record(At1VkEncoder encoder,const WorldAttachments &target,const WorldPaint &run) {
        if (run.native) {
            if (!enqueue_native(encoder,target,run)) return false;
        } else {
            if (!flush_pending()) return false;
            copies(encoder,target,run);
            if (!begin(encoder,target,run.copy_color || run.copy_depth ? run.bounds : scene_snapshot_batch::Rect{})) return false;
            if (!contains_world_) {
                contains_world_=true;
                ++pass_count;
                mixed_passes+=contains_effects_;
            }
        }
        ++draw_count;
        if (auto *frame=draw_trace::current) [[unlikely]] {
            if (run.indirect && !run.cull) ++frame->uncullable_candidates;
            if ((!run.indirect || !run.cull) && !traced_visible_on_cpu_) {
                ++frame->visible_on_cpu;
                traced_visible_on_cpu_=true;
            }
        }
        const auto &sc=run.scissor;
        const auto writes=run.copy_color || run.copy_depth ? run.bounds : scene_snapshot_batch::Rect{sc[0],sc[1],sc[2],sc[3]};
        if (run.writes&scene_snapshot_batch::color) color_snapshot_.written(writes);
        if (run.writes&scene_snapshot_batch::depth) exact_snapshot_.written(writes);
        if (!run.native) {
            const auto calls=run.paint(commands_);
            effect_draws+=calls;
            if (draw_audit_) draw_audit_->direct(run,draw_count-1,calls);
        }
        return true;
    }
    // Step both native and feedback draws in authored primitive order.
    // The material's coverage policy selects a mesh or one primitive per step.
    bool record_ranges(At1VkEncoder encoder,const WorldAttachments &target,WorldPaint &paint,
                       unsigned vertices,unsigned instances) {
        const auto first=paint.first;
        for (paint.instance=0;paint.instance<instances;++paint.instance)
            for (paint.first=first;paint.first<first+vertices;paint.first+=paint.count)
                if (!record(encoder,target,paint)) return false;
        return true;
    }
};

// Freeze the source's native raster contract once. Interpolated cameras and
// affine translations change only two parameter slices; they do not change
// material proofs, pipeline selection or immutable geometry/texture bindings.
// Keep this slot when a WorldInstance is recycled, so steady-state source
// publication does not allocate another preparation object for every draw.
struct WorldPreparedNative {
    WorldPaint paint;
    pc_material::Material material;
    At1VkDescriptorSet sample_group{};
    At1VkBuffer sample_pose_page{};
    unsigned vertices{};
    bool ready{};

    WorldPreparedNative()=default;
    WorldPreparedNative(const WorldPreparedNative &)=delete;
    ~WorldPreparedNative() { reset(); }
    void reset() {
        if (paint.material) at1VkDescriptorSetRelease(std::exchange(paint.material,nullptr));
        if (sample_group) at1VkDescriptorSetRelease(std::exchange(sample_group,nullptr));
        for (auto &pipeline:paint.pipelines)
            if (pipeline) at1VkRenderPipelineRelease(std::exchange(pipeline,nullptr));
        sample_pose_page=nullptr;ready=false;
    }
    void prepare(const WorldPaint &source,const pc_material::Material &contract,
                 const SceneBindingKey &binding,unsigned vertex_count) {
        reset();
        paint=source;
        paint.indirect_key=binding;
        material=contract;
        vertices=vertex_count;
        at1VkDescriptorSetAddRef(paint.material);
        for (const auto pipeline:paint.pipelines) if(pipeline) at1VkRenderPipelineAddRef(pipeline);
        ready=true;
    }
};

} // namespace live
} // namespace ps2::renderer::gpu::hw
