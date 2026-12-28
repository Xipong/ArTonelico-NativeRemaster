#pragma once
#include "at1_deferred_order.hpp"
#include "at1_geometry.hpp"
#include "at1_model_collection.hpp"
#include "at1_model_transform.hpp"
#include "at1_scene_camera.hpp"
#include "at1_visual_state.hpp"
#include "at1_motion_accent.hpp"
#include "ps2/ee_clock.hpp"
#include "ps2/fpu.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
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
#include <utility>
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

struct Watch : Resources::InputSnapshot {
    unsigned at{}, bytes{};

    template<class Tag> bool bind(unsigned source, unsigned size,
            std::span<const std::pair<Word,unsigned>> ranges={}) {
        if (at==source && bytes==size && bound()) return false;
        extent(source,size);
        auto lease=at1_geometry::world_resources.watch_input<Tag>(source,size,ranges);
        if (!lease) throw std::runtime_error("HiP pose could not bind its resource");
        at=source;
        bytes=size;
        revision=std::move(lease);
        sampled=0;
        return true;
    }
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
inline Word project_lane(const Matrix &m, const Vector &p, unsigned lane, unsigned terms=4) {
    auto word=fp::mul(bits(m[0][lane]),bits(p[0]));
    for (unsigned column=1;column<terms;++column)
        word=fp::add(word,fp::mul(bits(m[column][lane]),bits(p[column])));
    return word;
}
inline Vector project(const Matrix &m, const Vector &p, unsigned terms=4) {
    Vector out{};
    for (unsigned lane=0;lane<4;++lane)
        out[lane]=value(project_lane(m,p,lane,terms));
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
        float reduced=euler[axis];
        if(reduced==0.f) {
            axis_rotation[axis][3]=half_sine(.5f*value(0x40490fdbu));
            continue;
        }
        // The VU product truncates towards zero. Below pi it cannot
        // yield a whole step; keep the exact reduction at either boundary.
        if((bits(reduced)&fp::kAbs)>=0x40490fdbu) {
            const auto steps=std::int64_t(std::bit_cast<std::int32_t>(
                fp::cvt_w_s(fp::mul(bits(reduced),0x3ea2f983u))));
            reduced-=float((steps+(steps<0 ? -1 : 1))/2)*value(0x40c90fdbu);
        }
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

struct Pivots {};

inline unsigned row_count(unsigned block) {
    return unsigned(std::max(0,std::bit_cast<std::int32_t>(ld32(block+12))));
}

// Both tables observe only their layout. The Joint and Clip callbacks
// own the mutable rows, which are imported once per allocation or resize.
template<class Table>
std::shared_ptr<const Table> pose_table(unsigned block,unsigned stride,unsigned header_offset) {
    auto &resources=at1_geometry::world_resources;
    auto table=resources.get_attachment<Table>(block,0).first;
    if(table && !table->layout.changed())return table;
    extent(block,block_header);
    const auto count=row_count(block);
    const auto bytes=extent(block,block_header+std::uint64_t(stride)*count);
    const std::array ranges{std::pair{block+header_offset,block_header-header_offset}};
    Watch layout;
    layout.bind<Table>(block,bytes,ranges);
    if(!table)table=resources.get_attachment<Table>(block,0).first;
    table->import(block,count);
    layout.sample();
    table->layout=std::move(layout);
    return table;
}

// Validate the complete table before replacing any live pose.
template<class Row>
auto restore_tables(state::Stream &stream,unsigned stride,auto validate) {
    std::vector<std::pair<unsigned,std::vector<Row>>> restored;
    unsigned previous=0;
    const auto count=stream.count(0);
    for(unsigned i=0;i<count;++i) {
        auto &[block,rows]=restored.emplace_back();
        stream.pod(block);
        if(block<=previous || (block&15u))throw std::runtime_error("Invalid HiP pose identity");
        previous=block;
        extent(block,block_header);
        const auto size=row_count(block);
        extent(block,block_header+std::uint64_t(stride)*size);
        stream.vec(rows);
        validate(rows,size);
    }
    return restored;
}

struct LocalJoint {
    Vector translation, euler, scale;
};
static_assert(sizeof(LocalJoint)==48);

enum class Interpolation : unsigned { linear, step=1, hermite=4, bezier=8, hold=16 };
// EE and rendering can prepare the same interval independently.
class CubicKeys {
    const std::vector<Vector> controls_;
    const unsigned stride_;
    const Interpolation interpolation_;
    std::vector<scene_source::DeferredResult<Vector[]>> coefficients_;
public:
    CubicKeys(std::vector<Vector> keys,unsigned stride,Interpolation interpolation)
        :controls_(std::move(keys)),stride_(stride),interpolation_(interpolation),
         coefficients_(controls_.size()/stride) {}
    const Vector *interval(unsigned index) const {
        return coefficients_[index].acquire([&] {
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
    // The retail clock reduces its cursor in track order. Detect a loop
    // seam before each reduction and remember it for every dependent track.
    std::vector<std::uint8_t> probe_seams(double from,double to) const {
        std::vector<std::uint8_t> seams;
        seams.reserve(periods_.size());
        bool seam=!std::isfinite(from) || !std::isfinite(to);
        for(const auto period:periods_) {
            seam=seam || !period || std::floor(from/double(period))!=std::floor(to/double(period));
            seams.push_back(seam);
            if(!seam) {from=wrap(from,period);to=wrap(to,period);}
        }
        return seams;
    }
    void sample_joint(unsigned joint,std::span<const double> clocks,LocalJoint &local,IntervalCache &interval) const {
        if(joint>=joint_tracks_.size())return;
        for(auto i=joint_tracks_[joint].first;i!=~0u;i=bindings_[i].next)
            interval.sample(tracks[i],bindings_[i].grid,clocks[bindings_[i].clock],local);
    }
    const std::array<bool,3> &keyed_channels(unsigned joint) const {return joint_tracks_[joint].keyed;}
    bool continuous_probe(unsigned joint,unsigned channel,std::span<const std::uint8_t> seams) const noexcept {
        if(joint>=joint_tracks_.size() || channel>=3 || !joint_tracks_[joint].keyed[channel] ||
           seams.size()!=periods_.size())return false;
        for(auto i=joint_tracks_[joint].first;i!=~0u;i=bindings_[i].next) {
            const auto &track=tracks[i];
            if(!track.has_keys() || !track.group[channel])continue;
            if(track.stepped() || track.interpolation==Interpolation::hold || seams[bindings_[i].clock])return false;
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

    void import(unsigned block,unsigned count) const {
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

    void apply_animation(unsigned index,const AnimationClip &clip) const {
        auto &row=rows[index];
        // Unkeyed channels belong to scripts, even on a repeated frame.
        const auto &keyed=clip.keyed_channels(index);
        auto &local=clip_sample[index];
        if(!keyed[0])local.translation=row.local.translation;
        if(!keyed[1])local.euler=row.local.euler;
        if(!keyed[2])local.scale=row.local.scale;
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
    return *pose_table<JointChannels>(block,joint_stride,8);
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
    const auto restored=restore_tables<EditedRow>(stream,joint_stride,[](const auto &edits,unsigned rows) {
        unsigned next=0;
        for(const auto &edit:edits) {
            if(edit.index<next || edit.index>=rows)throw std::runtime_error("Invalid HiP Joint index");
            next=edit.index+1;
        }
    });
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
    bool refresh_skin_anchor(const WorldAnimation &selected,std::int64_t time,unsigned joint,
                             const Matrix &inverse,Matrix &result) const override {
        if(captured_->time.time_ns!=time || captured_->pose.get()==&selected)return false;
        Matrix world,normal;
        if(!selected.sample(time,joint,world,normal))
            throw std::runtime_error("Invalid replacement skin joint");
        result=clip_product(world,inverse);
        return true;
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
    for(unsigned axis=0;axis<3;++axis)basis[axis]=transform(parent_normal,basis[axis]);
    basis[3]=origin;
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

    void import(unsigned block,unsigned count) const {
        std::vector<JointTransform> rows;
        rows.reserve(count);
        for(unsigned i=0;i<count;++i)rows.push_back(read<JointTransform>(block+block_header+clip_stride*i+16));
        exact=std::make_shared<const ExactClipPose>(std::move(rows));
        source_cache={};shape_joints.clear();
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
    return pose_table<ClipTransforms>(block,clip_stride,12);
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
    auto restored=restore_tables<JointTransform>(stream,clip_stride,[](const auto &rows,unsigned size) {
        if(rows.size()!=size)throw std::runtime_error("Invalid HiP Clip pose size");
    });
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
    struct Coefficients {
        Matrix from,to;
        visual_state::TransformMotion motion;
        Coefficients(const Matrix &a,const Matrix &b):from(a),to(b) {}
    };
    Matrix sample(std::int64_t time_ns,std::optional<Coefficients> &cache) const noexcept {
        const auto t=visual_state::phase(begin,end,time_ns);
        if(t==1.f)return to;
        if(t==0.f || from==to)return from;
        if(!cache || cache->from!=from || cache->to!=to)
            cache.emplace(from,to);
        return cache->motion.at(cache->from,cache->to,t);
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

struct JointOrientation {
    auto operator()(const Vector &key,unsigned order) const {
        return normalized_orientation(joint_orientation(key,order));
    }
};
using ProceduralRotations=visual_state::ProceduralRotations<JointOrientation>;

struct SkeletonSample : JointPathCache {
    ProceduralRotations rotations;
    JointPathCache exact_paths;
    std::vector<double> clocks;
    AnimationClip::IntervalCache interval;
    std::uint64_t publication{},revision{};
    std::int64_t time{};
    float phase{};
    bool exact{},clocks_ready{},accented{};
    const PoseTransition *transition{};
    JointTransform root;
    double frame{};
    std::size_t event{};
    std::optional<ParentMotion::Coefficients> parent_coefficients;
};
// Root motion and clip activation have separate timing. The numeric key
// owns the root even when a clip change still selects the preceding pose.
struct VisualSkeletonPose {
    std::shared_ptr<const SkeletonTopology> topology;
    LocalPose source;
    std::shared_ptr<const ExactClipPose> exact;
    VisualChannelOwnership owner_channels;
    LocalPose previous;
    scene_source::VisualTime begin,end;
    ParentMotion parent;
    AnimationClock clock;
    unsigned rotation_order;
    bool discrete{};
    std::shared_ptr<const PoseTransition> transition{};
    bool hard_cut{};

    void prepare(SkeletonSample &cache,std::int64_t time,const Matrix &root,std::optional<double> cursor,
                 bool accent=false) const {
        cache.time=time;
        cache.transition=accent && transition && transition->active_at(time) ? transition.get() : nullptr;
        cache.phase=visual_state::phase(begin,end,time);
        cache.root.world=root;
        cache.root.normal=root;
        cache.root.normal[3]=origin;
        const auto first=clock.start_ns+(end.time_ns-clock.source.time_ns);
        const auto elapsed=std::max(time,first)-end.time_ns;
        const bool anchored=cursor ? *cursor==double(clock.frame) : clock.rate==0. || !elapsed;
        cache.exact=!cache.transition && cache.phase==1.f && root==parent.to && (!clock.clip || anchored);
        cache.frame=cursor ? *cursor : double(clock.frame)+double(elapsed)*clock.rate/1.e9;
        cache.clocks_ready=false;
        ++cache.revision;
    }
    bool sample(SkeletonSample &cache,unsigned joint,Matrix &world,Matrix &normal) const {
        if(joint>=exact->size() || !topology || end.time_ns<0)return false;
        // A Clip may contain rows outside the reachable hierarchy. Those
        // rows retain their authored matrices even under a moving root.
        const auto &result=cache.exact || joint>=topology->position.size() || topology->position[joint]==~0u ?
            exact->at(joint,cache.exact_paths) : joint_at(cache,joint);
        world=result.world;
        normal=result.normal;
        return true;
    }
    std::shared_ptr<const PoseTransition> transition_from(const VisualSkeletonPose &old) const {
        if(!clock.clip || !old.clock.clip || clock.clip==old.clock.clip ||
           !topology || topology!=old.topology || rotation_order!=old.rotation_order ||
           !visual_state::ordered(old.end,end) ||
           old.end.time_ns<0 || end.time_ns>INT64_MAX-PoseTransition::velocity_probe_ns ||
           end.time_ns-old.end.time_ns>scene_source::visual_history_ns ||
           source->size()!=old.source->size())return {};
        // Root motion never enters the fit. Read the outgoing clip on
        // its left (including a previous in-flight correction) and the
        // new clip on its right without allocating a second hierarchy.
        SkeletonSample scratch,before,after;
        old.prepare(scratch,end.time_ns,old.parent.to,{},true);
        old.prepare(before,end.time_ns-PoseTransition::velocity_probe_ns,old.parent.to,{},true);
        prepare(after,end.time_ns+PoseTransition::velocity_probe_ns,parent.to,{});
        scratch.phase=before.phase=after.phase=1.f;
        const auto outgoing_seams=old.clock.clip->probe_seams(before.frame,scratch.frame);
        const auto incoming_seams=clock.clip->probe_seams(double(clock.frame),after.frame);
        auto out=std::make_shared<PoseTransition>();
        out->activation=end;out->joints.resize(source->size());
        bool any=false;
        for(const auto &node:topology->order) {
            const auto joint=node.ordinal;
            const auto &to=(*source)[joint];
            const auto a=old.owner_channels.fields(*old.clock.clip,joint,(*old.source)[joint]);
            const auto b=owner_channels.fields(*clock.clip,joint,to);
            const auto eligible=[&](unsigned channel) {
                return !a[channel] && !b[channel] &&
                    old.clock.clip->continuous_probe(joint,channel,outgoing_seams) &&
                    clock.clip->continuous_probe(joint,channel,incoming_seams);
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
                        joint_orientation(local.euler,rotation_order));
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

private:
    static float angle_delta(float from,float to) noexcept {
        constexpr float pi=std::numbers::pi_v<float>;
        const auto delta=to-from;
        return std::abs(delta)>pi ? std::remainder(delta,2.f*pi) : delta;
    }
    LocalJoint local_at(SkeletonSample &cache,unsigned joint,std::optional<Matrix> &sampled_rotation) const {
        auto local=(*source)[joint];
        const auto &from=(*previous)[joint],&to=(*source)[joint];
        const auto fields=clock.clip ? owner_channels.fields(*clock.clip,joint,to) : std::array{true,true,true};
        if(clock.clip && (!fields[0] || !fields[1] || !fields[2])) {
            if(!cache.clocks_ready) {
                clock.clip->visual_clocks(cache.frame,cache.clocks);
                cache.interval={};
                cache.clocks_ready=true;
            }
            clock.clip->sample_joint(joint,cache.clocks,local,cache.interval);
        }
        // Moving joints often keep translation and scale fixed. Retain the
        // first exact value when the two channels compare equal, including
        // the sign of a zero which differs between the two authors.
        const auto channel=[&](const Vector &a,const Vector &b) {
            return a==b ? a : visual_state::mix(a,b,cache.phase);
        };
        if(fields[0])local.translation=channel(from.translation,to.translation);
        if(fields[1]) {
            local.euler=cache.phase==0.f ? from.euler : to.euler;
            if(cache.phase>0.f && cache.phase<1.f && from.euler!=to.euler) {
                if(const auto *basis=cache.rotations.find(joint,from.euler,to.euler,rotation_order,cache.phase))
                    sampled_rotation=*basis;
                else {
                    unsigned changed_axes=0;
                    for(unsigned axis=0;axis<3;++axis) {
                        const auto delta=angle_delta(from.euler[axis],to.euler[axis]);
                        changed_axes+=unsigned(delta!=0.f);
                        local.euler[axis]=from.euler[axis]+cache.phase*delta;
                    }
                    // Independent Euler arcs do not describe the shortest
                    // physical rotation when several axes change (including
                    // alternate Euler representations of the very same pose).
                    // Only procedural/source-owned channels take this path;
                    // the clip's authored Euler curves are sampled above as-is.
                    if(changed_axes>1 && scene_camera::detail::finite(from.euler) &&
                       scene_camera::detail::finite(to.euler))
                        cache.rotations.prepare(sampled_rotation,joint,source->size(),from.euler,to.euler,
                                                rotation_order,cache.phase);
                }
            }
        }
        if(fields[2])local.scale=channel(from.scale,to.scale);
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
                if(const auto q=normalized_orientation(joint_orientation(local.euler,rotation_order))) {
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
        return cache.at(joint,[&](unsigned){return cache.revision;},*topology,cache.root,[&](const HierarchyJoint &node,const JointTransform &parent) {
            // With a procedural rotation alone, held translation and scale
            // both select their first key. Keep composing with the current
            // parent and pivot, even when the local basis is reusable.
            if(!clock.clip && cache.phase>0.f && cache.phase<1.f) {
                const auto &from=(*previous)[node.ordinal],&to=(*source)[node.ordinal];
                if(from.translation==to.translation && from.scale==to.scale) {
                    if(const auto *basis=cache.rotations.find(node.ordinal,from.euler,to.euler,rotation_order,cache.phase))
                        return compose_joint(from,node.pivot,parent.world,parent.normal,rotation_order,basis);
                    // A held joint or a single Euler channel never needs a
                    // quaternion arc. Retain the authored rotation order and
                    // the original float arithmetic, including turns across pi.
                    const auto changed=unsigned(from.euler[0]!=to.euler[0]) |
                                      (unsigned(from.euler[1]!=to.euler[1])<<1) |
                                      (unsigned(from.euler[2]!=to.euler[2])<<2);
                    if(!changed)return compose_joint(from,node.pivot,parent.world,parent.normal,rotation_order);
                    if(std::has_single_bit(changed) && scene_camera::detail::finite(from.euler)) {
                        const auto axis=unsigned(std::countr_zero(changed));
                        auto local=from;
                        local.euler[axis]+=cache.phase*angle_delta(from.euler[axis],to.euler[axis]);
                        return compose_joint(local,node.pivot,parent.world,parent.normal,rotation_order);
                    }
                }
            }
            std::optional<Matrix> sampled_rotation;
            const auto local=local_at(cache,node.ordinal,sampled_rotation);
            return compose_joint(local,node.pivot,parent.world,parent.normal,rotation_order,
                                 sampled_rotation ? &*sampled_rotation : nullptr);
        });
    }
};

// Retain the same bounded window as object and camera curves. A leaf is
// immutable once published and contains no pointer to an older publication.
class VisualSkeletonTimeline final : public scene_source::WorldAnimation,
                                     public visual_state::CoefficientHistory<VisualSkeletonPose> {
    const std::uint64_t publication_=skeleton_publication_id();
    struct Reader final : WorldAnimation::Reader {
        const VisualSkeletonTimeline &timeline;
        SkeletonSample cache;
        explicit Reader(const VisualSkeletonTimeline &source):timeline(source) {}
        bool sample(std::int64_t time,unsigned joint,Matrix &world,Matrix &normal) override {
            return timeline.sample_cached(cache,time,joint,world,normal);
        }
    };
    static Leaf seal(VisualSkeletonPose pose,const VisualSkeletonTimeline *prior,bool accent) {
        pose.hard_cut=pose.discrete;
        if(prior) {
            const auto history=prior->view();
            const auto &last=*history.back();
            const bool coalesced=last.end==pose.end;
            if(coalesced) {
                // A same-time correction replaces the destination only.
                if(!pose.discrete && visual_state::ordered(last.parent.begin,last.parent.end)) {
                    pose.parent.begin=last.parent.begin;
                    pose.parent.from=last.parent.from;
                }
                pose.discrete|=last.discrete;
                pose.hard_cut|=last.hard_cut;
            }
            pose.discrete|=last.clock.clip!=pose.clock.clip || last.clock.start_ns!=pose.clock.start_ns;
            const auto distinct=history.size()-std::size_t(coalesced);
            if(accent && !pose.hard_cut && distinct) {
                const auto &left=*history[distinct-1];
                if(visual_state::ordered(left.end,pose.end) && left.topology==pose.topology) {
                    if(left.clock.clip!=pose.clock.clip)pose.transition=pose.transition_from(left);
                    // This pose also serves samples between the two ticks. Keep
                    // the tail even if it expires before the new tick ends.
                    else if(left.clock.start_ns==pose.clock.start_ns && left.transition &&
                            left.transition->active_at(left.end.time_ns))pose.transition=left.transition;
                    else if(left.clock.start_ns!=pose.clock.start_ns)pose.hard_cut=true;
                }
            }
        }
        return std::make_shared<const VisualSkeletonPose>(std::move(pose));
    }

    std::size_t selection(std::size_t numeric,std::int64_t time) const noexcept {
        const auto &key=view()[numeric];
        return numeric && key->discrete && time<key->end.time_ns ? numeric-1 : numeric;
    }
    void select(SkeletonSample &cache,std::int64_t time,bool accent) const {
        const auto events=view();
        const auto numeric_index=segment_index(time);
        cache.event=selection(numeric_index,time);
        const auto &numeric=events[numeric_index];
        std::optional<double> cursor;
        if(numeric_index && cache.event==numeric_index && time<numeric->end.time_ns) {
            const auto &left=*events[numeric_index-1];
            if(left.clock.clip && numeric->clock.frame>=left.clock.frame && time>=left.end.time_ns &&
                    visual_state::ordered(left.end,numeric->end)) {
                // Holds and coalesced callbacks traverse exactly the observed
                // number of steps, irrespective of nominal extrapolation rate.
                const auto alpha=double(time-left.end.time_ns)/double(numeric->end.time_ns-left.end.time_ns);
                cursor=double(left.clock.frame)+alpha*double(numeric->clock.frame-left.clock.frame);
            }
        }
        const auto &pose=*events[cache.event];
        const auto &motion=visual_state::ordered(numeric->parent.begin,numeric->parent.end) ?
            numeric->parent : pose.parent;
        if(time==pose.end.time_ns && &pose==numeric.get() &&
           !(accent && pose.transition && pose.transition->active_at(time))) {
            cache.exact=true;
            cache.transition=nullptr;
        } else pose.prepare(cache,time,motion.sample(time,cache.parent_coefficients),cursor,accent);
        cache.publication=publication_;
        cache.time=time;
        cache.accented=accent;
    }
public:
    explicit VisualSkeletonTimeline(VisualSkeletonPose pose,const VisualSkeletonTimeline *previous=nullptr,
                                    bool accent=visual_state::animation_transitions_enabled())
        :CoefficientHistory(seal(std::move(pose),previous,accent),previous) {}
    bool visual_adjusted_at(std::int64_t time) const noexcept override {
        const auto &pose=*view()[selection(segment_index(time),time)];
        return pose.transition && pose.transition->active_at(time);
    }
    std::unique_ptr<WorldAnimation::Reader> make_reader() const override {
        return std::make_unique<Reader>(*this);
    }
    bool sample(std::int64_t time,unsigned joint,Matrix &world,Matrix &normal) const override {
        static thread_local SkeletonSample cache;
        return sample_cached(cache,time,joint,world,normal);
    }
    bool sample_cached(SkeletonSample &cache,std::int64_t time,unsigned joint,Matrix &world,Matrix &normal) const {
        const bool accent=visual_state::smooth_animation_transitions();
        // A nested authored capture may query the same publication, reader
        // and timestamp as an accented display sample. Never reuse its pose.
        if(cache.publication!=publication_ || cache.time!=time || cache.accented!=accent)select(cache,time,accent);
        return view()[cache.event]->sample(cache,joint,world,normal);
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
    mutable std::shared_ptr<const VisualSkeletonTimeline> timeline;

    void rebuild(const JointChannels &joints,unsigned pivot) const {
        const auto count=unsigned(joints.rows.size());
        // Link siblings backwards so a depth-first walk keeps authored
        // order without a separate allocation for every parent's children.
        std::vector<unsigned> first(count+1,root),next(count);
        for(auto index=count;index--;) {
            const auto parent=joints.rows[index].parent;
            if(parent==root || parent<count)
                next[index]=std::exchange(first[parent==root ? count : parent],index);
        }
        std::vector<Joint> topology;
        topology.reserve(count);
        for(auto i=first[count];i!=root;) {
            topology.push_back({i,joints.rows[i].parent,pivot ? read<Vector>(pivot+block_header+16*i) : Vector{}});
            if(first[i]!=root) {i=first[i];continue;}
            while(i!=root && next[i]==root)i=joints.rows[i].parent;
            if(i!=root)i=next[i];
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
        timeline=std::make_shared<const VisualSkeletonTimeline>(VisualSkeletonPose{
            order,channels,pose->exact,joints.visual_ownership(),previous_channels,previous_time,time,
            motion,joints.animation,joints.rotation_order,cut},timeline.get());
        const auto publication=std::make_shared<const SkeletonPublication>(SkeletonPublication{time,timeline});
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
    return value && !value->output.changed() ? value->binding :
        scene_source::WorldAnimationBinding{};
}
inline void update_blend_matrix(unsigned destination,unsigned clips,unsigned joint,unsigned inverse_bind) {
    clips=address(clips);destination=address(destination);inverse_bind=address(inverse_bind);
    const auto pose=clip_transforms(clips);
    const auto &entry=owner<BlendTransform>(destination,sizeof(Matrix));
    const auto inverse_changed=entry.inverse_input.bind<BlendInverseInput>(inverse_bind,sizeof(Matrix)) ||
                               entry.inverse_input.changed();
    const auto revision=pose->exact->joint_revision(joint);
    if(!inverse_changed && !entry.output.changed() &&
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
    mutable bool valid{};
    template<class T> static std::vector<T> read_keys(unsigned at,std::uint64_t count) {
        if(!count)return {};
        const auto bytes=extent(at,count*sizeof(T));
        std::vector<T> keys(count);
        std::memcpy(keys.data(),ram_access_range(at,bytes),bytes);
        return keys;
    }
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
            track.times=read_keys<Word>(timestamps,count);
            track.ordered=std::ranges::is_sorted(track.times);
            if (track.interpolation!=Interpolation::hold) {
                auto flags=ld32(params-16);
                if (!flags) flags=4608u;
                track.group={bool(flags&0x200u),bool(flags&0xfc00u),bool(flags&0x10000u)};
                const auto vectors=std::uint64_t(count)*track.groups()*(track.cubic() ? 3u : 1u);
                track.set_keys(read_keys<Vector>(params,vectors));
            }
            tracks.push_back(std::move(track));
        }
        clip=std::make_shared<const AnimationClip>(std::move(tracks),joints.rows.size());
        binding=link;
        joint_generation=joints.generation;
        valid=complete;
    }
    bool sample(unsigned state, Word frame,bool external_clock=false) const {
        auto link=read<std::array<Word,5>>(state);
        for (auto &entry:link) entry=address(entry);
        const auto &joints=joint_channels(link[1]);
        if (!clip || joint_generation!=joints.generation || binding!=link) decode(link,joints);
        const auto time=visual_time();
        const bool same_frame=joints.animation.clip==clip && joints.animation.frame==frame;
        if(!same_frame) {
            joints.clip_sample.resize(joints.rows.size());
            clip->sample(frame,joints.clip_sample);
            for(auto joint:clip->destinations)joints.apply_animation(joint,*clip);
        } else {
            for(auto joint=joints.first_edit;joint!=~0u;joint=joints.rows[joint].next_edit)
                joints.apply_animation(joint,*clip);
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
        const auto inside=[](Word p,Word low,Word high) {
            return static_cast<std::int32_t>(fp::sub(p,low))>0 &&
                   static_cast<std::int32_t>(fp::sub(high,p))>0;
        };
        unsigned duplicate=0;
        for(unsigned axis=0;axis<3;++axis)
            if(bits(box.high[axis])==bits(box.low[axis]))duplicate|=1u<<axis;
        for (unsigned i=0;i<8;++i) {
            if(i&duplicate)continue;
            const Vector point{i&1 ? box.high[0] : box.low[0], i&2 ? box.high[1] : box.low[1],
                               i&4 ? box.high[2] : box.low[2], 1.f};
            const auto w=project_lane(matrix,point,3);
            if(!inside(w,bits(min[3]),bits(max[3])))continue;
            const auto visible=[&](unsigned lane) {
                return inside(project_lane(matrix,point,lane),fp::mul(bits(min[lane]),w),fp::mul(bits(max[lane]),w));
            };
            if(visible(0) && visible(1))return false;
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
                const auto &world=transforms->at(i).world;
                Matrix model_view{};
                for(unsigned column=0;column<4;++column)
                    for(unsigned lane:{0u,1u,3u})
                        model_view[column][lane]=value(project_lane(camera_matrix,world[column],lane));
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
            clip_source.bound();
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
