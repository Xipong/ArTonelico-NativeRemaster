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

// The authored stream includes carry vertices and incomplete raster tails.
// Publication records only their weights. A consumer resolves the ordered
// recurrence from the nearest completed group, without waiting for another
// consumer that might be paused while building exactly the same group.
class WorldNormalPrefixPlan {
public:
    using Weight=std::array<float,4>;
private:
    using Rows=std::vector<WorldNormalPrefix>;
    std::vector<Weight> weights_;
    std::vector<std::size_t> ends_;
    std::unique_ptr<std::atomic<const Rows*>[]> rows_;
    bool sealed_{};
    bool explicit_{};

    std::size_t begin(std::size_t group) const noexcept {return group ? ends_[group-1] : 0;}
    static void advance(WorldNormalPrefix &prefix,const Weight &w) noexcept {
        const float remain=1.f-(((w[0]+w[1])+w[2])+w[3]);
        prefix.residual*=remain;
        for(unsigned j=0;j<4;++j) {
            // Preserve the retail multiply/add boundaries even in a TU
            // compiled with FP contraction enabled.
            const volatile float product=prefix.blend[j]*remain;
            prefix.blend[j]=product+w[j];
        }
    }
public:
    WorldNormalPrefixPlan()=default;
    WorldNormalPrefixPlan(const WorldNormalPrefixPlan&)=delete;
    WorldNormalPrefixPlan &operator=(const WorldNormalPrefixPlan&)=delete;
    ~WorldNormalPrefixPlan() {
        if(rows_)for(std::size_t i=0;i<ends_.size();++i)delete rows_[i].load(std::memory_order_relaxed);
    }
    template<class Generate> std::size_t append(unsigned count,Generate generate) {
        if(sealed_ || !count)throw std::logic_error("Invalid HiP normal prefix group");
        for(unsigned i=0;i<count;++i)weights_.push_back(generate(i));
        const auto group=ends_.size();
        ends_.push_back(weights_.size());
        return group;
    }
    void seal() {
        if(sealed_)throw std::logic_error("HiP normal prefix plan is already sealed");
        rows_=std::make_unique<std::atomic<const Rows*>[]>(ends_.size());
        for(std::size_t i=0;i<ends_.size();++i)rows_[i].store(nullptr,std::memory_order_relaxed);
        sealed_=true;
    }
    std::size_t group_size(std::size_t group) const noexcept {
        return group<ends_.size() ? ends_[group]-begin(group) : 0;
    }
    // Call while constructing a replacement; never inspect a lazy result
    // on EE just to decide whether an existing geometry lease can be reused.
    bool same_group(const WorldNormalPrefixPlan &other,std::size_t group) const noexcept {
        const auto count=group_size(group);
        return !explicit_ && !other.explicit_ && count && count==other.group_size(group) &&
            !std::memcmp(weights_.data()+begin(group),other.weights_.data()+other.begin(group),count*sizeof(Weight));
    }
    template<class BeforeBuild> std::span<const WorldNormalPrefix> resolve(std::size_t group,BeforeBuild before_build) const {
        if(!sealed_ || group>=ends_.size())throw std::logic_error("Invalid HiP normal prefix reader");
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
            for(auto i=begin(g);i<ends_[g];++i) {
                candidate->push_back(prefix);
                advance(prefix,weights_[i]);
            }
            candidate->push_back(prefix); // terminal state for the next group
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
    // Explicit authored coefficient fixtures use the same immutable consumer
    // contract; no weight stream is inferred from arbitrary prefix values.
    static std::shared_ptr<const WorldNormalPrefixPlan> explicit_rows(Rows rows) {
        if(rows.empty())throw std::logic_error("Empty explicit normal prefix group");
        auto plan=std::make_shared<WorldNormalPrefixPlan>();
        plan->ends_.push_back(rows.size());
        plan->explicit_=true;
        plan->seal();
        plan->rows_[0].store(new Rows(std::move(rows)),std::memory_order_release);
        return plan;
    }
};

} // namespace ps2::scene_source
