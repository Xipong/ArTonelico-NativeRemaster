#pragma once

#include "at1_scene_source.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <condition_variable>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

namespace ps2::renderer::gpu::hw {

struct WorldMeshTraits {
    bool unit_w=true;
    std::uint32_t arity=3;
    std::uint32_t metadata_words{};
    bool normal_prefix{};
    bool rectangle_pair{};
    bool byte_fog=true;
    unsigned alpha_min=255,alpha_max=0;
    float model_alpha_min=std::numeric_limits<float>::max();
    float model_alpha_max=std::numeric_limits<float>::lowest();
    std::array<scene_source::Vector,2> bounds{};
    bool operator==(const WorldMeshTraits &) const = default;
};

// Emitted source indices depend only on topology. A longer stream extends
// exactly the same prefix, independent of normals, poses or vertex data.
enum class WorldIndexPattern : unsigned { triangles, strip, fan, quad };

constexpr WorldIndexPattern world_index_pattern(scene_source::WorldTopology topology) {
    using Topology=scene_source::WorldTopology;
    switch (topology) {
    case Topology::triangles: return WorldIndexPattern::triangles;
    case Topology::strip: return WorldIndexPattern::strip;
    case Topology::fan: return WorldIndexPattern::fan;
    default: return WorldIndexPattern::quad;
    }
}

constexpr std::uint32_t world_source_index(WorldIndexPattern pattern,unsigned vertex) {
    constexpr std::array quad{0u,1u,2u,1u,3u,2u};
    switch (pattern) {
    case WorldIndexPattern::triangles: return vertex;
    case WorldIndexPattern::strip: return vertex/3+vertex%3;
    case WorldIndexPattern::fan: return vertex%3 ? vertex/3+vertex%3 : 0;
    default: return quad[vertex%6];
    }
}

// Validated immutable input, one nonoverlapping output range. Preparing a
// job writes the shader layout without allocating or using the GPU owner.
class WorldMeshPack {
    using Topology=scene_source::WorldTopology;
    unsigned local_count_,primitive_count_;
    std::span<std::uint32_t> words_;

public:
    const scene_source::WorldGeometry &geometry;
    WorldMeshTraits traits;

    explicit WorldMeshPack(const scene_source::WorldGeometry &source)
        :local_count_(std::max(3u,source.count+source.guard_count)),geometry(source) {
        assert(scene_source::valid_lease(geometry));
        const auto topology=geometry.topology;
        switch(topology) {
        case Topology::points: primitive_count_=geometry.count;break;
        case Topology::rectangle: case Topology::lines: primitive_count_=geometry.count/2;break;
        case Topology::line_strip: primitive_count_=geometry.count-1;break;
        case Topology::triangles: primitive_count_=geometry.count/3;break;
        default: primitive_count_=geometry.count-2;break;
        }
        if(topology==Topology::points || topology==Topology::rectangle ||
           topology==Topology::lines || topology==Topology::line_strip) traits.arity=6;
        traits.normal_prefix=std::ranges::any_of(std::span(geometry.vertices).first(geometry.count),
            [](const auto &vertex) {
                return vertex.normal_residual!=1.f || vertex.normal_prefix!=scene_source::Vector{};
            });
        traits.metadata_words=local_count_*(traits.normal_prefix ? 23u : 18u);
    }

    std::size_t size() const noexcept {
        return traits.metadata_words+6u*primitive_count_;
    }
    void assign(std::span<std::uint32_t> storage) noexcept {
        words_=storage.first(size());
    }
    std::span<const std::uint32_t> words() const noexcept {return words_;}
    unsigned vertex_count() const noexcept {return traits.arity*primitive_count_;}

    bool rectangle_pair() const noexcept {
        using Topology=scene_source::WorldTopology;
        const auto topology=geometry.topology;
        const bool list=topology==Topology::triangles && geometry.count==6;
        if (!list && !((topology==Topology::strip || topology==Topology::fan) && geometry.count==4))
            return false;
        const auto &low=traits.bounds[0],&high=traits.bounds[1];
        for (const auto &bound:traits.bounds)
            for (float value:bound) if (!(value>=-65536.f && value<=65536.f)) return false;
        if (!traits.unit_w || low[0]==high[0] || low[1]==high[1] || low[2]!=high[2]) return false;
        unsigned first{},second{};
        for (unsigned i=0;i<geometry.count;++i) {
            const auto &p=geometry.vertices[i].local;
            if (p[2]!=low[2] || p[3]!=1.f) return false;
            if ((p[0]!=low[0] && p[0]!=high[0]) || (p[1]!=low[1] && p[1]!=high[1])) return false;
            const unsigned bit=1u<<((p[0]==high[0]) | ((p[1]==high[1])<<1));
            if (i<3) first|=bit;
            if (list ? i>=3 : (i>=2 || i==(topology==Topology::strip ? 1u : 0u))) second|=bit;
        }
        // The only shared raster edge is the diagonal, in either winding.
        return (first|second)==15 && ((first&second)==9 || (first&second)==6);
    }

