#pragma once
#include "at1_geometry.hpp"
#include "at1_model_collection.hpp"
#include "at1_model_transform.hpp"
#include "at1_scene_camera.hpp"
#include "at1_visual_state.hpp"
#include "at1_motion_accent.hpp"
#include "ps2/fpu.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include "ps2/system.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <numbers>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <vector>

namespace ps2::hip_pose {
using scene_source::Matrix;
using scene_source::Vector;
using Word = std::uint32_t;
using Resources = at1_geometry::WorldResources;
constexpr unsigned joint_stride = 64;
constexpr unsigned clip_stride = 144;
constexpr unsigned block_header = 16;
constexpr Vector origin{0.f, 0.f, 0.f, 1.f};
constexpr Matrix identity{{{1.f,0.f,0.f,0.f}, {0.f,1.f,0.f,0.f}, {0.f,0.f,1.f,0.f}, origin}};

inline unsigned address(unsigned value) { return value & 0x1fffffffu; }
inline unsigned ptr(unsigned at) { return address(ld32(at)); }
inline unsigned extent(unsigned at, std::uint64_t bytes) {
    if (at<16 || at>kRamSize || bytes>kRamSize-at)
        throw std::runtime_error("HiP pose resource exceeds RAM");
    return unsigned(bytes);
}

template<class T> T read(unsigned at) {
    extent(at,sizeof(T));
    T value;
    std::memcpy(&value,ram_access_range(at,sizeof(T)),sizeof(T));
    return value;
}
inline Word bits(float x) { return std::bit_cast<Word>(x); }
inline float value(Word x) { return std::bit_cast<float>(x); }
inline void store(unsigned at, Word word) {
    if (ld32(at)!=word) st32(at,word);
}
inline bool store(unsigned at, const Vector &v) {
    const auto words=std::bit_cast<std::array<Word,4>>(v);
    if (read<std::array<Word,4>>(at)==words) return false;
    Reg128 raw;
    std::memcpy(&raw,words.data(),16);
    st128(at,raw);
    return true;
}
inline bool store(unsigned at, const Matrix &m) {
    bool changed=false;
    for (unsigned col=0;col<4;++col) changed|=store(at+16*col,m[col]);
    return changed;
}

struct Watch {
    unsigned at{}, bytes{};
    std::shared_ptr<const Resources::InputRevision> revision;
    std::uint64_t sampled{};

    template<class Tag> bool bind(unsigned source, unsigned size,
            std::span<const std::pair<Word,unsigned>> ranges={}) {
        if (at==source && bytes==size && revision && revision->value) return false;
        extent(source,size);
        auto lease=at1_geometry::world_resources.watch_input<Tag>(source,size,ranges);
        if (!lease) throw std::runtime_error("HiP pose could not bind its resource");
        at=source;
        bytes=size;
        revision=std::move(lease);
        sampled=0;
        return true;
    }
    bool changed() const { return revision && revision->value!=sampled; }
    void sample() { if (revision) sampled=revision->value; }
};

template<class T> const T &owner(unsigned at, unsigned bytes) {
    auto &resources=at1_geometry::world_resources;
    if (const auto found=resources.get_attachment<T>(at,0); found.first) return *found.first;
    extent(at,bytes);
    if (!resources.watch_input<T>(at,bytes))
        throw std::runtime_error("HiP pose could not bind its owner");
    return *resources.get_attachment<T>(at,0).first;
}

// VU's truncation matters on Clip guard planes, where zero is outside.
// The regular model matrix products can use PC arithmetic.
inline Vector project(const Matrix &m, const Vector &p, unsigned terms=4) {
    Vector out{};
    for (unsigned lane=0;lane<4;++lane) {
        auto word=fp::mul(bits(m[0][lane]),bits(p[0]));
        for (unsigned column=1;column<terms;++column)
            word=fp::add(word,fp::mul(bits(m[column][lane]),bits(p[column])));
        out[lane]=value(word);
    }
    return out;
}
inline Matrix clip_product(const Matrix &a, const Matrix &b) {
    return {project(a,b[0]),project(a,b[1]),project(a,b[2]),project(a,b[3])};
}
inline Vector transform(const Matrix &m, const Vector &p) {
    Vector result{};
    for (unsigned axis=0;axis<4;++axis)
        result[axis]=m[0][axis]*p[0]+m[1][axis]*p[1]+m[2][axis]*p[2]+m[3][axis]*p[3];
    return result;
}

inline Vector compose(const Vector &a, const Vector &b) {
    return {a[3]*b[0]+a[0]*b[3]+a[1]*b[2]-a[2]*b[1],
            a[3]*b[1]+a[1]*b[3]+a[2]*b[0]-a[0]*b[2],
            a[3]*b[2]+a[2]*b[3]+a[0]*b[1]-a[1]*b[0],
            a[3]*b[3]-a[0]*b[0]-a[1]*b[1]-a[2]*b[2]};
}
inline float half_sine(float x) {
    const float x2=x*x, x3=x*x2, x5=x3*x2, x7=x5*x2, x9=x7*x2;
    return x+x3*value(0xbe2aaaa4u)+x5*value(0x3c08873eu)+
        x7*value(0xb94fb21fu)+x9*value(0x362e9c14u);
}
inline Vector joint_orientation(const Vector &euler, unsigned order) {
    constexpr std::array<std::array<unsigned,3>,6> axes{{
        {{0,1,2}}, {{0,2,1}}, {{1,0,2}}, {{1,2,0}}, {{2,0,1}}, {{2,1,0}}
    }};
    std::array<Vector,3> axis_rotation{};
    if(euler[0]==0.f && euler[1]==0.f && euler[2]==0.f)return origin;
    for (unsigned axis=0;axis<3;++axis) {
        const auto angle=euler[axis];
        if(angle==0.f) {
            axis_rotation[axis][3]=half_sine(.5f*value(0x40490fdbu));
            continue;
        }
        const auto steps=std::int64_t(std::bit_cast<std::int32_t>(
            fp::cvt_w_s(fp::mul(bits(angle),0x3ea2f983u))));
        const auto turns=(steps+(steps<0 ? -1 : 1))/2;
        const float reduced=angle-float(turns)*value(0x40c90fdbu);
        axis_rotation[axis][axis]=half_sine(.5f*reduced);
        axis_rotation[axis][3]=half_sine(.5f*(value(0x40490fdbu)-std::abs(reduced)));
    }
    const auto n=std::has_single_bit(order) ? unsigned(std::countr_zero(order)) : 8u;
    const auto &axis=axes[n>=6 && n<=11 ? n-6 : 2];
    return compose(compose(axis_rotation[axis[0]],axis_rotation[axis[1]]),axis_rotation[axis[2]]);
}
inline Matrix rotation(const Vector &euler, unsigned order) {
    if(euler[0]==0.f && euler[1]==0.f && euler[2]==0.f)return identity;
    const auto [x,y,z,w]=joint_orientation(euler,order);
    const auto xx=2*x*x, yy=2*y*y, zz=2*z*z, xy=2*x*y, xz=2*x*z, yz=2*y*z;
    const auto wx=2*w*x, wy=2*w*y, wz=2*w*z;
    return {{{1-yy-zz,xy+wz,xz-wy,0}, {xy-wz,1-xx-zz,yz+wx,0},
             {xz+wy,yz-wx,1-xx-yy,0}, origin}};
}

struct JointLayout {};
struct Pivots {};
struct ClipLayout {};

inline unsigned row_count(unsigned block) {
    return unsigned(std::max(0,std::bit_cast<std::int32_t>(ld32(block+12))));
}

struct LocalJoint {
    Vector translation, euler, scale;
};
static_assert(sizeof(LocalJoint)==48);

enum class Interpolation : unsigned { linear, step=1, hermite=4, bezier=8, hold=16 };
// No reader owns a shared "preparing" state. A suspended renderer cannot
// hold an EE Anime callback behind a once flag. Both can calculate the same
// immutable interval, and only the winning allocation is kept by the clip.
class CubicIntervalCache {
    static_assert(std::atomic<const Vector *>::is_always_lock_free);
    const std::size_t count_;
    std::unique_ptr<std::atomic<const Vector *>[]> published_;
public:
    explicit CubicIntervalCache(std::size_t count)
        :count_(count),published_(std::make_unique<std::atomic<const Vector *>[]>(count)) {
        for(std::size_t i=0;i<count_;++i)published_[i].store(nullptr,std::memory_order_relaxed);
    }
    CubicIntervalCache(const CubicIntervalCache &)=delete;
    CubicIntervalCache &operator=(const CubicIntervalCache &)=delete;
    ~CubicIntervalCache() {
        // Readers retain the immutable clip, which owns this cache.
        for(std::size_t i=0;i<count_;++i)delete[] published_[i].load(std::memory_order_relaxed);
    }
    template<class Build> const Vector *get(unsigned index,Build &&build) const {
        auto &slot=published_[index];
        if(const auto *ready=slot.load(std::memory_order_acquire))return ready;
        auto candidate=build();
        const Vector *expected=nullptr;
        if(slot.compare_exchange_strong(expected,candidate.get(),
                                        std::memory_order_acq_rel,std::memory_order_acquire))
            return candidate.release();
        return expected;
    }
};

class CubicKeys {
    const std::vector<Vector> controls_;
    const unsigned stride_;
    const Interpolation interpolation_;
    CubicIntervalCache coefficients_;
public:
    CubicKeys(std::vector<Vector> keys,unsigned stride,Interpolation interpolation)
        :controls_(std::move(keys)),stride_(stride),interpolation_(interpolation),
         coefficients_(controls_.size()/stride) {}
    const Vector *interval(unsigned index) const {
        return coefficients_.get(index,[&] {
            constexpr Matrix hermite{{{2,-3,0,1},{-2,3,0,0},{1,-2,1,0},{1,-1,0,0}}};
            constexpr Matrix bezier{{{-1,3,-3,1},{3,-6,3,0},{-3,3,0,0},{1,0,0,0}}};
            const auto &basis=interpolation_==Interpolation::hermite ? hermite : bezier;
            const auto *controls=controls_.data()+index*stride_;
            auto values=std::make_unique<Vector[]>(stride_);
            for(unsigned i=0;i<stride_;++i)values[i]=project(basis,controls[i]);
            return values;
        });
    }
};

struct Track {
    Interpolation interpolation{};
    std::array<bool,3> group{};
    std::vector<Word> times;
    bool ordered{};
    unsigned joint{};

