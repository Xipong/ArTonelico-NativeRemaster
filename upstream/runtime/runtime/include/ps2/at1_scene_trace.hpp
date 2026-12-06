#pragma once

#include "at1_scene_source.hpp"
#include <array>
#include <bit>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string_view>

namespace ps2::scene_trace {

enum class Stage {
    authored, sealed, sealed_camera, source_received, source_scene, published, clock, segment,
    sampled, record, raster, world, reuse, output, blit, present, camera_focus_probe
};

struct Columns {
    const char *name;
    std::array<const char *,10> keys;
};
inline constexpr Columns columns[]{
    {"authored", {"begin_ns","end_ns","continuous","prior_sample"}},
    {"sealed", {"game_ns","host_ns","period_ns","bank","camera_count"}},
    {"sealed-camera", {"history_end_ns"}},
    {"source-received", {"game_ns","bank","camera_count"}},
    {"source-scene", {"game_ns","bank","scene_picture","layout","continuity","target","fixed_ns","physical"}},
    {"published", {"game_ns","bank","color_generation","color_serial","fixed_ns","physical","scene_present"}},
    {"clock", {"previous_ns","requested_ns","scene_ns","source_ns","sample_host_ns","fixed","capture"}},
    {"segment", {"requested_ns","begin_ns","end_ns","continuous","from_sample","to_sample"}},
    {"sampled", {"requested_ns","history_end_ns","history_end_sample","forward","history_origin"}},
    {"record", {"scene_ns","scene_picture","layout","continuity","target","physical","applied_actions","seed"}},
    {"raster", {"scene_ns","target","content","world_prefix","screen_prefix","damage_pixels","physical","reuse_eligible"}},
    {"world", {"scene_ns","action","space","resource","instance","visibility","clip_planes","route","qmap_kind","model_program"}},
    {"reuse", {"requested_ns","painted_ns","scene_picture","painted_picture","target","content"}},
    {"output", {"requested_scene_ns","bank","target","paint","parent_paint","scene_content","window_content","reuse","source_reuse","bank_serial"}},
    {"blit", {"swapchain","image","tag","previous_tag","preserved","redraw","window_ui","overlay"}},
    {"present", {"submission","submitted_ns","returned_ns","status","succeeded","retired"}},
    {"camera-focus-probe", {}},
};

using Fields=std::array<std::uint64_t,10>;
inline constexpr std::uint64_t ns(std::int64_t value) noexcept {return std::bit_cast<std::uint64_t>(value);}
inline constexpr std::int64_t signed_ns(std::uint64_t value) noexcept {return std::bit_cast<std::int64_t>(value);}

struct Key {
    std::uint64_t epoch{}, source{}, output{};

    // Keep distinct render consumers of the same sampled camera visible.
    struct WorldKey {
        std::uint64_t identity,generation,sample;
        unsigned space,route,qmap,visibility,clip_planes;
        bool program;
        bool operator==(const WorldKey &) const = default;
    };
    std::array<WorldKey,32> world;
    std::size_t world_count{};
};

class Journal {
    struct Event {
        std::uint64_t epoch,source,output;
        Stage stage;
        Fields fields;
        scene_source::Camera camera;
        scene_source::Matrix model;
        bool has_camera,has_model;
    };
    static constexpr std::size_t limit=32'768;
    struct Lane {
        std::unique_ptr<Event[]> events=std::make_unique_for_overwrite<Event[]>(limit);
        std::size_t size{},dropped{};

        void add(std::uint64_t epoch,std::uint64_t source,std::uint64_t output,Stage stage,
                 Fields fields,const scene_source::Camera *camera,const scene_source::Matrix *model) noexcept {
            if (size==limit) {++dropped;return;}
            auto &event=events[size++];
            event.epoch=epoch;event.source=source;event.output=output;
            event.stage=stage;event.fields=fields;
            event.has_camera=bool(camera);event.has_model=bool(model);
            if(camera)event.camera=*camera;
            if(model)event.model=*model;
        }

        void finish(std::FILE *out,const char *name) const noexcept {
            for (std::size_t i=0;i<size;++i) {
                const auto &event=events[i];
                const auto &layout=columns[static_cast<std::size_t>(event.stage)];
                std::fprintf(out,"[at1-scene-trace] lane=%s seq=%zu stage=%s epoch=%llu source=%llu output=%llu",
                    name,i,layout.name,number(event.epoch),number(event.source),number(event.output));
                for (std::size_t j=0;j<layout.keys.size() && layout.keys[j];++j) {
                    const std::string_view key=layout.keys[j];
                    if(key.ends_with("_ns"))
                        std::fprintf(out," %s=%lld",layout.keys[j],static_cast<long long>(signed_ns(event.fields[j])));
                    else std::fprintf(out," %s=%llu",layout.keys[j],number(event.fields[j]));
                }
                if (event.has_camera) {
                    const auto &c=event.camera;
                    std::fprintf(out," camera=%llu generation=%llu sample=%llu camera_epoch=%llu camera_ns=%lld",
                        number(c.identity),number(c.generation),number(c.sample),number(c.time.epoch),
                        static_cast<long long>(c.time.time_ns));
                    vectors(out,"view",c.view);vectors(out,"projection",c.projection);vectors(out,"axes",c.axes);
                    const std::array pose{c.eye,c.bias_zoom};vectors(out,"eye_bias",pose);
                }
                if(event.has_model)vectors(out,"model",event.model);
                std::fputc('\n',out);
            }
            std::fprintf(out,"[at1-scene-trace-summary] lane=%s records=%zu dropped=%zu\n",name,size,dropped);
        }