    void pack() noexcept {
        const auto local_count=local_count_;
        const auto count=geometry.count;
        traits.bounds.fill(geometry.vertices.front().local);
        const auto write_vector=[&](unsigned at,const scene_source::Vector &value) {
            const auto bits=std::bit_cast<std::array<std::uint32_t,4>>(value);
            std::ranges::copy(bits,words_.begin()+at);
        };
        for(unsigned i=0;i<count;++i) {
            const auto &vertex=geometry.vertices[i];
            traits.unit_w &= vertex.local[3]==1.f;
            traits.byte_fog &= vertex.fog>=0.f && vertex.fog<=255.f;
            for(unsigned axis=0;axis<3;++axis) {
                traits.bounds[0][axis]=std::min(traits.bounds[0][axis],vertex.local[axis]);
                traits.bounds[1][axis]=std::max(traits.bounds[1][axis],vertex.local[axis]);
            }
            const auto alpha=vertex.rgba>>24;
            traits.alpha_min=std::min(traits.alpha_min,alpha);
            traits.alpha_max=std::max(traits.alpha_max,alpha);
            traits.model_alpha_min=std::min(traits.model_alpha_min,vertex.extra[3]);
            traits.model_alpha_max=std::max(traits.model_alpha_max,vertex.extra[3]);
            write_vector(i*4,vertex.local);
            write_vector((local_count+i)*4,vertex.normal);
            write_vector((2*local_count+i)*4,vertex.extra);
            write_vector((3*local_count+i)*4,{vertex.uv[0],vertex.uv[1],vertex.q,vertex.uv_w});
            words_[local_count*16+i]=vertex.rgba;
            words_[local_count*17+i]=std::bit_cast<std::uint32_t>(vertex.fog);
            if(traits.normal_prefix) {
                words_[local_count*18+i]=std::bit_cast<std::uint32_t>(vertex.normal_residual);
                write_vector(local_count*19+i*4,vertex.normal_prefix);
            }
        }
        traits.rectangle_pair=rectangle_pair();
        for(unsigned i=count;i<local_count;++i) {
            const auto guard=i-count;
            write_vector(i*4,guard<geometry.guard_count ? geometry.guard_previous[guard] : scene_source::Vector{});
            write_vector((local_count+i)*4,{});
            write_vector((2*local_count+i)*4,{});
            write_vector((3*local_count+i)*4,{});
            words_[local_count*16+i]=words_[local_count*17+i]=0;
            if(traits.normal_prefix) {
                words_[local_count*18+i]=0;
                write_vector(local_count*19+i*4,{});
            }
        }
        unsigned ordinal=0;
        const auto topology=geometry.topology;
        const auto primitive=[&](unsigned a,unsigned b,unsigned c) {
            const auto previous=[&](unsigned distance) {
                if(c>=distance)return c-distance;
                const auto index=distance-c-1;
                return index<geometry.guard_count ? count+index : c;
            };
            const auto parity=topology==Topology::strip && (ordinal&1u) ? 256u : 0u;
            const std::array payload{a,b,c,previous(1),previous(2),unsigned(topology)|parity};
            std::ranges::copy(payload,words_.begin()+traits.metadata_words+ordinal*6);
            ++ordinal;
        };
        switch(topology) {
        case Topology::points:
            for(unsigned i=0;i<count;++i)primitive(i,i,i);
            break;
        case Topology::rectangle: case Topology::lines:
            for(unsigned i=0;i+1<count;i+=2)primitive(i,i+1,i+1);
            break;
        case Topology::line_strip:
            for(unsigned i=0;i+1<count;++i)primitive(i,i+1,i+1);
            break;
        case Topology::triangles:
            for(unsigned i=0;i+2<count;i+=3)primitive(i,i+1,i+2);
            break;
        default:
            for(unsigned i=2;i<count;++i)primitive(topology==Topology::fan ? 0u : i-2,i-1,i);
            break;
        }
    }
};

// The worker owns only immutable source geometry and CPU staging memory.
// GPU allocation and ordered material bindings stay on the render owner.
class WorldMeshPreparation {
    friend class WorldMeshPacking;
    // Keep preparation ahead of the current source without retaining a second
    // packed copy of the whole transition. A single larger mesh can progress
    // once all earlier credits have retired.
    struct Staging {
        static constexpr std::size_t word_limit=(8u<<20)/sizeof(std::uint32_t);
        static constexpr std::size_t stopped=std::size_t{1}<<(std::numeric_limits<std::size_t>::digits-1);
        std::atomic<std::size_t> used{};
        bool claim(std::size_t words) {
            auto seen=used.load();
            while(!(seen&stopped)) {
                if(!seen || words<=word_limit-std::min(seen,word_limit)) {
                    if(used.compare_exchange_weak(seen,seen+words))return true;
                } else {
                    used.wait(seen);
                    seen=used.load();
                }
            }
            return false;
        }
        void release(std::size_t words) {used.fetch_sub(words);used.notify_one();}
        void stop() {used.fetch_or(stopped);used.notify_one();}
    };
    struct Packed {
        WorldMeshPack mesh;
        std::unique_ptr<std::uint32_t[]> words;
        std::shared_ptr<Staging> credit;
        explicit Packed(const scene_source::WorldGeometry &source) :mesh(source) {}
        Packed(Packed &&)=default;
        ~Packed() {
            words.reset();
            if(credit)credit->release(mesh.size());
        }
        void prepare() {
            words=std::make_unique_for_overwrite<std::uint32_t[]>(mesh.size());
            mesh.assign({words.get(),mesh.size()});
            mesh.pack();
        }
    };
    std::vector<std::optional<Packed>> packed_;
    std::atomic<std::size_t> ready_{};
    std::atomic<bool> consumer_waiting_{};
    std::exception_ptr error_;