    unsigned interval(double frame) const {
        if (times.size()<2) return 0;
        if (ordered) {
            if (frame<times.front()) return 0;
            const auto end=std::lower_bound(times.begin()+1,times.end(),frame);
            return end==times.end() ? 0u : unsigned(end-times.begin()-1);
        }
        for (unsigned i=0;i+1<times.size();++i)
            if (frame>=times[i] && frame<=times[i+1]) return i;
        return 0;
    }
    bool cubic() const {
        return interpolation==Interpolation::hermite || interpolation==Interpolation::bezier;
    }
    unsigned groups() const { return unsigned(group[0])+unsigned(group[1])+unsigned(group[2]); }
    void set_keys(std::vector<Vector> values) {
        if(cubic() && !values.empty()) {
            cubic_keys=std::make_shared<const CubicKeys>(std::move(values),3u*groups(),interpolation);
            keys.clear();
        } else {
            keys=std::move(values);
            cubic_keys.reset();
        }
    }
    bool has_keys() const noexcept {return bool(cubic_keys) || !keys.empty();}
    struct Phase {unsigned index;float t;};
    bool stepped() const {return interpolation==Interpolation::step || times.size()==1;}
    template<class Time> Phase locate(Time frame) const {
        const auto index=interval(frame);
        float t=0.f;
        if (!stepped()) {
            Word fcr=0;
            t=value(fp::ee::div(fcr,bits(float(frame-times[index])),bits(float(times[index+1]-times[index]))));
        }
        return {index,t};
    }
    template<class Time> void sample(LocalJoint &local,Time frame) const {
        if(has_keys())sample(local,locate(frame));
    }
    void sample(LocalJoint &local,Phase phase) const {
        const auto [index,t]=phase;
        const auto active=groups();
        const bool step=stepped();
        const auto *polynomials=cubic_keys ? cubic_keys->interval(index) : nullptr;
        constexpr std::array channels{&LocalJoint::translation,&LocalJoint::euler,&LocalJoint::scale};
        unsigned component=index*active;
        for (unsigned g=0;g<group.size();++g) {
            if (!group[g]) continue;
            Vector sampled{};
            if (polynomials) {
                for (unsigned axis=0;axis<3;++axis) {
                    const auto &p=*polynomials++;
                    sampled[axis]=((p[0]*t+p[1])*t+p[2])*t+p[3];
                }
            } else {
                sampled=keys[component++];
                if (!step) {
                    const auto &next=keys[component-1+active];
                    for (unsigned axis=0;axis<3;++axis)
                        sampled[axis]=(1.f-t)*sampled[axis]+t*next[axis];
                    sampled[3]=0.f;
                }
            }
            local.*channels[g]=sampled;
        }
    }
private:
    std::vector<Vector> keys;
    std::shared_ptr<const CubicKeys> cubic_keys;
};

// One immutable decoded clip serves both the 60 Hz simulation and arbitrary
// visual timestamps. The retail graph reduces the cursor in track order,
// including tracks targeting different joints; preserve that authored rule.
struct AnimationClip {
    std::vector<Track> tracks;
    std::vector<unsigned> destinations;

    AnimationClip()=default;
    AnimationClip(std::vector<Track> authored,unsigned joint_count)
        :tracks(std::move(authored)),joint_tracks_(joint_count),bindings_(tracks.size()) {
        // A wrapped cursor is nonnegative and below its previous modulus.
        // The first negative fractional input can round up to the modulus
        // when adding the period; retain its first equal-period reduction.
        for(unsigned i=0;i<tracks.size();++i) {
            const auto &times=tracks[i].times;
            const auto period=times.empty() ? 0u : times.back();
            if(periods_.empty() || period<periods_.back() ||
               (period && periods_.size()==1 && period==periods_.back()))
                periods_.push_back(period);
            auto &binding=bindings_[i];
            binding.clock=unsigned(periods_.size()-1);
            // Adjacent tracks often share authored time keys. Compare the
            // complete grid once, including its cursor reduction and step mode.
            if(i && binding.clock==bindings_[i-1].clock &&
               tracks[i].ordered==tracks[i-1].ordered && tracks[i].stepped()==tracks[i-1].stepped() &&
               times==tracks[i-1].times)
                binding.grid=bindings_[i-1].grid;
            else binding.grid=i;
        }
        for(auto i=tracks.size();i--;) {
            const auto &track=tracks[i];
            auto &joint=joint_tracks_.at(track.joint);
            bindings_[i].next=joint.first;
            joint.first=unsigned(i);
            if(track.has_keys())for(unsigned g=0;g<3;++g)joint.keyed[g]|=track.group[g];
        }
        for(unsigned i=0;i<joint_count;++i)if(joint_tracks_[i].first!=~0u)destinations.push_back(i);
    }
    template<class Time> static Time wrap(Time frame,Word period) {
        if(!period)return 0;
        if constexpr(std::is_integral_v<Time>)return frame%period;
        else {
            if(frame>=0 && frame<period)return frame;
            const auto cursor=std::fmod(frame,double(period));
            return cursor<0 ? cursor+period : cursor;
        }
    }
    struct IntervalCache {
        unsigned grid=~0u;
        Track::Phase phase{};

        template<class Time> void sample(const Track &track,unsigned next_grid,Time frame,LocalJoint &local) {
            if(!track.has_keys())return;
            if(grid!=next_grid) {
                grid=next_grid;
                phase=track.locate(frame);
            }
            track.sample(local,phase);
        }
    };
    template<class Time> void sample(Time frame,std::span<LocalJoint> joints) const {
        IntervalCache interval;
        unsigned clock=~0u;
        for(unsigned i=0;i<tracks.size();++i) {
            const auto &track=tracks[i];
            const auto &binding=bindings_[i];
            if(clock!=binding.clock) {
                clock=binding.clock;
                frame=wrap(frame,periods_[clock]);
            }
            interval.sample(track,binding.grid,frame,joints[track.joint]);
        }
    }
    void visual_clocks(double frame,std::vector<double> &cursors) const {
        cursors.resize(periods_.size());
        for(std::size_t i=0;i<periods_.size();++i)cursors[i]=frame=wrap(frame,periods_[i]);
    }
    void sample_joint(unsigned joint,std::span<const double> clocks,LocalJoint &local,IntervalCache &interval) const {
        if(joint>=joint_tracks_.size())return;
        for(auto i=joint_tracks_[joint].first;i!=~0u;i=bindings_[i].next)
            interval.sample(tracks[i],bindings_[i].grid,clocks[bindings_[i].clock],local);
    }
    void sample_joint(unsigned joint,std::span<const double> clocks,LocalJoint &local) const {
        IntervalCache interval;
        sample_joint(joint,clocks,local,interval);
    }
    const std::array<bool,3> &keyed_channels(unsigned joint) const {return joint_tracks_[joint].keyed;}
    bool continuous_channel(unsigned joint,unsigned channel) const noexcept {
        if(joint>=joint_tracks_.size() || !joint_tracks_[joint].keyed[channel])return false;
        for(auto i=joint_tracks_[joint].first;i!=~0u;i=bindings_[i].next) {
            const auto &track=tracks[i];
            if(track.has_keys() && track.group[channel] &&
               (track.interpolation==Interpolation::step || track.interpolation==Interpolation::hold))return false;
        }
        return true;
    }
    std::size_t joint_count() const noexcept {return joint_tracks_.size();}
private:
    struct Binding {unsigned clock{},next{},grid{};};
    struct JointTracks {unsigned first=~0u;std::array<bool,3> keyed{};};
    std::vector<Word> periods_;
    std::vector<JointTracks> joint_tracks_;
    std::vector<Binding> bindings_;
};

// The clip is the default author for its keyed channels. Only real edits
// after the last Anime callback can change that ownership. An immutable pose
// carries the sparse exceptions, not a second dense copy of the joint table.
class VisualChannelOwnership {
    using Fields=std::array<bool,3>;
    std::vector<std::pair<unsigned,std::uint8_t>> edits_;
public:
    void record(const AnimationClip &clip,unsigned joint,
                const LocalJoint &source,const LocalJoint &anime) {
        const auto &keyed=clip.keyed_channels(joint);
        const auto mask=std::uint8_t(
            (keyed[0] && source.translation!=anime.translation ? 1u : 0u) |
            (keyed[1] && source.euler!=anime.euler ? 2u : 0u) |
            (keyed[2] && source.scale!=anime.scale ? 4u : 0u));
        if(mask)edits_.emplace_back(joint,mask);
    }
    void finish() {std::sort(edits_.begin(),edits_.end());}
    std::size_t size() const noexcept {return edits_.size();}
    Fields fields(const AnimationClip &clip,unsigned joint,const LocalJoint &source) const {
        if(joint>=clip.joint_count())return {true,true,true};
        const auto &keyed=clip.keyed_channels(joint);
        const auto at=std::lower_bound(edits_.begin(),edits_.end(),joint,
            [](const auto &entry,unsigned index){return entry.first<index;});
        const auto mask=at!=edits_.end() && at->first==joint ? at->second : 0u;
        // The old complete source comparison also treats a NaN as unequal
        // to itself. For an untouched joint that is the only possible
        // exception to Anime's default ownership. Observe it on selection,
        // not in a second full source-side pass over Anime outputs.
        return {!keyed[0] || bool(mask&1u) || source.translation!=source.translation,
                !keyed[1] || bool(mask&2u) || source.euler!=source.euler,
                !keyed[2] || bool(mask&4u) || source.scale!=source.scale};
    }
};

struct AnimationClock {
    std::shared_ptr<const AnimationClip> clip;
    scene_source::VisualTime source;
    std::int64_t start_ns{};
    Word frame{};
    double rate{60.};

    void publish(std::shared_ptr<const AnimationClip> next,Word cursor,
                 scene_source::VisualTime time,bool external_clock) {
        const bool same=clip==next && source.epoch==time.epoch && time.time_ns>=source.time_ns;
        const bool forward=same && cursor==Word(frame+1u);
        const bool stationary=same && cursor==frame;
        if(!same || (!forward && !stationary))start_ns=time.time_ns;
        // A forced clock can intentionally hold a pose. Local clocks advance
        // only in the EE callback; sampling a render never writes that cursor.
        rate=external_clock && stationary ? 0. : 60.;
        clip=std::move(next);frame=cursor;source=time;
    }
};
inline scene_source::VisualTime visual_time() {
    return {scene_source::visual_epoch,scene_source::source_time_ns(ps2::now(),ps2::kEeClock)};
}

struct JointChannels {
    struct Row {
        LocalJoint local;
        unsigned parent, next_edit{};
        std::uint64_t modified{};
    };
    mutable std::vector<Row> rows;
    mutable Watch layout;
    mutable std::uint64_t generation{}, revision{};
    mutable unsigned rotation_order{};
    mutable AnimationClock animation;
    // EE-only Anime outputs before subsequent camera/procedural edits. Only
    // joints in the edit chain can differ in keyed channels at publication.
    mutable std::vector<LocalJoint> clip_sample;
    mutable unsigned first_edit=~0u;
    mutable std::uint64_t clip_sample_revision{},animation_revision{};

    void import(unsigned block) const {
        const auto count=row_count(block);
        const auto bytes=extent(block,block_header+std::uint64_t(joint_stride)*count);
        const std::array ranges{std::pair{block+8,8u}};
        layout.bind<JointLayout>(block,bytes,ranges);
        std::vector<Row> imported;
        imported.reserve(count);
        for(unsigned index=0;index<count;++index) {
            const auto row=block+block_header+joint_stride*index;
            imported.push_back({read<LocalJoint>(row),ld32(row+52)});
        }
        rows=std::move(imported);
        rotation_order=ld32(block+8)&0xfc0u;
        generation=revision=at1_geometry::world_resources.next_revision();
        animation={};clip_sample.clear();first_edit=~0u;clip_sample_revision=animation_revision=0;
        layout.sample();
    }

    void update(Row &row,const LocalJoint &local) const {
        row.local=local;
        row.modified=revision=at1_geometry::world_resources.next_revision();
    }

    void replace(unsigned index,const LocalJoint &local) const {
        auto &row=rows.at(index);
        if(!std::memcmp(&row.local,&local,sizeof(local)))return;
        if(animation.clip && row.modified<=clip_sample_revision) {
            row.next_edit=first_edit;
            first_edit=index;
        }
        update(row,local);
    }

