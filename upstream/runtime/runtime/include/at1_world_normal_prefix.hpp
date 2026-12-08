#pragma once

#include <array>
#include <atomic>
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
    using Weight=std::array<float,4>;
    struct WeightView {
        virtual ~WeightView()=default;
        virtual std::size_t size() const noexcept=0;
        virtual Weight weight(std::size_t i) const=0;
        virtual bool ready() const noexcept {return true;}
        virtual bool identical(const WeightView &) const noexcept=0;
    };
private:
    using Rows=std::vector<WorldNormalPrefix>;
    struct Group {
        std::size_t count{};
        std::vector<Weight> owned;
        std::shared_ptr<const WeightView> view;
        Weight weight(std::size_t i) const {return view ? view->weight(i) : owned[i];}
    };
    std::vector<Group> groups_;
    std::unique_ptr<std::atomic<const Rows*>[]> rows_;
    bool sealed_{};
    bool explicit_{};
    static_assert(std::atomic<const Rows*>::is_always_lock_free);

    static void advance(WorldNormalPrefix &prefix,const Weight &w) noexcept {
        const float remain=1.f-(((w[0]+w[1])+w[2])+w[3]);
        prefix.residual*=remain;
        for(unsigned j=0;j<4;++j) {
            const volatile float product=prefix.blend[j]*remain;
            prefix.blend[j]=product+w[j];
        }
    }
public:
    WorldNormalPrefixPlan()=default;
    WorldNormalPrefixPlan(const WorldNormalPrefixPlan&)=delete;
    WorldNormalPrefixPlan &operator=(const WorldNormalPrefixPlan&)=delete;
    ~WorldNormalPrefixPlan() {
        if(rows_)for(std::size_t i=0;i<groups_.size();++i)delete rows_[i].load(std::memory_order_relaxed);
    }
    template<class Generate> std::size_t append(unsigned count,Generate generate) {
        if(sealed_ || !count)throw std::logic_error("Invalid HiP normal prefix group");
        Group group;group.count=count;group.owned.reserve(count);
        for(unsigned i=0;i<count;++i)group.owned.push_back(generate(i));
        groups_.push_back(std::move(group));
        return groups_.size()-1;
    }
    std::size_t append_view(std::shared_ptr<const WeightView> view) {
        if(sealed_ || !view || !view->size())throw std::logic_error("Invalid HiP normal prefix view");
        groups_.push_back({view->size(),{},std::move(view)});
        return groups_.size()-1;
    }
    void seal() {
        if(sealed_)throw std::logic_error("HiP normal prefix plan is already sealed");
        rows_=std::make_unique<std::atomic<const Rows*>[]>(groups_.size());
        for(std::size_t i=0;i<groups_.size();++i)rows_[i].store(nullptr,std::memory_order_relaxed);
        sealed_=true;
    }
    std::size_t group_size(std::size_t group) const noexcept {
        return group<groups_.size() ? groups_[group].count : 0;
    }
    bool same_group(const WorldNormalPrefixPlan &other,std::size_t group) const {
        const auto count=group_size(group);
        if(explicit_ || other.explicit_ || !count || count!=other.group_size(group))return false;
        const auto &a=groups_[group],&b=other.groups_[group];
        if(a.view && b.view && a.view->identical(*b.view))return true;
        if(!a.view && !b.view)return !std::memcmp(a.owned.data(),b.owned.data(),count*sizeof(Weight));
        // A producer compares only already available values. It cannot
        // force sorting merely to prove a previous revision is reusable.
        if((a.view && !a.view->ready()) || (b.view && !b.view->ready()))return false;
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
        const auto ready=[&](std::size_t i){return rows_[i].load(std::memory_order_acquire);};
        if(const auto *cached=ready(group))return std::span(*cached).first(group_size(group));
        auto first=group;
        const Rows *previous=nullptr;
        while(first && !(previous=ready(first-1)))--first;
        for(auto g=first;g<=group;++g) {
            if(const auto *cached=ready(g)) {previous=cached;continue;}
            before_build(g);
            auto candidate=std::make_unique<Rows>();
            candidate->reserve(group_size(g)+1);
            auto prefix=previous ? previous->back() : WorldNormalPrefix{};
            for(std::size_t i=0;i<group_size(g);++i) {
                candidate->push_back(prefix);
                advance(prefix,groups_[g].weight(i));
            }
            candidate->push_back(prefix);
            const Rows *expected=nullptr;
            if(rows_[g].compare_exchange_strong(expected,candidate.get(),std::memory_order_acq_rel,std::memory_order_acquire))
                previous=candidate.release();
            else previous=expected;
        }
        return std::span(*previous).first(group_size(group));
    }
    std::span<const WorldNormalPrefix> resolve(std::size_t group) const {
        return resolve(group,[](std::size_t){});
    }
    static std::shared_ptr<const WorldNormalPrefixPlan> explicit_rows(Rows rows) {
        if(rows.empty())throw std::logic_error("Empty explicit normal prefix group");
        auto plan=std::make_shared<WorldNormalPrefixPlan>();
        plan->groups_.push_back({rows.size(),{}, {}});
        plan->explicit_=true;
        plan->seal();
        plan->rows_[0].store(new Rows(std::move(rows)),std::memory_order_release);
        return plan;
    }
};

} // namespace ps2::scene_source
