#pragma once

#include "at1_world_vertex_view.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <memory>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace ps2::scene_source {

struct WorldNormalPrefix {
    float residual{1.f};
    std::array<float,4> blend{};
    bool identity() const noexcept {return residual==1.f && blend==std::array<float,4>{};}
};

// The full source stream includes carry vertices and incomplete raster tails.
// A view supplies its original weights without an extra per-vertex copy.
// Readers may independently build the same group; no reader owns a lock.
class WorldNormalPrefixPlan {
public:
    using Weight=WorldVertexView::Weight;
private:
    struct Group {
        std::size_t count;
        std::shared_ptr<const WorldVertexView> view;
        Weight uniform{};
        Weight weight(std::size_t i) const {return view ? view->weight(i) : uniform;}
    };
    using Rows=DeferredResult<WorldNormalPrefix[]>;
    std::vector<Group> groups_;
    std::unique_ptr<Rows[]> rows_;
    bool sealed_{};
    bool explicit_{};

    static void advance(WorldNormalPrefix &prefix,const Weight &w) noexcept {
        const float remain=1.f-(((w[0]+w[1])+w[2])+w[3]);
        prefix.residual*=remain;
        for(unsigned j=0;j<4;++j) {
            const volatile float product=prefix.blend[j]*remain;
            prefix.blend[j]=product+w[j];
        }
    }
public:
    void append_view(std::shared_ptr<const WorldVertexView> view) {
        if(sealed_ || !view || !view->size())throw std::logic_error("Invalid HiP normal prefix view");
        // A constant group owns its four words, so retaining a normal prefix
        // cannot pin an obsolete vertex order or geometry table.
        if(const auto *uniform=view->uniform_weights())groups_.push_back({view->size(),{},*uniform});
        else groups_.push_back({view->size(),std::move(view)});
    }
    void seal() {
        if(sealed_)throw std::logic_error("HiP normal prefix plan is already sealed");
        rows_=std::make_unique<Rows[]>(groups_.size());
        sealed_=true;
    }
    std::size_t group_size(std::size_t group) const noexcept {
        return group<groups_.size() ? groups_[group].count : 0;
    }
    bool same_group(const WorldNormalPrefixPlan &other,std::size_t group) const {
        const auto count=group_size(group);
        if(explicit_ || other.explicit_ || !count || count!=other.group_size(group))return false;
        const auto &a=groups_[group],&b=other.groups_[group];
        const auto &av=a.view,&bv=b.view;
        if(!av && !bv)return !std::memcmp(&a.uniform,&b.uniform,sizeof(Weight));
        if(av && bv && av->identical(*bv))return true;
        // A producer compares only already available values. It cannot
        // force sorting merely to prove a previous revision is reusable.
        if((av && !av->ready()) || (bv && !bv->ready()))return false;
        // A dirty descriptor may change positions without changing weights.
        // Retain downstream prefix ownership in that case, as before.
        for(std::size_t i=0;i<count;++i) {
            const auto x=a.weight(i),y=b.weight(i);
            if(std::memcmp(x.data(),y.data(),sizeof(Weight)))return false;
        }
        return true;
    }
    template<class BeforeBuild> std::span<const WorldNormalPrefix> resolve(std::size_t group,BeforeBuild before_build) const {
        if(!sealed_ || group>=groups_.size())throw std::logic_error("Invalid HiP normal prefix reader");
        if(const auto *cached=rows_[group].ready())return {cached,groups_[group].count};
        auto first=group;
        const WorldNormalPrefix *previous=nullptr;
        while(first && !(previous=rows_[first-1].ready()))--first;
        for(auto g=first;g<=group;++g) {
            previous=rows_[g].acquire([&] {
                before_build(g);
                const auto &source=groups_[g];
                auto rows=std::make_unique_for_overwrite<WorldNormalPrefix[]>(source.count+1);
                auto prefix=previous ? previous[groups_[g-1].count] : WorldNormalPrefix{};
                for(std::size_t i=0;i<source.count;++i) {
                    rows[i]=prefix;
                    advance(prefix,source.weight(i));
                }
                rows[source.count]=prefix;
                return rows;
            });
        }
        return {previous,groups_[group].count};
    }
    std::span<const WorldNormalPrefix> resolve(std::size_t group) const {
        return resolve(group,[](std::size_t){});
    }
    static std::shared_ptr<const WorldNormalPrefixPlan> explicit_rows(const std::vector<WorldNormalPrefix> &rows) {
        if(rows.empty())throw std::logic_error("Empty explicit normal prefix group");
        auto plan=std::make_shared<WorldNormalPrefixPlan>();
        plan->groups_.push_back({rows.size(),{}});
        plan->explicit_=true;
        plan->seal();
        plan->rows_[0].acquire([&] {
            auto values=std::make_unique<WorldNormalPrefix[]>(rows.size());
            std::ranges::copy(rows,values.get());
            return values;
        });
        return plan;
    }
};

} // namespace ps2::scene_source