    void apply_animation(unsigned index,const LocalJoint &local) const {
        auto &row=rows[index];
        if(std::memcmp(&row.local,&local,sizeof(local)))update(row,local);
    }
    VisualChannelOwnership visual_ownership() const {
        VisualChannelOwnership result;
        if(!animation.clip)return result;
        if(clip_sample.size()!=rows.size() || animation.clip->joint_count()!=rows.size())
            throw std::logic_error("Invalid Anime joint channel count");
        for(auto index=first_edit;index!=~0u;index=rows[index].next_edit)
            result.record(*animation.clip,index,rows[index].local,clip_sample[index]);
        result.finish();
        return result;
    }
};

inline const JointChannels &joint_channels(unsigned block) {
    extent(block,block_header);
    auto &resources=at1_geometry::world_resources;
    auto channels=resources.get_attachment<JointChannels>(block,0).first;
    if(!channels) {
        const auto bytes=extent(block,block_header+std::uint64_t(joint_stride)*row_count(block));
        if(!resources.watch_input<JointLayout>(block,bytes,{{block+8,8}}))
            throw std::runtime_error("HiP Joint channels have no source allocation");
        channels=resources.get_attachment<JointChannels>(block,0).first;
    }
    if(!channels->generation || channels->layout.changed())channels->import(block);
    return *channels;
}

inline void joint_state(state::Stream &stream) {
    struct EditedRow { unsigned index; LocalJoint local; };
    stream.tag("hip-joints");
    if(stream.saving()) {
        std::vector<std::pair<unsigned,std::vector<EditedRow>>> live;
        at1_geometry::world_resources.visit_attachments<JointChannels>([&](unsigned block,const auto &owner) {
            if(owner.layout.changed())return;
            std::vector<EditedRow> edits;
            for(unsigned index=0;index<owner.rows.size();++index)
                if(const auto &row=owner.rows[index];row.modified)edits.push_back({index,row.local});
            if(!edits.empty())live.emplace_back(block,std::move(edits));
        });
        stream.count(live.size());
        for(auto &[block,edits]:live) {
            stream.pod(block);
            stream.vec(edits);
        }
        return;
    }
    std::vector<std::pair<unsigned,std::vector<EditedRow>>> restored;
    unsigned previous=0;
    const auto count=stream.count(0);
    for(unsigned i=0;i<count;++i) {
        unsigned block{};
        stream.pod(block);
        if(block<=previous || (block&15u))throw std::runtime_error("Invalid HiP Joint identity");
        previous=block;
        extent(block,block_header);
        const auto rows=row_count(block);
        extent(block,block_header+std::uint64_t(joint_stride)*rows);
        std::vector<EditedRow> edits;
        stream.vec(edits);
        unsigned next=0;
        for(const auto &[index,local]:edits) {
            if(index<next || index>=rows)throw std::runtime_error("Invalid HiP Joint index");
            next=index+1;
        }
        restored.emplace_back(block,std::move(edits));
    }
    for(const auto &[block,edits]:restored) {
        const auto &channels=joint_channels(block);
        for(const auto &[index,local]:edits)channels.replace(index,local);
    }
}

using JointTransform=scene_source::JointMatrices;
static_assert(sizeof(JointTransform)==2*sizeof(Matrix));

struct SkeletonPublication {
    scene_source::VisualTime time;
    std::shared_ptr<const scene_source::WorldAnimation> pose;
    bool covers(std::int64_t game_time_ns) const noexcept {
        return time.time_ns>=0 && game_time_ns>=time.time_ns-scene_source::visual_history_ns;
    }
};
using SkeletonChannel=visual_state::CoefficientChannel<SkeletonPublication>;

// Resource membership and numeric author updates are independent. A retained
// model can follow its hierarchy even when culling omits a new raster draw.
// Each binding also owns its original immutable publication: a producer that
// runs ahead of the supported history cannot rewrite a stalled older image.
class SkeletonBinding final : public scene_source::WorldAnimation {
    std::shared_ptr<const SkeletonChannel> channel_;
    std::shared_ptr<const SkeletonPublication> captured_;
public:
    SkeletonBinding(std::shared_ptr<const SkeletonChannel> channel,
                    std::shared_ptr<const SkeletonPublication> captured)
        :channel_(std::move(channel)),captured_(std::move(captured)) {}
    std::shared_ptr<const scene_source::WorldAnimation> lease_at(std::int64_t game_time_ns) const override {
        const auto current=visual_state::observe_channel(channel_);
        return current && current->time.epoch==captured_->time.epoch && current->covers(game_time_ns)
            ? current->pose : captured_->pose;
    }
    bool sample(std::int64_t game_time_ns,unsigned joint,Matrix &world,Matrix &normal) const override {
        const auto pose=lease_at(game_time_ns);
        return pose && pose->sample(game_time_ns,joint,world,normal);
    }
};

struct HierarchyJoint {
    unsigned ordinal{},parent{};
    Vector pivot{};
};
struct SkeletonTopology {
    std::vector<HierarchyJoint> order;
    std::vector<unsigned> position;

    explicit SkeletonTopology(std::vector<HierarchyJoint> nodes):order(std::move(nodes)) {
        for(const auto &node:order)
            if(node.ordinal>=position.size())position.resize(node.ordinal+1,~0u);
        for(unsigned i=0;i<order.size();++i)position[order[i].ordinal]=i;
    }
};
inline JointTransform compose_joint(const LocalJoint &channels,const Vector &pivot,
        const Matrix &parent_world,const Matrix &parent_normal,unsigned rotation_order,
        const Matrix *sampled_rotation=nullptr) {
    auto basis=sampled_rotation ? *sampled_rotation : rotation(channels.euler,rotation_order);
    Matrix local=basis;
    auto translation=channels.translation;
    const auto rotated_pivot=transform(basis,pivot);
    for(unsigned axis=0;axis<3;++axis) {
        translation[axis]+=pivot[axis]-rotated_pivot[axis];
        for(unsigned lane=0;lane<3;++lane)local[axis][lane]*=channels.scale[axis];
    }
    translation[3]=1.f;local[3]=translation;
    const auto position=scene_camera::multiply(parent_world,local);
    basis=scene_camera::multiply(parent_normal,basis);basis[3]=origin;
    return {position,basis};
}

// Distinguish a new publication even when the allocator reuses its address.
// A standalone thread can thus reuse its joint storage without retaining a pose.
inline std::uint64_t skeleton_publication_id() noexcept {
    static std::atomic<std::uint64_t> next{1};
    return next.fetch_add(1,std::memory_order_relaxed);
}
using LocalPose=std::shared_ptr<const std::vector<LocalJoint>>;
// Each reader memoizes its own paths. A retained image and a gameplay query
// can sample the same publication concurrently without sharing writable rows.
struct JointPathCache {
    struct Joint {JointTransform pose; std::uint64_t revision{}; unsigned child{};};
    std::vector<Joint> joints;

    template<class Revision,class Compose> const JointTransform &at(unsigned joint,Revision revision,
            const SkeletonTopology &topology,const JointTransform &root,Compose compose) {
        if(joints.size()<topology.position.size())joints.resize(topology.position.size());
        if(joints[joint].revision==revision(joint))return joints[joint].pose;
        unsigned child=~0u,ancestor=joint;
        while(ancestor!=~0u && joints[ancestor].revision!=revision(ancestor)) {
            joints[ancestor].child=child;
            child=ancestor;
            ancestor=topology.order[topology.position[ancestor]].parent;
        }
        auto parent=ancestor==~0u ? &root : &joints[ancestor].pose;
        while(child!=~0u) {
            const auto &node=topology.order[topology.position[child]];
            auto &row=joints[child];
            row.pose=compose(node,*parent);
            row.revision=revision(child);
            parent=&row.pose;child=row.child;
        }
        return joints[joint].pose;
    }
};

class ExactClipPose {
    // Rows outside the active Hrchy keep the last value authored for them.
    std::shared_ptr<const std::vector<JointTransform>> fallback_;
    std::shared_ptr<const SkeletonTopology> topology_;
    LocalPose channels_;
    JointTransform root_;
    unsigned rotation_order_{};
    const std::uint64_t revision_=skeleton_publication_id();
    std::uint64_t fallback_revision_=revision_;
    std::vector<std::uint64_t> branches_;
    std::uint64_t branch_revision(unsigned joint) const {return branches_.empty() ? revision_ : branches_[joint];}
    bool owns(unsigned joint) const {
        return topology_ && joint<topology_->position.size() && topology_->position[joint]!=~0u;
    }
public:
    explicit ExactClipPose(std::vector<JointTransform> imported)
        :fallback_(std::make_shared<const std::vector<JointTransform>>(std::move(imported))) {}
    ExactClipPose(const ExactClipPose &previous,JointPathCache &source_cache,
            std::shared_ptr<const SkeletonTopology> topology,LocalPose channels,
            const Matrix &world,const JointChannels &joints,bool rebind,std::uint64_t prior_revision)
        :fallback_(previous.fallback_),topology_(std::move(topology)),channels_(std::move(channels)),
         root_{world,world},rotation_order_(joints.rotation_order),fallback_revision_(previous.fallback_revision_) {
        root_.normal[3]=origin;
        if(!rebind) {
            branches_.resize(topology_->position.size());
            for(const auto &node:topology_->order) {
                const bool inherited=node.parent!=~0u && branches_[node.parent]==revision_;
                branches_[node.ordinal]=inherited || joints.rows[node.ordinal].modified>prior_revision ?
                    revision_ : previous.joint_revision(node.ordinal);
            }
        }
        if(!previous.topology_ || previous.topology_==topology_)return;
        std::shared_ptr<std::vector<JointTransform>> retired;
        for(const auto &node:previous.topology_->order)if(!owns(node.ordinal)) {
            if(!retired)retired=std::make_shared<std::vector<JointTransform>>(*fallback_);
            (*retired)[node.ordinal]=previous.at(node.ordinal,source_cache);
        }
        if(retired) {fallback_=std::move(retired);fallback_revision_=revision_;}
    }
    std::size_t size() const {return fallback_->size();}
    const JointTransform *stored(unsigned joint) const {return owns(joint) ? nullptr : &fallback_->at(joint);}
    std::uint64_t joint_revision(unsigned joint) const {
        if(!owns(joint))return fallback_revision_;
        return branch_revision(joint);
    }
    const JointTransform &at(unsigned joint,JointPathCache &cache) const {
        if(!owns(joint))return fallback_->at(joint);
        return cache.at(joint,[&](unsigned i){return branch_revision(i);},*topology_,root_,[&](const HierarchyJoint &node,const JointTransform &parent) {
            return compose_joint((*channels_)[node.ordinal],node.pivot,parent.world,parent.normal,rotation_order_);
        });
    }
};

class ShapeJoint final : public scene_source::WorldJointPose {
    std::shared_ptr<const ExactClipPose> pose_;
    unsigned joint_;
    scene_source::DeferredResult<JointTransform> matrices_;
public:
    ShapeJoint(std::shared_ptr<const ExactClipPose> pose,unsigned joint):pose_(std::move(pose)),joint_(joint) {}
    std::uint64_t revision() const {return pose_->joint_revision(joint_);}
    bool ready() const {return matrices_.ready()!=nullptr;}
    const JointTransform &matrices() const override {
        return matrices_.get([&] {
            // Ancestor rows are shared by successive requests on this reader.
            // Gameplay and parallel graphics readers have independent caches.
            static thread_local JointPathCache paths;
            return pose_->at(joint_,paths);
        });
    }
};
struct ClipTransforms {
    mutable std::shared_ptr<const ExactClipPose> exact;
    mutable JointPathCache source_cache;
    mutable std::vector<std::weak_ptr<const ShapeJoint>> shape_joints;
    const JointTransform *stored_for_shape(unsigned joint) const {
        if(const auto *row=exact->stored(joint))return row;
        // A game-visible Clip test or attachment can already have solved
        // this branch. Publishing those words avoids composing it again.
        if(joint<source_cache.joints.size() && source_cache.joints[joint].revision==exact->joint_revision(joint))
            return &source_cache.joints[joint].pose;
        return nullptr;
    }
    std::shared_ptr<const ShapeJoint> shape_joint(unsigned joint) const {
        if(shape_joints.size()<=joint)shape_joints.resize(joint+1);
        if(auto prior=shape_joints[joint].lock();prior && prior->revision()==exact->joint_revision(joint))return prior;
        auto value=std::make_shared<const ShapeJoint>(exact,joint);
        shape_joints[joint]=value;
        return value;
    }
    const JointTransform &at(unsigned joint) const {return exact->at(joint,source_cache);}
    std::vector<JointTransform> materialize() const {
        std::vector<JointTransform> rows;
        rows.reserve(exact->size());
        for(unsigned joint=0;joint<exact->size();++joint)rows.push_back(at(joint));
        return rows;
    }
    mutable Watch layout;
    mutable std::uint64_t revision{};
    mutable bool published{};
    mutable std::shared_ptr<const scene_source::WorldAnimation> animation;
    mutable std::shared_ptr<SkeletonChannel> animation_updates;
    mutable scene_source::VisualTime animation_time;