    void publish(std::size_t ready,void (*wake)()) noexcept {
        ready_.store(ready,std::memory_order_seq_cst);
        ready_.notify_one();
        if (consumer_waiting_.exchange(false,std::memory_order_seq_cst) && wake) wake();
    }

public:
    const std::vector<scene_source::WorldMeshResource> sources;
    explicit WorldMeshPreparation(std::vector<scene_source::WorldMeshResource> resources)
        :packed_(resources.size()),sources(std::move(resources)) {}

    // The ring head remains live while its worker owns the next mesh. Pair the
    // waiter arm and the prefix publication so the host cannot miss its wake.
    const WorldMeshPack *poll(std::size_t index) {
        auto ready=ready_.load(std::memory_order_acquire);
        if (ready<=index) {
            consumer_waiting_.store(true,std::memory_order_seq_cst);
            ready=ready_.load(std::memory_order_seq_cst);
            if (ready<=index) return nullptr;
        }
        if (ready==SIZE_MAX) std::rethrow_exception(error_);
        return &packed_[index]->mesh;
    }
    // The deterministic, single-threaded host has no deadline to service.
    const WorldMeshPack &wait(std::size_t index) {
        auto ready=ready_.load(std::memory_order_acquire);
        while (ready<=index) {
            ready_.wait(ready,std::memory_order_acquire);
            ready=ready_.load(std::memory_order_acquire);
        }
        if (ready==SIZE_MAX) std::rethrow_exception(error_);
        return packed_[index]->mesh;
    }
    void uploaded(std::size_t index) { packed_[index].reset(); }
};

class WorldMeshPacking {
    using Job=std::shared_ptr<WorldMeshPreparation>;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<std::weak_ptr<WorldMeshPreparation>> jobs_;
    std::shared_ptr<WorldMeshPreparation::Staging> staging_=std::make_shared<WorldMeshPreparation::Staging>();
    bool stopping_{};
    void (*wake_)();
    std::thread worker_;

    void run() {
        for (;;) {
            std::weak_ptr<WorldMeshPreparation> pending;
            {
                std::unique_lock lock(mutex_);
                changed_.wait(lock,[this] {return stopping_ || !jobs_.empty();});
                if (stopping_) return;
                pending=std::move(jobs_.front());
                jobs_.pop_front();
            }
            try {
                for(std::size_t i=0;;++i) {
                    auto job=pending.lock();
                    if(!job || i==job->sources.size())break;
                    const auto geometry=job->sources[i].geometry;
                    // Releasing the ticket here lets cancellation return its
                    // earlier staging credits even while this thread is parked.
                    job.reset();
                    WorldMeshPreparation::Packed packed(*geometry);
                    if(!staging_->claim(packed.mesh.size()))return;
                    packed.credit=staging_;
                    job=pending.lock();
                    if(!job)break;
                    packed.prepare();
                    job->packed_[i].emplace(std::move(packed));
                    job->publish(i+1,wake_);
                }
            } catch (...) {
                if(auto job=pending.lock()) {
                    job->error_=std::current_exception();
                    job->publish(SIZE_MAX,wake_);
                }
            }
        }
    }

public:
    explicit WorldMeshPacking(void (*wake)()=nullptr)
        :wake_(wake),worker_([this] {run();}) {}
    ~WorldMeshPacking() {
        {
            std::lock_guard lock(mutex_);
            stopping_=true;
        }
        changed_.notify_one();
        staging_->stop();
        worker_.join();
    }

    Job submit(std::vector<scene_source::WorldMeshResource> sources) {
        auto job=std::make_shared<WorldMeshPreparation>(std::move(sources));
        {
            std::lock_guard lock(mutex_);
            jobs_.push_back(job);
        }
        changed_.notify_one();
        return job;
    }
};

} // namespace ps2::renderer::gpu::hw