        static unsigned long long number(std::uint64_t n) noexcept {return static_cast<unsigned long long>(n);}
        template<std::size_t N>
        static void vectors(std::FILE *out,const char *label,const std::array<scene_source::Vector,N> &matrix) noexcept {
            std::fprintf(out," %s=",label);
            for (std::size_t i=0;i<N;++i)
                for (std::size_t j=0;j<4;++j)
                    // Exact input bits, including signed zero and NaN payloads.
                    std::fprintf(out,"%s%08x",i||j ? "," : "",std::bit_cast<std::uint32_t>(matrix[i][j]));
        }
    };
    Lane ee_,graphics_;
    const std::uint64_t first_,last_;
public:
    Journal(std::uint64_t first,std::uint64_t last):first_(first),last_(last) {}
    bool includes(std::uint64_t source) const noexcept {return first_<=source && source<=last_;}
    void ee(std::uint64_t epoch,std::uint64_t source,Stage stage,Fields values,const scene_source::Camera *camera) noexcept {
        if(includes(source))ee_.add(epoch,source,0,stage,values,camera,nullptr);
    }
    void graphics(const Key &key,Stage stage,Fields values,const scene_source::Camera *camera,
                  const scene_source::Matrix *model) noexcept {
        graphics_.add(key.epoch,key.source,key.output,stage,values,camera,model);
    }
    void finish(std::FILE *out) const noexcept {
        ee_.finish(out,"ee");
        graphics_.finish(out,"graphics");
    }
};

// Startup allocates once before workers start. While running, each lane has
// one owner, with no locks, logging, clocks or GPU work in its append path.
inline std::unique_ptr<Journal> journal;
inline thread_local Key *active{};

using PendingSource=std::uint64_t (*)();
inline PendingSource pending_source{};
inline std::uint64_t authored_source() noexcept {return pending_source ? pending_source() : 0;}

inline void start(PendingSource source) {
    const auto *env=std::getenv("AT1_SCENE_TRACE");
    if(!env || !*env)return;
    const std::string_view range(env);
    const auto cut=range.find(':');
    std::uint64_t first{},last{};
    const auto parse=[](std::string_view text,std::uint64_t &value) {
        const auto result=std::from_chars(text.data(),text.data()+text.size(),value);
        return result.ec==std::errc{} && result.ptr==text.data()+text.size();
    };
    if(cut==range.npos || !parse(range.substr(0,cut),first) || !parse(range.substr(cut+1),last) || !first || last<first) {
        std::fputs("[at1-scene-trace] expected AT1_SCENE_TRACE=first:last (source tokens)\n",stderr);
        return;
    }
    journal=std::make_unique<Journal>(first,last);
    pending_source=source;
}

inline void finish(std::FILE *out) noexcept {
    // The host has joined EE and graphics and drained WSI.
    if(journal)journal->finish(out);
}

class Scope {
    Key key_;
    Key *const previous_=active;
public:
    explicit Scope(std::uint64_t source,std::uint64_t epoch=0,std::uint64_t output=0) noexcept {
        if(journal) {
            key_.epoch=epoch;key_.source=source;key_.output=output;
            active=journal->includes(source) ? &key_ : nullptr;
        }
    }
    ~Scope() {if(journal)active=previous_;}
    Scope(const Scope &)=delete;
    Scope &operator=(const Scope &)=delete;
};

inline void ee(std::uint64_t epoch,std::uint64_t source,Stage stage,Fields values,
               const scene_source::Camera *camera=nullptr) noexcept {
    if(journal)journal->ee(epoch,source,stage,values,camera);
}
inline bool observing() noexcept {return active!=nullptr;}

inline void graphics(Stage stage,Fields values,const scene_source::Camera *camera=nullptr,
                     const scene_source::Matrix *model=nullptr) noexcept {
    if(active)journal->graphics(*active,stage,values,camera,model);
}

enum class WorldRoute : unsigned { output, physical, prefix };

inline void world(const scene_source::Camera &camera,const scene_source::WorldDraw &object,
                  std::int64_t time,std::size_t action,unsigned visibility,WorldRoute route) noexcept {
    if(!active)return;
    const Key::WorldKey mark{camera.identity,camera.generation,camera.sample,
        unsigned(object.space),unsigned(route),object.source.kind,visibility,object.floor_plane_count,bool(object.program)};
    for (std::size_t i=0;i<active->world_count;++i)
        if(active->world[i]==mark)return;
    if(active->world_count==active->world.size())return;
    active->world[active->world_count++]=mark;
    graphics(Stage::world,{ns(time),action,mark.space,object.resource,object.instance,mark.visibility,mark.clip_planes,
              mark.route,mark.qmap,mark.program},
             &camera,&object.model);
}

} // namespace ps2::scene_trace