    void import(unsigned block) const {
        const auto count=row_count(block);
        const auto bytes=extent(block,block_header+std::uint64_t(clip_stride)*count);
        const std::array ranges{std::pair{block+12,4u}};
        layout.bind<ClipLayout>(block,bytes,ranges);
        std::vector<JointTransform> rows;
        rows.reserve(count);
        for(unsigned i=0;i<count;++i)rows.push_back(read<JointTransform>(block+block_header+clip_stride*i+16));
        exact=std::make_shared<const ExactClipPose>(std::move(rows));
        source_cache={};shape_joints.clear();
        layout.sample();
        published=false;animation.reset();animation_updates.reset();animation_time={};
        revision=at1_geometry::world_resources.next_revision();
    }

    void publish(std::shared_ptr<const ExactClipPose> next) const {
        exact=std::move(next);
        revision=at1_geometry::world_resources.next_revision();
        published=true;
    }
};

inline std::shared_ptr<const ClipTransforms> clip_transforms(unsigned block) {
    auto &resources=at1_geometry::world_resources;
    auto pose=resources.get_attachment<ClipTransforms>(block,0).first;
    if(!pose) {
        extent(block,block_header);
        const auto bytes=extent(block,block_header+std::uint64_t(clip_stride)*row_count(block));
        if(!resources.watch_input<ClipLayout>(block,bytes,{{block+12,4}}))
            throw std::runtime_error("HiP Clip transforms have no source allocation");
        pose=resources.get_attachment<ClipTransforms>(block,0).first;
    }
    if(!pose->layout.revision || pose->layout.changed())pose->import(block);
    return pose;
}

inline void clip_state(state::Stream &stream) {
    stream.tag("hip-pose");
    if(stream.saving()) {
        std::vector<std::pair<unsigned,const ClipTransforms *>> live;
        at1_geometry::world_resources.visit_attachments<ClipTransforms>([&](unsigned block,const auto &pose) {
            if(pose.published && !pose.layout.changed())live.emplace_back(block,&pose);
        });
        stream.count(live.size());
        for(auto [block,pose]:live) {
            stream.pod(block);
            auto rows=pose->materialize();
            stream.vec(rows);
        }
        return;
    }
    std::vector<std::pair<unsigned,std::vector<JointTransform>>> restored;
    unsigned previous=0;
    const auto count=stream.count(0);
    for(unsigned i=0;i<count;++i) {
        unsigned block=0;
        stream.pod(block);
        if(block<=previous || (block&15u))throw std::runtime_error("Invalid HiP Clip pose identity");
        previous=block;
        extent(block,block_header);
        const auto size=row_count(block);
        extent(block,block_header+std::uint64_t(clip_stride)*size);
        std::vector<JointTransform> rows;
        stream.vec(rows);
        if(rows.size()!=size)throw std::runtime_error("Invalid HiP Clip pose size");
        restored.emplace_back(block,std::move(rows));
    }
    for(auto &[block,rows]:restored) {
        auto pose=clip_transforms(block);
        pose->publish(std::make_shared<const ExactClipPose>(std::move(rows)));
    }
}

struct ParentMotion {
    scene_source::VisualTime begin,end;
    Matrix from{},to{};
    // Each skeleton reader owns its sampled coefficients. The EE timeline
    // copies only exact keys, including when several authors replace a key.
    using Coefficients=std::pair<visual_state::TransformKey,visual_state::TransformKey>;
    Matrix sample(std::int64_t time_ns,std::optional<Coefficients> &cache) const noexcept {
        const auto t=visual_state::phase(begin,end,time_ns);
        if(t==1.f)return to;
        if(t==0.f || from==to)return from;
        if(!cache || cache->first.exact!=from || cache->second.exact!=to)
            cache.emplace(from,to);
        return visual_state::transform(cache->first,cache->second,t);
    }
};

// Inertial corrections in translation, quaternion logarithm and log-scale.
// Fit the observed outgoing and incoming local velocities at the switch,
// then join the incoming trajectory with zero residual value and derivative.
// The render reader evaluates only one hierarchy; no outgoing clip is kept.
struct JointPoseOffset {
    Vector translation{},rotation{},scale{};
    Vector translation_tangent{},rotation_tangent{},scale_tangent{};
    std::array<std::int64_t,3> duration{};
    unsigned fields{};
};
inline Vector inverse_orientation(Vector q) noexcept {
    for(unsigned axis=0;axis<3;++axis)q[axis]=-q[axis];
    return q;
}
inline std::optional<Vector> normalized_orientation(Vector q) noexcept {
    if(!scene_camera::detail::finite(q) || scene_camera::detail::dot(q,q,4)<=0)return {};
    return scene_camera::detail::normalize(q);
}
// Log and exp use half-angle coordinates. In a neighborhood of the
// relative orientation they preserve angular velocity, not Euler rates.
inline Vector orientation_log(Vector q) noexcept {
    const auto length=std::sqrt(scene_camera::detail::dot(q,q));
    const auto factor=length>1.e-8 ? std::atan2(length,double(q[3]))/length : 1.;
    return {float(q[0]*factor),float(q[1]*factor),float(q[2]*factor),0};
}
inline Vector orientation_exp(const Vector &v) noexcept {
    const auto angle=std::sqrt(scene_camera::detail::dot(v,v));
    const auto factor=angle>1.e-8 ? std::sin(angle)/angle : 1.;
    return {float(v[0]*factor),float(v[1]*factor),float(v[2]*factor),float(std::cos(angle))};
}
struct PoseTransition {
    static constexpr auto velocity_probe_ns=motion_accent::probe_ns;
    scene_source::VisualTime activation;
    std::vector<JointPoseOffset> joints;
    std::int64_t duration_ns{};
    bool active_at(std::int64_t time) const noexcept {
        return time>=activation.time_ns && time-activation.time_ns<duration_ns;
    }
    static Vector correction(const Vector &delta,const Vector &tangent,std::int64_t elapsed,
                             std::int64_t duration) noexcept {
        const auto w=motion_accent::weights(elapsed,duration);
        Vector out{};
        for(unsigned axis=0;axis<3;++axis)out[axis]=w.pose*delta[axis]+w.velocity*tangent[axis];
        return out;
    }
};

struct SkeletonSample : JointPathCache {
    JointPathCache exact_paths;
    std::vector<double> clocks;
    AnimationClip::IntervalCache interval;
    std::uint64_t pose{},revision{};
    std::int64_t time{};
    float phase{};
    bool exact{},overridden{},clocks_ready{};
    JointTransform root;
    std::optional<double> cursor;
    const PoseTransition *transition{};

    std::uint64_t timeline{};
    std::int64_t event_time{};
    std::size_t event{};
    std::optional<double> event_cursor;
    std::optional<Matrix> parent;
    std::optional<ParentMotion::Coefficients> parent_coefficients;
};
inline SkeletonSample &standalone_skeleton_sample() {
    static thread_local SkeletonSample sample;
    return sample;
}
template<class Publication>
class SkeletonReader final : public scene_source::WorldAnimation::Reader {
    const Publication &publication_;
    SkeletonSample cache_;
public:
    explicit SkeletonReader(const Publication &publication):publication_(publication) {}
    bool sample(std::int64_t time,unsigned joint,Matrix &world,Matrix &normal) override {
        return publication_.sample_cached(cache_,time,joint,world,normal);
    }
};

// A publication owns the author curves and local parameters. Each reader
// evaluates the hierarchy once at its chosen time for all its mesh bindings.
class VisualSkeletonPose final : public scene_source::WorldAnimation {
    std::shared_ptr<const SkeletonTopology> topology_;
    LocalPose source_;
    std::shared_ptr<const ExactClipPose> exact_;
    VisualChannelOwnership owner_channels_;
    LocalPose previous_;
    scene_source::VisualTime previous_time_;
    ParentMotion parent_;
    AnimationClock clock_;
    scene_source::VisualTime source_time_;
    unsigned rotation_order_{};
    const std::uint64_t publication_=skeleton_publication_id();
public:
    VisualSkeletonPose(std::shared_ptr<const SkeletonTopology> order,
            LocalPose source,std::shared_ptr<const ExactClipPose> exact,
            Matrix parent,unsigned rotation_order,AnimationClock clock,scene_source::VisualTime time,
            std::optional<ParentMotion> motion={},LocalPose previous={},
            scene_source::VisualTime previous_time={},std::span<const LocalJoint> authored={},
            std::optional<VisualChannelOwnership> ownership={})
        : topology_(std::move(order)),source_(std::move(source)),exact_(std::move(exact)),
          previous_(std::move(previous)),
          previous_time_(previous_time),parent_(motion ? std::move(*motion) : ParentMotion{time,time,parent,parent}),
          clock_(std::move(clock)),source_time_(time),
          rotation_order_(rotation_order) {
        if(!previous_ || previous_->size()!=source_->size() || !visual_state::ordered(previous_time_,time)) {
            previous_=source_;previous_time_=time;
        }
        if(clock_.clip) {
            if(ownership) {
                // Retail Hrchy provides the actual source edit exceptions.
                owner_channels_=std::move(*ownership);
            } else {
                // Standalone callers without a JointChannels owner retain
                // the exact integral Anime reference for their authored pose.
                std::vector<LocalJoint> sampled;
                if(authored.empty()) {
                    sampled=*source_;
                    clock_.clip->sample(clock_.frame,sampled);
                    authored=sampled;
                }
                if(authored.size()!=source_->size())throw std::logic_error("Invalid Anime joint channel count");
                for(const auto i:clock_.clip->destinations)
                    owner_channels_.record(*clock_.clip,i,(*source_)[i],authored[i]);
                owner_channels_.finish();
            }
        }
    }
    VisualSkeletonPose(std::shared_ptr<const SkeletonTopology> order,
            std::vector<LocalJoint> source,std::vector<JointTransform> exact,
            Matrix parent,unsigned rotation_order,AnimationClock clock,scene_source::VisualTime time,
            std::optional<ParentMotion> motion={},std::vector<LocalJoint> previous={},
            scene_source::VisualTime previous_time={},std::span<const LocalJoint> authored={},
            std::optional<VisualChannelOwnership> ownership={})
        :VisualSkeletonPose(std::move(order),std::make_shared<const std::vector<LocalJoint>>(std::move(source)),
             std::make_shared<const ExactClipPose>(std::move(exact)),parent,rotation_order,std::move(clock),time,std::move(motion),
             previous.empty() ? LocalPose{} : std::make_shared<const std::vector<LocalJoint>>(std::move(previous)),
             previous_time,authored,std::move(ownership)) {}
    bool sample(std::int64_t game_time_ns,unsigned joint,Matrix &world,Matrix &normal) const override {
        return sample_cached(standalone_skeleton_sample(),game_time_ns,joint,world,normal);
    }
    std::unique_ptr<Reader> make_reader() const override {
        return std::make_unique<SkeletonReader<VisualSkeletonPose>>(*this);
    }
    const AnimationClock &clock() const noexcept {return clock_;}

