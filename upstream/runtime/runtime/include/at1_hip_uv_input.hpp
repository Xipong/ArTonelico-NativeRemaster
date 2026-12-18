#pragma once

#include "at1_scene_source.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace ps2::hip_scene {
using UvWord=std::array<std::uint32_t,2>;
inline UvWord uv_word(const void *value) noexcept {
    UvWord result;std::memcpy(result.data(),value,8);return result;
}

// One authored input bank is an immutable view of its mesh groups. The
// source history already retains the exact geometry of each group; it does
// not need a second array of four copied words for every vertex. Resolve a
// word only when a later UV producer or a checkpoint actually reads it.
class UvWords {
    struct Group {
        unsigned first;
        std::array<UvWord,2> header;
        std::shared_ptr<const scene_source::WorldGeometry> source;
    };
    // Ordered sections flush after each group. Keep that common case in the bank.
    Group first_{};
    std::vector<Group> rest_;
    unsigned size_{};
    const Group &group_at(unsigned index) const {
        if(index>=size_)throw std::out_of_range("HiP UV input word");
        if(rest_.empty() || index<rest_.front().first)return first_;
        return *std::prev(std::upper_bound(rest_.begin(),rest_.end(),index,
            [](unsigned at,const Group &entry){return at<entry.first;}));
    }
public:
    bool empty() const noexcept {return !size_;}
    unsigned size() const noexcept {return size_;}
    void append(UvWord count,UvWord attributes,std::shared_ptr<const scene_source::WorldGeometry> source) {
        if(!source || !source->count || source->count>source->vertex_extent() ||
           size_>std::numeric_limits<unsigned>::max()-2 ||
           source->count>(std::numeric_limits<unsigned>::max()-size_-2)/4)
            throw std::logic_error("invalid HiP UV input group");
        const auto next=size_+2+4*source->count;
        Group group{size_,{count,attributes},std::move(source)};
        if(size_)rest_.push_back(std::move(group));
        else first_=std::move(group);
        size_=next;
    }
    bool ready(unsigned index) const {
        const auto &group=group_at(index);
        return index-group.first<2 || !group.source->vertex_view || group.source->vertex_view->ready();
    }
    UvWord at(unsigned index) const {
        const auto &group=group_at(index);
        const auto offset=index-group.first;
        if(offset<2)return group.header[offset];
        const auto &vertex=group.source->vertex((offset-2)/4);
        switch((offset-2)%4) {
        case 0:return uv_word(vertex.local.data());
        case 1:return uv_word(vertex.normal.data());
        case 2:return uv_word(vertex.uv.data());
        default:return uv_word(vertex.extra.data());
        }
    }
};

} // namespace ps2::hip_scene
