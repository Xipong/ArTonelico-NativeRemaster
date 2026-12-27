#pragma once

// QA overlay only. No renderer switches, clocks, locks, GPU reads, retained
// owners, or output in the append path. The graphics owner writes one lane;
// startup allocates it before workers begin, and the existing joined-owner
// scene-trace finish boundary dumps it. Never use these runs for timing claims.
#include "ps2/source_frame_range.hpp"
#include <array>
#include <atomic>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <utility>

namespace at1::vulkan_scene { class VisualScene; }
namespace ps2::source_demand_probe {
enum class Kind : unsigned { color, depth, paint, restore, record, display, replaced, retired, reader, complete, depth_restore };
enum class Demand : unsigned { none, color, depth };
struct Context { std::uint64_t source{},epoch{},output{}; };
inline thread_local Context context;
inline thread_local unsigned cause=999,detail;
inline thread_local Demand demand=Demand::none;
inline thread_local std::uint64_t requested_bank;

struct Event {
    std::uint64_t source{},epoch{},output{},bank{},requested{},recipe{},picture{},time{},depth{},amount{};
    unsigned kind{},request{},cause{},detail{},flags{};
};
struct Journal {
    diagnostics::SourceFrameRange<> range;
    std::size_t capacity{},size{},dropped{},outside{},contextless{};
    bool finished{};
    std::unique_ptr<Event[]> events;
    Journal(diagnostics::SourceFrameRange<> r,std::size_t n)
        :range(r),capacity(n),events(std::make_unique_for_overwrite<Event[]>(n)) {}
    void add(Event e) noexcept {
        if(finished)return;
        // Contextless work is reported separately. It is not silently assigned
        // to an authored frame. Terminal markers remain useful at shutdown.
        if(context.source && !range.includes(context.source)) {++outside;return;}
        if(!context.source)++contextless;
        if(size==capacity) {++dropped;return;}
        e.source=context.source;e.epoch=context.epoch;e.output=context.output;
        e.request=unsigned(demand);e.requested=requested_bank;
        e.cause=cause;e.detail=detail;events[size++]=e;
    }
    void finish(std::FILE *out) noexcept {
        if(finished)return;
        finished=true;
        constexpr std::array names{"color","depth","paint","restore","record","display","replaced","retired","reader","complete","depth_restore"};
        const auto n=[](auto value){return static_cast<unsigned long long>(value);};
        for(std::size_t i=0;i<size;++i) {
            const auto &e=events[i];
            std::fprintf(out,"[source-demand] seq=%zu kind=%s source=%llu epoch=%llu output=%llu bank=%llu requested=%llu request=%u recipe=%llu picture=%llu scene_ns=%lld depth=%llu cause=%u detail=%u flags=%u amount=%llu\n",
                i,names[e.kind],n(e.source),n(e.epoch),n(e.output),n(e.bank),n(e.requested),e.request,
                n(e.recipe),n(e.picture),static_cast<long long>(std::bit_cast<std::int64_t>(e.time)),n(e.depth),
                e.cause,e.detail,e.flags,n(e.amount));
        }
        std::fprintf(out,"[source-demand-summary] first=%llu last=%llu records=%zu dropped=%zu outside=%zu contextless=%zu capacity=%zu\n",
            n(range.first),n(range.last),size,dropped,outside,contextless,capacity);
    }
};
inline std::unique_ptr<Journal> journal;
// Surface retirement runs on its separate WSI owner. Do not write the
// graphics journal from there; the joined shutdown reads only these scalars.
inline std::array<std::atomic<std::uint64_t>,3> wsi_discarded{};
inline std::atomic<std::uint64_t> wsi_acquired{},wsi_presented{},wsi_failed{};
inline void drawable_acquired() noexcept {
    if(journal)wsi_acquired.fetch_add(1,std::memory_order_relaxed);
}
inline void drawable_presented(bool success) noexcept {
    if(journal)(success ? wsi_presented : wsi_failed).fetch_add(1,std::memory_order_relaxed);
}
inline void drawable_discarded(unsigned reason) noexcept {
    if(journal)wsi_discarded[reason].fetch_add(1,std::memory_order_relaxed);
}

inline void start() {
    const auto *value=std::getenv("AT1_SOURCE_DEMAND");
    if(!value || !*value)return;
    const auto range=diagnostics::SourceFrameRange<>::parse(value);
    if(!range) {std::fputs("[source-demand-error] expected AT1_SOURCE_DEMAND=first:last\n",stderr);return;}
    std::size_t limit=1u<<20;
    if(const auto *configured=std::getenv("AT1_SOURCE_DEMAND_LIMIT")) {
        const auto last=configured+std::char_traits<char>::length(configured);
        const auto result=std::from_chars(configured,last,limit);
        if(result.ec!=std::errc{} || result.ptr!=last || limit<1024 || limit>(1u<<22)) {
            std::fputs("[source-demand-error] expected limit 1024..4194304\n",stderr);return;
        }
    }
    journal=std::make_unique<Journal>(range,limit);
}
inline void finish(std::FILE *out) noexcept {
    if(!journal || journal->finished)return;
    journal->finish(out);
    const auto discarded=wsi_discarded[0].load(std::memory_order_relaxed);
    const auto configured=wsi_discarded[1].load(std::memory_order_relaxed);
    const auto replaced=wsi_discarded[2].load(std::memory_order_relaxed);
    std::fprintf(out,"[source-demand-wsi] acquired=%llu presented=%llu failed=%llu discarded=%llu explicit_discard=%llu configure=%llu replace=%llu\n",
        static_cast<unsigned long long>(wsi_acquired.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(wsi_presented.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(wsi_failed.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(discarded+configured+replaced),
        static_cast<unsigned long long>(discarded),static_cast<unsigned long long>(configured),
        static_cast<unsigned long long>(replaced));
}

struct SourceScope {
    const Context previous=context;
    SourceScope(std::uint64_t source,std::uint64_t epoch,std::uint64_t output) noexcept {
        context={source,epoch,output};
    }
    ~SourceScope(){context=previous;}
};
struct Cause {
    const unsigned previous=cause;
    explicit Cause(unsigned value) noexcept {cause=value;}
    ~Cause(){cause=previous;}
};
struct Detail {
    const unsigned previous=detail;
    explicit Detail(unsigned value) noexcept {detail=value;}
    ~Detail(){detail=previous;}
};

template<class Scene> inline std::uintptr_t scene_identity(const Scene *scene) noexcept {
    // Display owns the VisualScene base. Use that same address without
    // assuming the derived object and its base have identical addresses.
    if constexpr(requires {static_cast<const ::at1::vulkan_scene::VisualScene *>(scene);})
        return reinterpret_cast<std::uintptr_t>(static_cast<const ::at1::vulkan_scene::VisualScene *>(scene));
    else return reinterpret_cast<std::uintptr_t>(scene); // standalone observer smoke
}

template<class Gen>
inline void bank_event(Kind kind,const Gen &bank,std::uint64_t amount=0,unsigned flags=0) noexcept {
    if(!journal)return;
    const auto *scene=bank.pending_visual.get();
    Event event;
    event.kind=unsigned(kind);event.bank=bank.id;event.recipe=scene_identity(scene);
    event.depth=reinterpret_cast<std::uintptr_t>(bank.depth_owner.get());event.amount=amount;
    event.flags=flags|unsigned(bank.visual_dirty);
    if(scene) {
        event.picture=scene->picture;event.time=std::bit_cast<std::uint64_t>(scene->source_time_ns);
        event.flags|=scene->uses_shared_source_depth() ? 2u : 0u;
    }
    journal->add(event);
}

// A materializer called inside a source resolve inherits that resolve's
// requested bank and plane. A predecessor paint therefore remains visible
// even though the old implementation recursively enters the same painter.
struct Request {
    const Demand previous=demand;
    const std::uint64_t previous_bank=requested_bank;
    template<class Gen> explicit Request(Gen *bank,Demand kind) noexcept {
        if(!bank || demand!=Demand::none)return;
        demand=kind;requested_bank=bank->id;
        bank_event(kind==Demand::depth ? Kind::depth : Kind::color,*bank);
    }
    ~Request(){demand=previous;requested_bank=previous_bank;}
};

// The independent depth recipe can outlive every color registration. Its
// optional color hint identifies a bank, not ownership of the recipe itself.
// Only the pending-recipe adapter instantiates this helper.
struct DepthRequest {
    const Demand previous=demand;
    const std::uint64_t previous_bank=requested_bank;
    template<class Depth> explicit DepthRequest(Depth *depth) noexcept {
        if(!depth || demand!=Demand::none)return;
        demand=Demand::depth;
        requested_bank=depth->pending_color ? depth->pending_color->id : 0;
        if(!journal)return;
        Event event;
        event.kind=unsigned(Kind::depth);event.bank=requested_bank;
        const auto *scene=depth->pending_recipe.get();
        event.recipe=scene_identity(scene);event.flags=unsigned(bool(scene));
        event.depth=reinterpret_cast<std::uintptr_t>(depth);
        if(scene) {
            event.picture=scene->picture;event.time=std::bit_cast<std::uint64_t>(scene->source_time_ns);
            event.flags|=scene->uses_shared_source_depth() ? 2u : 0u;
        }
        journal->add(event);
    }
    ~DepthRequest(){demand=previous;requested_bank=previous_bank;}
};

template<class Depth,class Scene>
inline void depth_restore(const Depth &depth,const Scene &scene) noexcept {
    if(!journal)return;
    Event event;
    event.kind=unsigned(Kind::depth_restore);event.recipe=scene_identity(&scene);
    event.depth=reinterpret_cast<std::uintptr_t>(&depth);event.picture=scene.picture;
    event.time=std::bit_cast<std::uint64_t>(scene.source_time_ns);
    journal->add(event);
}

template<class Scene>
inline void record(const Scene &scene,bool physical,bool direct,std::uint64_t bank,std::int64_t time,
                   bool private_color=false) noexcept {
    if(!journal)return;
    Event event;
    event.kind=unsigned(Kind::record);event.bank=bank;
    event.recipe=scene_identity(&scene);event.picture=scene.picture;
    event.time=std::bit_cast<std::uint64_t>(time);event.amount=scene.actions.size();
    event.flags=unsigned(physical)|(unsigned(direct)<<1)|(unsigned(private_color)<<2);
    journal->add(event);
}
inline void display(std::uint64_t bank,const void *scene) noexcept {
    if(!journal)return;
    Event event;event.kind=unsigned(Kind::display);event.bank=bank;
    event.recipe=reinterpret_cast<std::uintptr_t>(scene);journal->add(event);
}
} // namespace ps2::source_demand_probe