    std::shared_ptr<const PoseTransition> transition_from(const VisualSkeletonPose &old,
            scene_source::VisualTime time,const PoseTransition *prior) const {
        if(!clock_.clip || !old.clock_.clip || clock_.clip==old.clock_.clip ||
           !topology_ || topology_!=old.topology_ || rotation_order_!=old.rotation_order_ ||
           !visual_state::ordered(old.source_time_,time) || time!=source_time_ ||
           time.time_ns-old.source_time_.time_ns>scene_source::visual_history_ns ||
           source_->size()!=old.source_->size())return {};
        // Probe the outgoing curve on its left and the incoming curve on
        // its right. Reuse each clock/track interval across all joints.
        const auto scratch_at=[](std::int64_t ns,const PoseTransition *transition=nullptr) {
            SkeletonSample scratch;
            scratch.time=ns;scratch.phase=1.f;
            scratch.transition=transition && transition->active_at(ns) ? transition : nullptr;
            return scratch;
        };
        auto scratch=scratch_at(time.time_ns,prior);
        auto before=scratch_at(time.time_ns-PoseTransition::velocity_probe_ns,prior);
        auto after=scratch_at(time.time_ns+PoseTransition::velocity_probe_ns);
        auto out=std::make_shared<PoseTransition>();
        out->activation=time;out->joints.resize(source_->size());
        bool any=false;
        for(const auto &node:topology_->order) {
            const auto joint=node.ordinal;
            const auto &to=(*source_)[joint];
            const auto a=old.owner_channels_.fields(*old.clock_.clip,joint,(*old.source_)[joint]);
            const auto b=owner_channels_.fields(*clock_.clip,joint,to);
            const auto eligible=[&](unsigned channel) {
                return !a[channel] && !b[channel] &&
                    old.clock_.clip->continuous_channel(joint,channel) &&
                    clock_.clip->continuous_channel(joint,channel);
            };
            const bool translation=eligible(0),rotation_channel=eligible(1),scale=eligible(2);
            if(!translation && !rotation_channel && !scale)continue;
            std::optional<Matrix> old_rotation,previous_rotation,next_rotation;
            const auto from=old.local_at(scratch,joint,old_rotation);
            const auto previous=old.local_at(before,joint,previous_rotation);
            const auto next=local_at(after,joint,next_rotation);
            auto &offset=out->joints[joint];
            const auto fit=[](Vector &delta,Vector &tangent,std::int64_t &duration,
                              const Vector &past,const Vector &from,const Vector &to,const Vector &next) noexcept {
                if(!scene_camera::detail::finite(past) || !scene_camera::detail::finite(from) ||
                   !scene_camera::detail::finite(to) || !scene_camera::detail::finite(next))return false;
                Vector outgoing{},incoming{};
                for(unsigned axis=0;axis<3;++axis) {
                    delta[axis]=from[axis]-to[axis];
                    outgoing[axis]=from[axis]-past[axis];
                    incoming[axis]=next[axis]-to[axis];
                    tangent[axis]=outgoing[axis]-incoming[axis];
                }
                duration=motion_accent::duration(delta,outgoing,incoming,tangent);
                return duration>0;
            };
            if(translation && fit(offset.translation,offset.translation_tangent,offset.duration[0],
                                  previous.translation,from.translation,to.translation,next.translation))
                offset.fields|=1u;
            if(rotation_channel) {
                const auto orientation=[&](const LocalJoint &local,const std::optional<Matrix> &basis) {
                    if(!scene_camera::detail::finite(local.euler))return std::optional<Vector>{};
                    return normalized_orientation(basis ? scene_camera::detail::quaternion(
                        scene_source::Basis{(*basis)[0],(*basis)[1],(*basis)[2]}) :
                        joint_orientation(local.euler,rotation_order_));
                };
                const auto qa=orientation(from,old_rotation),qp=orientation(previous,previous_rotation);
                const auto qb=orientation(to,{}),qn=orientation(next,next_rotation);
                if(qa && qp && qb && qn) {
                    auto delta=compose(*qa,inverse_orientation(*qb));
                    if(delta[3]<0)for(auto &v:delta)v=-v;
                    // Continue the measured outgoing angular velocity for
                    // one probe interval. The relative correction derivative
                    // also accounts for the incoming clip's changing basis.
                    auto advanced=compose(compose(*qa,inverse_orientation(*qp)),*qa);
                    auto next_delta=scene_camera::detail::normalize(compose(advanced,inverse_orientation(*qn)));
                    if(scene_camera::detail::dot(delta,next_delta,4)<0)for(auto &v:next_delta)v=-v;
                    offset.rotation=orientation_log(delta);
                    const auto log_next=orientation_log(next_delta);
                    for(unsigned axis=0;axis<3;++axis)
                        offset.rotation_tangent[axis]=log_next[axis]-offset.rotation[axis];
                    const auto step=[](Vector q) {
                        if(q[3]<0)for(auto &v:q)v=-v;
                        return orientation_log(scene_camera::detail::normalize(q));
                    };
                    const auto outgoing=step(compose(*qa,inverse_orientation(*qp)));
                    const auto incoming=step(compose(*qn,inverse_orientation(*qb)));
                    // Refuse ambiguous half-turn/large one-probe winding
                    // rather than fabricating an angular trajectory.
                    if(scene_camera::detail::finite(offset.rotation) &&
                       scene_camera::detail::finite(offset.rotation_tangent) &&
                       std::abs(delta[3])>1.e-4f &&
                       scene_camera::detail::dot(offset.rotation_tangent,offset.rotation_tangent)<.0064) {
                        offset.duration[1]=motion_accent::duration(offset.rotation,outgoing,incoming,offset.rotation_tangent);
                        if(offset.duration[1])offset.fields|=2u;
                    }
                }
            }
            if(scale) {
                const auto logarithm=[](const Vector &v)->std::optional<Vector> {
                    Vector out{};
                    for(unsigned axis=0;axis<3;++axis) {
                        if(!(v[axis]>0) || !std::isfinite(v[axis]))return {};
                        out[axis]=std::log(v[axis]);
                    }
                    return out;
                };
                const auto p=logarithm(previous.scale),a=logarithm(from.scale);
                const auto b=logarithm(to.scale),n=logarithm(next.scale);
                if(p && a && b && n && fit(offset.scale,offset.scale_tangent,offset.duration[2],*p,*a,*b,*n))
                    offset.fields|=4u;
            }
            for(const auto duration:offset.duration)out->duration_ns=std::max(out->duration_ns,duration);
            any|=offset.fields!=0;
        }
        return any ? std::shared_ptr<const PoseTransition>(std::move(out)) : nullptr;
    }
    // Clip activation and the object's root trajectory are independent owners.
    // A previous clip may still be active while the root already moves toward
    // its next key. Keep that root motion when selecting an earlier clip event.
    bool sample_under_parent(std::int64_t game_time_ns,unsigned joint,Matrix &world,Matrix &normal,
                             const Matrix *parent_override) const {
        return sample_cached(standalone_skeleton_sample(),game_time_ns,joint,world,normal,parent_override);
    }
    bool sample_cached(SkeletonSample &cache,std::int64_t game_time_ns,unsigned joint,Matrix &world,
                       Matrix &normal,const Matrix *parent_override=nullptr,
                       std::optional<double> cursor={},const PoseTransition *transition=nullptr) const {
        if(joint>=exact_->size() || !topology_ || source_time_.time_ns<0)return false;
        if(transition && !transition->active_at(game_time_ns))transition=nullptr;
        if(!transition && game_time_ns==source_time_.time_ns && (!parent_override || *parent_override==parent_.to)) {
            const auto &row=exact_->at(joint,cache.exact_paths);
            world=row.world;normal=row.normal;return true;
        }
        const bool same_parent=parent_override ? cache.overridden && cache.root.world==*parent_override : !cache.overridden;
        if(cache.pose!=publication_ || cache.time!=game_time_ns || !same_parent || cache.cursor!=cursor ||
           cache.transition!=transition) {
            cache.pose=publication_;
            cache.cursor=cursor;
            cache.transition=transition;
            const auto first=clock_.start_ns+(source_time_.time_ns-clock_.source.time_ns);
            const auto time=std::max(game_time_ns,first);
            cache.phase=visual_state::phase(previous_time_,source_time_,game_time_ns);
            cache.root.world=parent_override ? *parent_override : parent_.sample(game_time_ns,cache.parent_coefficients);
            cache.root.normal=cache.root.world;cache.root.normal[3]=origin;
            cache.overridden=parent_override!=nullptr;
            const bool exact_cursor=cursor ? *cursor==double(clock_.frame) :
                clock_.rate==0. || time==source_time_.time_ns;
            cache.exact=!transition && cache.phase==1.f && cache.root.world==parent_.to &&
                (!clock_.clip || exact_cursor);
            // A selected joint can be completely source-owned, or outside
            // the hierarchy. Do not prepare the clip clock until a joint
            // actually needs one of its animated channels.
            cache.clocks_ready=false;
            ++cache.revision;
            cache.time=game_time_ns;
        }
        // A Clip can contain rows outside the reachable Hrchy. Those rows
        // retain their authored matrices at every sample, including root moves.
        const auto &result=cache.exact || joint>=topology_->position.size() || topology_->position[joint]==~0u ?
            exact_->at(joint,cache.exact_paths) : joint_at(cache,joint);
        world=result.world;normal=result.normal;
        return true;
    }
private:
    LocalJoint local_at(SkeletonSample &cache,unsigned joint,std::optional<Matrix> &sampled_rotation) const {
        auto local=(*source_)[joint];
        const auto &from=(*previous_)[joint],&to=(*source_)[joint];
        const auto fields=clock_.clip ? owner_channels_.fields(*clock_.clip,joint,to) : std::array{true,true,true};
        if(clock_.clip && (!fields[0] || !fields[1] || !fields[2])) {
            if(!cache.clocks_ready) {
                const auto first=clock_.start_ns+(source_time_.time_ns-clock_.source.time_ns);
                const auto time=std::max(cache.time,first);
                const auto frame=cache.cursor ? *cache.cursor :
                    double(clock_.frame)+double(time-source_time_.time_ns)*clock_.rate/1.e9;
                clock_.clip->visual_clocks(frame,cache.clocks);
                cache.interval={};
                cache.clocks_ready=true;
            }
            clock_.clip->sample_joint(joint,cache.clocks,local,cache.interval);
        }
        if(fields[0])local.translation=visual_state::mix(from.translation,to.translation,cache.phase);
        if(fields[1]) {
            local.euler=cache.phase==0.f ? from.euler : to.euler;
            if(cache.phase>0.f && cache.phase<1.f && from.euler!=to.euler) {
                unsigned changed_axes=0;
                for(unsigned axis=0;axis<3;++axis) {
                    constexpr float pi=std::numbers::pi_v<float>;
                    auto delta=to.euler[axis]-from.euler[axis];
                    if(std::abs(delta)>pi)delta=std::remainder(delta,2.f*pi);
                    changed_axes+=unsigned(delta!=0.f);
                    local.euler[axis]=from.euler[axis]+cache.phase*delta;
                }
                // Independent Euler arcs do not describe the shortest
                // physical rotation when several axes change (including
                // alternate Euler representations of the very same pose).
                // Only procedural/source-owned channels take this path;
                // the clip's authored Euler curves are sampled above as-is.
                if(changed_axes>1 && scene_camera::detail::finite(from.euler) &&
                   scene_camera::detail::finite(to.euler)) {
                    const auto a=joint_orientation(from.euler,rotation_order_);
                    const auto b=joint_orientation(to.euler,rotation_order_);
                    if(scene_camera::detail::finite(a) && scene_camera::detail::finite(b) &&
                       scene_camera::detail::dot(a,a,4)>0 && scene_camera::detail::dot(b,b,4)>0) {
                        const auto q=visual_state::rotation(scene_camera::detail::normalize(a),
                            scene_camera::detail::normalize(b),cache.phase);
                        sampled_rotation=visual_state::basis_matrix(scene_camera::detail::basis(q));
                    }
                }
            }
        }
        if(fields[2])local.scale=visual_state::mix(from.scale,to.scale,cache.phase);
        // Corrections are local to the authored clip channels. A script that
        // takes ownership after activation immediately regains its exact channel.
        if(cache.transition && cache.transition->active_at(cache.time) && joint<cache.transition->joints.size()) {
            const auto &offset=cache.transition->joints[joint];
            const auto elapsed=cache.time-cache.transition->activation.time_ns;
            const auto correction=[&](const Vector &delta,const Vector &tangent,unsigned channel) {
                return PoseTransition::correction(delta,tangent,elapsed,offset.duration[channel]);
            };
            if((offset.fields&1u) && !fields[0] && elapsed<offset.duration[0]) {
                const auto delta=correction(offset.translation,offset.translation_tangent,0);
                for(unsigned axis=0;axis<3;++axis)local.translation[axis]+=delta[axis];
            }
            if((offset.fields&2u) && !fields[1] && elapsed<offset.duration[1] && scene_camera::detail::finite(local.euler)) {
                if(const auto q=normalized_orientation(joint_orientation(local.euler,rotation_order_))) {
                    const auto delta=orientation_exp(correction(offset.rotation,offset.rotation_tangent,1));
                    sampled_rotation=visual_state::basis_matrix(scene_camera::detail::basis(
                        scene_camera::detail::normalize(compose(delta,*q))));
                }
            }
            if((offset.fields&4u) && !fields[2] && elapsed<offset.duration[2]) {
                const auto delta=correction(offset.scale,offset.scale_tangent,2);
                for(unsigned axis=0;axis<3;++axis)if(local.scale[axis]>0) {
                    const auto result=local.scale[axis]*std::exp(delta[axis]);
                    if(std::isfinite(result) && result>0)local.scale[axis]=result;
                }
            }
        }
        return local;
    }
    const JointTransform &joint_at(SkeletonSample &cache,unsigned joint) const {
        return cache.at(joint,[&](unsigned){return cache.revision;},*topology_,cache.root,[&](const HierarchyJoint &node,const JointTransform &parent) {
            std::optional<Matrix> sampled_rotation;
            const auto local=local_at(cache,node.ordinal,sampled_rotation);
            return compose_joint(local,node.pivot,parent.world,parent.normal,rotation_order_,
                                 sampled_rotation ? &*sampled_rotation : nullptr);
        });
    }
};

struct SkeletonEvent {
    scene_source::VisualTime activation;
    std::shared_ptr<const VisualSkeletonPose> pose;
    ParentMotion parent;
    bool discrete{};
    std::shared_ptr<const PoseTransition> transition{};
    bool hard_cut{};
};

// Only animation-owner events are retained: decoded clips, hierarchy and
// local parameters. No completed source scene/image enters this timeline.
class VisualSkeletonTimeline final : public scene_source::WorldAnimation {
    std::vector<SkeletonEvent> events_;
    const std::uint64_t publication_=skeleton_publication_id();
public:
    explicit VisualSkeletonTimeline(std::vector<SkeletonEvent> events):events_(std::move(events)) {}
    bool visual_adjusted_at(std::int64_t time) const noexcept override {
        if(events_.empty())return false;
        auto at=std::lower_bound(events_.begin(),events_.end(),time,
            [](const auto &entry,auto t){return entry.activation.time_ns<t;});
        if(at==events_.end())--at;
        else if(at!=events_.begin() && at->discrete && time<at->activation.time_ns)--at;
        return at->transition && at->transition->active_at(time);
    }
    std::unique_ptr<Reader> make_reader() const override {
        return std::make_unique<SkeletonReader<VisualSkeletonTimeline>>(*this);
    }
    bool sample(std::int64_t game_time_ns,unsigned joint,Matrix &world,Matrix &normal) const override {
        return sample_cached(standalone_skeleton_sample(),game_time_ns,joint,world,normal);
    }
    bool sample_cached(SkeletonSample &cache,std::int64_t game_time_ns,unsigned joint,Matrix &world,Matrix &normal) const {
        if(events_.empty())return false;
        if(cache.timeline!=publication_ || cache.event_time!=game_time_ns) {
            // The right numeric key owns this interval. A discrete clip starts
            // at its activation, while the root can already be approaching it.
            auto numeric=std::lower_bound(events_.begin(),events_.end(),game_time_ns,
                [](const auto &entry,auto time){return entry.activation.time_ns<time;});
            if(numeric==events_.end())--numeric;
            auto event=numeric;
            if(event!=events_.begin() && event->discrete && game_time_ns<event->activation.time_ns)--event;
            cache.event=std::size_t(event-events_.begin());
            cache.event_cursor.reset();
            // The interval is bounded by the actual pose publications, not
            // by an assumed 60 Hz update. A repeated cursor is a known hold;
            // forward cursor updates can coalesce before the next hierarchy
            // publication. Traverse exactly the observed number of steps.
            // A clock rate change alone does not invalidate two observed
            // cursor endpoints. Keep seeks, clip switches and topology cuts
            // discrete, and the existing clip reader outside a known pair.
            if(event==numeric && !numeric->discrete && numeric!=events_.begin() &&
               numeric->pose && (numeric-1)->pose && game_time_ns<numeric->activation.time_ns) {
                const auto &left=*(numeric-1);
                const auto &a=left.pose->clock(),&b=numeric->pose->clock();
                if(a.clip && a.clip==b.clip && a.start_ns==b.start_ns &&
                   b.frame>=a.frame &&
                   visual_state::ordered(left.activation,numeric->activation) &&
                   game_time_ns>=left.activation.time_ns) {
                    const auto alpha=double(game_time_ns-left.activation.time_ns)/
                        double(numeric->activation.time_ns-left.activation.time_ns);
                    cache.event_cursor=double(a.frame)+alpha*double(b.frame-a.frame);
                }
            }
            if(visual_state::ordered(numeric->parent.begin,numeric->parent.end))
                cache.parent=numeric->parent.sample(game_time_ns,cache.parent_coefficients);
            else cache.parent.reset();
            cache.timeline=publication_;
            cache.event_time=game_time_ns;
        }
        const auto &event=events_[cache.event];
        return event.pose && event.pose->sample_cached(cache,game_time_ns,joint,world,normal,
            cache.parent ? &*cache.parent : nullptr,cache.event_cursor,
            visual_state::smooth_animation_transitions() ? event.transition.get() : nullptr);
    }
};

class SkeletonEvents {
    std::vector<SkeletonEvent> events_;
    AnimationClock clock_;
    scene_source::VisualTime time_;
    ParentMotion parent_;
    bool smooth_transitions_{};
public:
    explicit SkeletonEvents(bool smooth=visual_state::animation_transitions_enabled()):smooth_transitions_(smooth) {}
    std::shared_ptr<const scene_source::WorldAnimation> publish(
            std::shared_ptr<const VisualSkeletonPose> pose,const AnimationClock &clock,
            scene_source::VisualTime time,const ParentMotion &parent,bool cut) {
        if(time_.epoch!=time.epoch || time.time_ns<time_.time_ns)events_.clear();
        const bool same_time=!cut && time_==time && visual_state::ordered(parent_.begin,parent_.end);
        // Several authors can run before the EE clock advances. Their final
        // value replaces this key, not the preceding distinct root key.
        parent_=same_time ? ParentMotion{parent_.begin,time,parent_.from,parent.to} : parent;
        // A hold/resume changes the nominal extrapolation rate, not the
        // identity of the clip. A known interval must still connect its two
        // actual cursor values; extrapolating through a hold invents motion.
        const bool event=cut || clock_.clip!=clock.clip || clock_.start_ns!=clock.start_ns;
        const bool coalesced=!events_.empty() && events_.back().activation==time;
        const bool hard_cut=cut || (coalesced && events_.back().hard_cut) ||
            (!events_.empty() && clock_.clip==clock.clip && clock_.start_ns!=clock.start_ns);
        std::shared_ptr<const PoseTransition> transition;
        const auto distinct=events_.size()-std::size_t(coalesced);
        if(smooth_transitions_ && !hard_cut && distinct && pose) {
            const auto &left=events_[distinct-1];
            if(left.pose && left.pose->clock().clip!=clock.clip)
                transition=pose->transition_from(*left.pose,time,left.transition.get());
            else if(left.pose && left.pose->clock().start_ns==clock.start_ns &&
                    left.transition && left.transition->active_at(time.time_ns))
                transition=left.transition;
        }
        if(!coalesced)
            events_.push_back({time,std::move(pose),parent_,event,std::move(transition),hard_cut});
        else {
            auto &key=events_.back(); // same timestamp coalesces the final authored value
            key.pose=std::move(pose);key.parent=parent_;key.discrete|=event;
            key.transition=std::move(transition);key.hard_cut=hard_cut;
        }
        clock_=clock;time_=time;
        const auto oldest=time.time_ns-scene_source::visual_history_ns;
        auto keep=std::upper_bound(events_.begin(),events_.end(),oldest,
            [](auto value,const auto &entry){return value<entry.activation.time_ns;});
        if(keep!=events_.begin())events_.erase(events_.begin(),keep-1); // retain the active predecessor
        if(events_.size()==1 && !same_time && !events_.front().transition)return events_.front().pose;
        return std::make_shared<VisualSkeletonTimeline>(events_);
    }
};

struct Hierarchy {
    using Joint=HierarchyJoint;
    static constexpr unsigned root=~0u;
    mutable std::shared_ptr<const SkeletonTopology> order;
    mutable Watch pivots;
    mutable Matrix parent_matrix{};
    mutable scene_source::VisualTime parent_time{};
    mutable scene_source::VisualTime previous_time{};
    mutable LocalPose local_channels,previous_channels;
    mutable std::uint64_t pose_revision{};
    mutable std::uint64_t joint_generation{}, joint_revision{},animation_revision{};
    mutable bool evaluated{};
    mutable SkeletonEvents visual_events;

