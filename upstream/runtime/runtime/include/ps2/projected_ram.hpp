#pragma once
#include "ram_snapshot.hpp"
#include <map>
#include <utility>

namespace ps2 {

// A device publication owns a value, not a callback with side effects. Keep
// only the last writer of each byte. Discarding a covered range never needs
// the old pixels, including when the device has not executed the command.
class ProjectedRam {
    struct Slice {
        std::uint32_t end;
        std::size_t extent, offset;
        std::shared_ptr<const DeviceRamBytes> source;
    };
    using Map=std::map<std::uint32_t,Slice>;
    std::uint32_t begin_=0,end_=0;
    // Alternating CPU spans between live device slices need no tree walk.
    // Invalidate both proofs whenever the covered addresses change.
    struct Interval {
        std::uint32_t first{},end{};
        bool contains(std::uint32_t at,std::uint32_t stop) const {
            return first<=at && stop<=end;
        }
    };
    mutable Interval gaps_[2]{};
    Map slices_;
    void update_bounds() {
        gaps_[0]=gaps_[1]={};
        begin_=empty()?0:slices_.begin()->first;
        end_=empty()?0:slices_.rbegin()->second.end;
    }

    auto first_overlap(std::uint32_t at) const {
        auto it=slices_.lower_bound(at);
        const auto previous_end=it==slices_.begin() ? 0u : std::prev(it)->second.end;
        if(previous_end>at)return std::prev(it);
        if(it!=slices_.end() && at<it->first) {
            gaps_[1]=gaps_[0];
            gaps_[0]={previous_end,it->first};
        }
        return it;
    }
    Map::const_iterator split(std::uint32_t at) {
        const auto it=first_overlap(at);
        if(it==slices_.end() || it->first>=at) return it;
        auto tail=it->second;
        tail.offset+=at-it->first;
        auto next=slices_.emplace_hint(std::next(it),at,std::move(tail));
        std::prev(next)->second.end=at;
        return next;
    }

public:
    bool empty() const {return slices_.empty();}
    bool intersects(std::uint32_t at,std::uint32_t end) const {
        return at<end_ && begin_<end && !gaps_[0].contains(at,end) && !gaps_[1].contains(at,end);
    }
    template<class F>
    void visit(std::uint32_t at,std::uint32_t end,F consume) const {
        if(!intersects(at,end))return;
        for(auto it=first_overlap(at);it!=slices_.end() && it->first<end;++it) {
            const auto &slice=it->second;
            const auto lo=std::max(at,it->first),stop=std::min(end,slice.end);
            consume(lo,stop,slice.source,slice.extent,slice.offset+lo-it->first);
        }
    }
    std::size_t prefix(std::uint32_t at,std::uint32_t end) const {
        if(!intersects(at,end))return end-at;
        const auto it=first_overlap(at);
        if(it==slices_.end())return end-at;
        return std::min(end,std::max(it->first,at))-at;
    }
    void replace(std::uint32_t at,std::uint32_t end,std::shared_ptr<const DeviceRamBytes> source={}) {
        // Consecutive capture spans append in order. A previous bank
        // can stay live while a current span is published again. Reuse an
        // exact node, including after a split with a nonzero source offset.
        if(source) {
            if(at>=end_ || end<=begin_) {
                slices_.emplace_hint(at>=end_ ? slices_.end() : slices_.begin(),
                                     at,Slice{end,end-at,0,std::move(source)});
                update_bounds();
                return;
            }
            auto it=at==begin_ ? slices_.begin() : slices_.find(at);
            if(it!=slices_.end() && it->second.end==end) {
                it->second=Slice{end,end-at,0,std::move(source)};
                return;
            }
        } else if(at<=begin_ && end>=end_) {
            // Complete CPU overwrite: no boundary split, tree lookup or
            // device read is necessary, even for an unready receipt.
            slices_.clear();
            update_bounds();
            return;
        }
        if(!source && (!intersects(at,end) || prefix(at,end)==end-at))return;
        std::map<std::uint32_t,Slice> replacement;
        if(source)replacement.emplace(at,Slice{end,end-at,0,std::move(source)});
        const auto last=split(end),first=split(at);
        slices_.erase(first,last);
        slices_.merge(replacement);
        update_bounds();
    }
    struct Gap {std::uint32_t offset,bytes;};
    struct CpuGaps {
        std::vector<Gap> spans;
        std::vector<std::uint8_t> frozen;
    };

    // No plan means plain memmove. Otherwise only the gaps between copied
    // projections have live CPU bytes. Freeze those gaps before notifying
    // observers: an observer can materialize a destination slice in place.
    std::optional<CpuGaps> copy_range(std::uint32_t to,std::uint32_t from,std::uint32_t bytes,
                                      const std::uint8_t *freeze_source) {
        if(to==from)return CpuGaps{};
        Map copied;
        CpuGaps gaps;
        auto cursor=from;
        visit(from,from+bytes,[&](auto lo,auto end,const auto &source,auto extent,auto offset) {
            if(lo>cursor)gaps.spans.push_back({cursor-from,lo-cursor});
            copied.emplace_hint(copied.end(),to+(lo-from),Slice{to+(end-from),extent,offset,source});
            cursor=end;
        });
        if(copied.empty()) {
            replace(to,to+bytes);
            return {};
        }
        if(cursor<from+bytes)gaps.spans.push_back({cursor-from,from+bytes-cursor});
        if(freeze_source && !gaps.spans.empty()) {
            // A read in the observer may write newly projected pixels over
            // the CPU source of an overlapping move. Stage only live CPU
            // bytes, before publishing any change to the projection map.
            std::size_t size=0;
            for(const auto &gap:gaps.spans)size+=gap.bytes;
            gaps.frozen.reserve(size);
            for(const auto &[offset,length]:gaps.spans) {
                const auto *p=freeze_source+offset;
                gaps.frozen.insert(gaps.frozen.end(),p,p+length);
            }
        } else if(to>from)std::reverse(gaps.spans.begin(),gaps.spans.end());
        replace(to,to+bytes);
        slices_.merge(copied);
        update_bounds();
        return gaps;
    }
    void observe(std::uint32_t at,std::uint32_t end,std::uint8_t *ram) {
        if(!intersects(at,end))return;
        // The whole surviving slice is backed by the one receipt the load
        // already needs. Never join a disjoint writer to retire its neighbour.
        for(auto it=first_overlap(at);it!=slices_.end() && it->first<end;) {
            const auto &part=it->second;
            part.source->copy(part.extent,part.offset,{ram+it->first,part.end-it->first});
            it=slices_.erase(it);
            update_bounds();
        }
    }
};
}