    void rebuild(const JointChannels &joints,unsigned pivot) const {
        const auto count=unsigned(joints.rows.size());
        std::vector<std::vector<unsigned>> children(count+1);
        for (unsigned index=0;index<count;++index) {
            const auto parent=joints.rows[index].parent;
            if (parent==root || parent<count)
                children[parent==root ? count : parent].push_back(index);
        }
        std::vector<Joint> topology;
        topology.reserve(count);
        std::vector<std::pair<unsigned,unsigned>> pending;
        for (auto index:children[count] | std::views::reverse) pending.emplace_back(index,root);
        while (!pending.empty()) {
            const auto [index,parent]=pending.back();
            pending.pop_back();
            topology.push_back({index,parent,pivot ? read<Vector>(pivot+block_header+16*index) : Vector{}});
            for (auto child:children[index] | std::views::reverse) pending.emplace_back(child,index);
        }
        order=std::make_shared<const SkeletonTopology>(std::move(topology));
    }

    void evaluate(unsigned binding, unsigned parent) const {
        const auto first=ptr(binding);
        if(!first)return;
        const auto &joints=joint_channels(first);
        const auto count=joints.rows.size();
        if (!count) return;
        const auto pivot=ptr(binding+8);
        const auto pose=clip_transforms(ptr(binding+4));
        if(count>pose->exact->size())throw std::runtime_error("HiP hierarchy exceeds its Clip rows");
        bool topology_changed=joint_generation!=joints.generation || pivots.at!=pivot;
        if (pivot)
            topology_changed|=pivots.bind<Pivots>(pivot,extent(pivot,16ull+16ull*count)) || pivots.changed();
        else pivots={};
        const auto world=parent ? read<Matrix>(parent) : identity;
        const bool moved=std::memcmp(world.data(),parent_matrix.data(),sizeof(world))!=0;
        const bool pose_replaced=pose_revision!=pose->revision;
        const auto time=visual_time();
        const bool clock_reset=evaluated &&
            (time.epoch!=parent_time.epoch || time.time_ns<parent_time.time_ns);
        if(evaluated && time!=parent_time) {
            previous_time=parent_time;
            previous_channels.reset();
        }
        if (!clock_reset && !topology_changed && joint_revision==joints.revision &&
            animation_revision==joints.animation_revision && !pose_replaced && !moved && evaluated) {
            // A later edit starts at the most recent owner update, even after
            // many unchanged ticks; it must not smear across the idle period.
            parent_time=time;
            return;
        }
        if (topology_changed || !evaluated) rebuild(joints,pivot);
        // A root move or clip clock update can publish a new pose without
        // changing local joint values. Source and visual history share their
        // immutable key until a real joint edit or resource replacement.
        auto channels=local_channels;
        if(!channels || joint_generation!=joints.generation || joint_revision!=joints.revision) {
            auto snapshot=std::make_shared<std::vector<LocalJoint>>();
            snapshot->reserve(joints.rows.size());
            for(const auto &row:joints.rows)snapshot->push_back(row.local);
            channels=std::move(snapshot);
        }
        const bool rebind=topology_changed || moved || pose_replaced || !evaluated;
        if(rebind || channels!=local_channels)
            pose->publish(std::make_shared<const ExactClipPose>(*pose->exact,pose->source_cache,order,
                channels,world,joints,rebind,joint_revision));
        pose_revision=pose->revision;
        joint_generation=joints.generation;
        joint_revision=joints.revision;
        animation_revision=joints.animation_revision;
        const bool cut=topology_changed || !evaluated || clock_reset;
        if(cut) {previous_channels=channels;previous_time=time;}
        else if(!previous_channels)previous_channels=local_channels;
        const ParentMotion motion{previous_time,time,cut ? world : parent_matrix,world};
        auto visual=std::make_shared<VisualSkeletonPose>(order,channels,pose->exact,
            world,joints.rotation_order,joints.animation,time,motion,
            previous_channels,previous_time,std::span<const LocalJoint>{},joints.visual_ownership());
        const auto publication=std::make_shared<const SkeletonPublication>(SkeletonPublication{
            time,visual_events.publish(std::move(visual),joints.animation,time,motion,cut)});
        auto updates=pose->animation_updates;
        if(!updates || clock_reset)updates=std::make_shared<SkeletonChannel>();
        auto next_binding=std::make_shared<SkeletonBinding>(updates,publication);
        // A retained draw must keep its own captured publication across a
        // reset, including a clock rewind within the same numbered epoch.
        if(clock_reset && pose->animation_updates)pose->animation_updates->publish({});
        updates->publish(publication);
        pose->animation_updates=std::move(updates);
        pose->animation=std::move(next_binding);
        pose->animation_time=time;
        local_channels=std::move(channels);
        parent_time=time;
        pivots.sample();
        parent_matrix=world;
        evaluated=true;
    }
};

inline void update_hierarchy(unsigned state, unsigned parent) {
    owner<Hierarchy>(state,16).evaluate(state,parent);
}

inline Vector camera_euler(const Vector &translation,const Vector &eye,Vector euler,Word &status) {
    std::array<Word,3> delta;
    for(unsigned axis=0;axis<delta.size();++axis)delta[axis]=fp::sub(bits(translation[axis]),bits(eye[axis]));
    const auto square=[&](unsigned axis) {return fp::mul(delta[axis],delta[axis]);};
    const auto norm=fp::sqrt(fp::add(fp::add(square(0),square(1)),square(2)));
    const auto inverse=fp::div(bits(1.f),norm).value;
    const Vector direction{value(fp::mul(delta[0],inverse)),value(fp::mul(delta[1],inverse)),
        value(fp::mul(delta[2],inverse)),0};
    euler[1]=std::atan2(-direction[0],-direction[2]);
    const auto [sy,cy]=at1_model_transform::sin_cos(bits(euler[1])^fp::kSign,status);
    auto yaw=identity;
    yaw[0]={value(cy),0,value(fp::sub(0,sy)),0};
    yaw[2]={value(sy),0,value(cy),0};
    const auto forward=project(yaw,direction);
    euler[0]=std::atan2(-direction[1],forward[2]);
    const auto [sx,cx]=at1_model_transform::sin_cos(bits(euler[0])^fp::kSign,status);
    auto pitch=identity;
    pitch[1]={0,value(cx),value(sx),0};
    pitch[2]={0,value(fp::sub(0,sx)),value(cx),0};
    constexpr Vector world_up{0.f,1.f,0.f,1.f}; // Authored basis at 0x592DC0.
    const auto up=project(clip_product(pitch,yaw),world_up);
    euler[2]=std::atan2(-up[0],up[1]);
    return euler;
}

inline at1_model_collection::Model &camera_model(unsigned object) {
    auto *model=at1_model_collection::registry.find(object);
    if(!model || !model->common)throw std::runtime_error("HiP camera has no model owner");
    return *model;
}

inline at1_model_collection::ModelCamera scene_camera() {
    return {read<Matrix>(0xc26930),read<Matrix>(0xc268b0)};
}

inline bool begin_model_camera(Cpu &c) {
    using at1_model_collection::CameraFacing;
    auto &model=camera_model(c.r[17].w[0]);
    if(model.facing==CameraFacing::scene) {
        model.camera=scene_camera();
        c.budget-=32;
        return false;
    }
    if(model.facing==CameraFacing::translation) {
        const Matrix view{{{1,0,0,0},{0,1,0,0},{0,0,1,0},read<Vector>(0xc268e0)}};
        model.camera={clip_product(read<Matrix>(0xc26870),view),view};
        c.budget-=70;
        return false;
    }
    set32(c.r[15],0u-256u);
    c.budget-=5;
    return true;
}

inline void face_joint(Cpu &c) {
    auto &model=camera_model(c.r[17].w[0]);
    model.camera=scene_camera();
    const auto &joints=joint_channels(address(c.r[2].w[0]));
    const auto index=model.facing_joint;
    auto local=joints.rows.at(index).local;
    local.euler=camera_euler(local.translation,read<Vector>(0xc26a00),local.euler,c.fcr31);
    joints.replace(index,local);
    // Keep source-time credits at the next live model draw boundary.
    c.budget-=48;
}

inline void advance_joint(Cpu &c) {
    const auto object=address(c.r[17].w[0]);
    const auto &joints=joint_channels(address(c.r[2].w[0]));
    const auto index=ld32(object+520);
    auto local=joints.rows.at(index).local;
    const auto offset=read<Vector>(object+528);
    for(unsigned axis=0;axis<3;++axis) {
        const auto angle=fp::add(bits(local.euler[axis]),bits(offset[axis]));
        local.euler[axis]=value(at1_model_transform::normalize(angle,c.fcr31,&c.budget));
    }
    joints.replace(index,local);
    c.fcr31&=~kFpuCondition;
    c.budget-=17;
}

// A weighted palette entry is a joint plus its authored inverse bind, not
// an independently reconstructed matrix. The allocation owner invalidates
// this provenance on writes from another source or retirement.
struct BlendTransform {
    mutable Watch output;
    mutable Watch inverse_input;
    mutable unsigned clips{},joint{};
    mutable std::uint64_t joint_revision{};
    mutable scene_source::WorldAnimationBinding binding;
};
struct BlendInverseInput {};
inline scene_source::WorldAnimationBinding blend_animation(unsigned at) {
    const auto value=at1_geometry::world_resources.get_attachment<BlendTransform>(address(at),0).first;
    return value && value->output.revision && !value->output.changed() ? value->binding :
        scene_source::WorldAnimationBinding{};
}
inline void update_blend_matrix(unsigned destination,unsigned clips,unsigned joint,unsigned inverse_bind) {
    clips=address(clips);destination=address(destination);inverse_bind=address(inverse_bind);
    const auto pose=clip_transforms(clips);
    const auto &entry=owner<BlendTransform>(destination,sizeof(Matrix));
    const auto inverse_changed=entry.inverse_input.bind<BlendInverseInput>(inverse_bind,sizeof(Matrix)) ||
                               entry.inverse_input.changed();
    const auto revision=pose->exact->joint_revision(joint);
    if(!inverse_changed && entry.output.revision && !entry.output.changed() &&
       entry.clips==clips && entry.joint==joint && entry.joint_revision==revision) {
        // A new visual interval can retain the same exact endpoint. Keep its
        // animation binding current without repeating matrix work or writes.
        entry.binding.animation=pose->animation;
        entry.binding.time=pose->animation_time;
        return;
    }
    const auto inverse=read<Matrix>(inverse_bind);
    entry.inverse_input.sample();
    store(destination,clip_product(pose->at(joint).world,inverse));
    entry.output.bind<BlendTransform>(destination,sizeof(Matrix));
    entry.binding={pose->animation,joint,inverse,pose->animation_time};
    entry.clips=clips;entry.joint=joint;entry.joint_revision=revision;
    entry.output.sample();
}

inline bool update_hierarchy_node(unsigned node) {
    const auto state=ptr(node+24);
    if (!state) return false;
    const auto link=ptr(node+28);
    update_hierarchy(state,link ? ptr(link) : 0u);
    return true;
}


struct Animation {
    mutable std::shared_ptr<const AnimationClip> clip;
    mutable std::array<Word,5> binding{};
    mutable bool decoded{};
    mutable bool valid{};
    mutable std::uint64_t joint_generation{};
    void decode(const std::array<Word,5> &link,const JointChannels &joints) const {
        const auto track_header=link[0], modes=link[2], times=link[3], values=link[4];
        const auto count=ld32(track_header+12);
        std::vector<Track> tracks;
        extent(track_header,16ull+16ull*count);
        tracks.reserve(count);
        bool complete=true;
        for (unsigned i=0;i<count;++i) {
            const auto row=read<std::array<Word,4>>(track_header+16+16*i);
            const auto [target,count,time_index,value_index]=row;
            if (target>=joints.rows.size()) {
                complete=false;
                break;
            }
            const auto timestamps=ptr(times+4*time_index);
            const auto params=ptr(values+4*value_index);
            const auto mode=ld32(modes+4*i);
            Track track;
            track.joint=target;
            track.interpolation=static_cast<Interpolation>(mode);
            if (count) {
                extent(timestamps,4ull*count);
                track.times.reserve(count);
                for (unsigned key=0;key<count;++key) track.times.push_back(ld32(timestamps+4*key));
            }
            track.ordered=std::ranges::is_sorted(track.times);
            if (track.interpolation!=Interpolation::hold) {
                auto flags=ld32(params-16);
                if (!flags) flags=4608u;
                track.group={bool(flags&0x200u),bool(flags&0xfc00u),bool(flags&0x10000u)};
                const auto vectors=std::uint64_t(count)*track.groups()*(track.cubic() ? 3u : 1u);
                if (vectors) extent(params,16ull*vectors);
                std::vector<Vector> keys;keys.reserve(vectors);
                for (unsigned key=0;key<vectors;++key) keys.push_back(read<Vector>(params+16*key));
                track.set_keys(std::move(keys));
            }
            tracks.push_back(std::move(track));
        }
        clip=std::make_shared<const AnimationClip>(std::move(tracks),joints.rows.size());
        binding=link;
        joint_generation=joints.generation;
        valid=complete;
        decoded=true;
    }
    bool sample(unsigned state, Word frame,bool external_clock=false) const {
        auto link=read<std::array<Word,5>>(state);
        for (auto &entry:link) entry=address(entry);
        const auto &joints=joint_channels(link[1]);
        if (!decoded || joint_generation!=joints.generation || binding!=link) decode(link,joints);
        const auto time=visual_time();
        const bool same_frame=joints.animation.clip==clip && joints.animation.frame==frame;
        if(!same_frame) {
            auto &sampled=joints.clip_sample;
            sampled.resize(joints.rows.size());
            for(const auto joint:clip->destinations)sampled[joint]=joints.rows[joint].local;
            clip->sample(frame,sampled);
            for(const auto joint:clip->destinations)joints.apply_animation(joint,sampled[joint]);
        } else {
            // Anime reasserts only channels it authored. All other rows still
            // hold this frame's last sample; a camera or script can edit any axis.
            for(auto joint=joints.first_edit;joint!=~0u;joint=joints.rows[joint].next_edit) {
                auto local=joints.rows[joint].local;
                const auto &sample=joints.clip_sample[joint];
                const auto &keyed=clip->keyed_channels(joint);
                if(keyed[0])local.translation=sample.translation;
                if(keyed[1])local.euler=sample.euler;
                if(keyed[2])local.scale=sample.scale;
                joints.apply_animation(joint,local);
            }
        }
        joints.first_edit=~0u;
        joints.clip_sample_revision=joints.revision;
        if(!same_frame || joints.animation.source!=time) {
            joints.animation.publish(clip,frame,time,external_clock);
            joints.animation_revision=at1_geometry::world_resources.next_revision();
        }
        return valid;
    }
};

inline Word sample_animation(unsigned state, Word frame) {
    return owner<Animation>(state,44).sample(state,frame) ? 0u : ld32(0xa63360);
}
inline Word update_animation_node(unsigned state, unsigned clock) {
    auto frame=ld32(state+32);
    if (clock) {
        if (ld32(clock+4)) {
            frame=ld32(clock);
            store(state+32,frame);
        }
        store(clock+8,frame);
    }
    const auto status=owner<Animation>(state,44).sample(state,frame,clock && ld32(clock+4)) ? 0u : ld32(0xa63360);
    if (!status) store(state+32,frame+1);
    return status;
}

struct BoundsInput {};
struct ClipInput {};
struct ClipCamera {};
struct Visibility {
    struct Bounds { Vector low,high; };
    mutable Watch input, poses, camera;
    struct Row {Bounds bounds{}; std::uint64_t revision{}; Word flag{};};
    mutable std::vector<Row> results;
    mutable std::vector<std::pair<Word,unsigned>> clip_ranges;
    mutable Matrix camera_matrix{};
    mutable std::array<Word,4> camera_parameters{};
    mutable Vector lower{}, upper{};
    mutable std::uint64_t pose_revision{};
    mutable bool have_camera{};

    bool update_camera(unsigned view, Word &fcr) const {
        constexpr unsigned params_offset=224;
        Matrix matrix;
        std::array<Word,4> params;
        if(const auto *model=at1_model_collection::registry.model_for_common(view)) {
            if(camera.revision)camera={};
            matrix=model->camera.combined;
            params=model->appearance.clip;
        } else {
            const std::array<std::pair<Word,unsigned>,2> ranges{{{view,64},{view+params_offset,16}}};
            const bool rebound=camera.bind<ClipCamera>(view,240,ranges);
            if(!rebound && !camera.changed())return false;
            camera.sample();
            matrix=read<Matrix>(view);
            params=read<std::array<Word,4>>(view+params_offset);
        }
        const bool changed_matrix=std::memcmp(camera_matrix.data(),matrix.data(),sizeof(matrix))!=0;
        const bool changed_params=!have_camera || camera_parameters!=params;
        if (changed_matrix) camera_matrix=matrix;
        if (changed_params) {
            camera_parameters=params;
            const auto half_width=fp::ee::div(fcr,params[3],params[0]);
            const auto half_height=fp::ee::div(fcr,params[3],params[1]);
            lower={value(fp::ee::sub(fcr,bits(2048.f),half_width)),
                value(fp::ee::sub(fcr,bits(2048.f),half_height)),0,
                value(fp::ee::sub(fcr,params[2],params[3]))};
            upper={value(fp::ee::add(fcr,bits(2048.f),half_width)),
                value(fp::ee::add(fcr,bits(2048.f),half_height)),0,
                value(fp::ee::add(fcr,params[2],params[3]))};
        }
        have_camera=true;
        return changed_matrix || changed_params;
    }

    static bool outside(const Bounds &box, const Matrix &matrix, const Vector &min,
                        const Vector &max) {
        for (unsigned i=0;i<8;++i) {
            const auto point=project(matrix,{i&1 ? box.high[0] : box.low[0],
                i&2 ? box.high[1] : box.low[1], i&4 ? box.high[2] : box.low[2], 1.f});
            bool inside=true;
            for (unsigned lane:{0u,1u,3u}) {
                const auto low=lane==3 ? bits(min[lane]) : fp::mul(bits(min[lane]),bits(point[3]));
                const auto high=lane==3 ? bits(max[lane]) : fp::mul(bits(max[lane]),bits(point[3]));
                const auto p=bits(point[lane]);
                inside&=static_cast<std::int32_t>(fp::sub(p,low))>0 &&
                    static_cast<std::int32_t>(fp::sub(high,p))>0;
            }
            if (inside) return false;
        }
        return true;
    }
    void evaluate(unsigned state, Word &fcr) const {
        const auto count=ld32(state);
        if (!count) return;
        const auto rows=ptr(state+8), source=ptr(state+4), view=ptr(state+12);
        if(rows<block_header)throw std::runtime_error("Invalid HiP Clip rows");
        const auto transforms=clip_transforms(rows-block_header);
        if(count>transforms->exact->size())throw std::runtime_error("HiP visibility exceeds its Clip rows");
        const bool new_input=input.bind<BoundsInput>(source,extent(source,32ull*count));
        if (new_input || poses.at!=rows || clip_ranges.size()!=count) {
            extent(rows,std::uint64_t(clip_stride)*count);
            clip_ranges.clear();
            clip_ranges.reserve(count);
            for (unsigned i=0;i<count;++i)
                clip_ranges.emplace_back(rows+clip_stride*i+8,4);
        }
        const bool new_poses=poses.bind<ClipInput>(rows,clip_stride*count,clip_ranges);
        const bool new_camera=update_camera(view,fcr);
        const bool new_bounds=new_input || input.changed();
        if (!new_bounds && !new_poses && !new_camera && !poses.changed() && pose_revision==transforms->revision) return;
        const bool flags_changed=new_poses || poses.changed();
        results.resize(count);
        for(unsigned i=0;i<count;++i) {
            auto &result=results[i];
            const auto revision=transforms->exact->joint_revision(i);
            bool recalculate=new_camera || result.revision!=revision;
            if(new_bounds) {
                const auto next=read<Bounds>(source+32*i);
                recalculate|=std::memcmp(&next,&result.bounds,sizeof(next))!=0;
                result.bounds=next;
            }
            if(recalculate) {
                const auto model_view=clip_product(camera_matrix,transforms->at(i).world);
                result.flag=Word(outside(result.bounds,model_view,lower,upper));
                result.revision=revision;
            }
            const auto destination=rows+clip_stride*i+8;
            if(recalculate || flags_changed)store(destination,result.flag);
        }
        input.sample();
        poses.sample();
        pose_revision=transforms->revision;
    }
};

inline void update_visibility(unsigned state, Word &fcr) {
    owner<Visibility>(state,16).evaluate(state,fcr);
}

struct Attachment {
    mutable unsigned joints{}, clips{};
    mutable std::uint64_t joint_lifetime{};
    mutable Watch clip_source;
    bool valid() const {
        return joints && clips && joint_lifetime==at1_geometry::world_resources.lifetime(joints) &&
            clip_source.revision->value;
    }
    void bind(unsigned joint_header,unsigned clip_header) const {
        joint_channels(joint_header);
        clip_source.bind<Attachment>(clip_header,16);
        joints=joint_header;
        joint_lifetime=at1_geometry::world_resources.lifetime(joints);
        clips=clip_header;
    }
    void write(unsigned object, unsigned descriptor, unsigned position, unsigned angles,
               unsigned scale) const {
        const auto selected=ld32(descriptor+8);
        const auto pose=clip_transforms(clips);
        const auto world=clip_product(read<Matrix>(object+320),pose->at(selected).world);
        store(position,project(world,read<Vector>(descriptor+16)));

        auto basis=world;
        basis[3]=origin;
        // The attachment author applies local Euler rotations Z, X, Y
        // before extracting forward and up from the combined basis.
        constexpr unsigned yxz=256;
        const auto orientation=clip_product(basis,rotation(read<Vector>(descriptor+32),yxz));
        const auto &forward=orientation[2];
        const auto &up=orientation[1];
        const auto y=std::atan2(-forward[0],-forward[2]);
        const auto cy=std::cos(y), sy=std::sin(y);
        const auto x=std::atan2(-forward[1],sy*forward[0]+cy*forward[2]);
        const auto cx=std::cos(x), sx=std::sin(x);
        const auto z=std::atan2(-(cy*up[0]-sy*up[2]),cx*up[1]+sx*(sy*up[0]+cy*up[2]));
        store(angles,bits(x));
        store(angles+4,bits(y));
        store(angles+8,bits(z));
        store(scale,joint_channels(joints).rows.at(selected).local.scale);
    }
};

inline bool query_attachment(Cpu &c) {
    const auto object=address(c.r[4].w[0]);
    const auto graph=ptr(object+12);
    const auto &attachment=owner<Attachment>(graph,32);
    if (!attachment.valid()) return false;
    attachment.write(object,address(c.r[5].w[0]),address(c.r[6].w[0]),
        address(c.r[7].w[0]),address(c.r[8].w[0]));
    c.pc=c.r[31].w[0];
    return true;
}

inline void bind_attachment(Cpu &c) {
    const auto object=address(c.r[17].w[0]);
    const auto &attachment=owner<Attachment>(ptr(object+12),32);
    attachment.bind(address(c.r[2].w[0]),ptr(c.r[29].w[0]));
    attachment.write(object,address(c.r[16].w[0]),address(c.r[18].w[0]),
        address(c.r[19].w[0]),address(c.r[20].w[0]));
}
} // namespace ps2::hip_pose
