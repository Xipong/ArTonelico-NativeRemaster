#pragma once

#include "at1_world_normal_prefix.hpp"
#include "at1_deferred_order.hpp"
#include <cassert>
#include <cstdint>

namespace ps2::scene_source {

// A HiP group owns a window into an immutable source table, not a second
// vector of WorldVertex. Ordered geometry and authored appearance may have
// different index streams. Fan continuation inserts the original center.
// Source tables and index streams are frozen by the source importer; all
// indices in an order are into its table. No guest memory is read here.
template<class Vertex> class WorldVertexView final : public WorldNormalPrefixPlan::WeightView {
public:
    using Table=std::vector<Vertex>;
    using Order=std::vector<std::uint32_t>;
private:
    const std::shared_ptr<const Table> table_;
    const std::shared_ptr<const Order> position_,appearance_;
    const std::shared_ptr<const DeferredIndexOrder> deferred_;
    const std::shared_ptr<const WorldNormalPrefixPlan::Weight> uniform_weights_;
    const std::size_t first_,count_;
    const bool carry_,validated_;

    std::size_t slot(std::size_t i) const noexcept {
        assert(i<count_);
        return carry_ && !i ? 0 : first_+i-std::size_t(carry_);
    }
    const Vertex &source(const std::shared_ptr<const Order> &order,std::size_t at) const noexcept {
        const auto index=order ? (*order)[at] : at;
        assert(index<table_->size());
        return (*table_)[index];
    }
    const Vertex &position(std::size_t at) const {
        if(!deferred_)return source(position_,at);
        const auto index=deferred_->indices()[at];
        assert(index<table_->size());
        return (*table_)[index];
    }
public:
    WorldVertexView(std::shared_ptr<const Table> table,bool validated,std::size_t first,
                    std::size_t count,bool carry=false,std::shared_ptr<const Order> position={},
                    std::shared_ptr<const Order> appearance={},
                    std::shared_ptr<const DeferredIndexOrder> deferred={},
                    std::shared_ptr<const WorldNormalPrefixPlan::Weight> uniform_weights={})
        :table_(std::move(table)),position_(std::move(position)),appearance_(std::move(appearance)),
         deferred_(std::move(deferred)),uniform_weights_(std::move(uniform_weights)),
         first_(first),count_(count),carry_(carry),validated_(validated) {
        const auto extent=deferred_ ? deferred_->size() : position_ ? position_->size() : table_ ? table_->size() : 0;
        if((position_ && deferred_) || !table_ || !count_ || (carry_ && (!first_ || count_<2)) || first_>extent ||
           count_-std::size_t(carry_)>extent-first_ ||
           (appearance_ && appearance_->size()!=extent))
            throw std::logic_error("Invalid HiP vertex window");
    }
    std::size_t size() const noexcept override {return count_;}
    bool validated() const noexcept {return validated_;}
    bool deferred_order() const noexcept {return bool(deferred_);}
    bool ready() const noexcept override {return !deferred_ || deferred_->ready();}
    Vertex vertex(std::size_t i) const {
        const auto at=slot(i);
        auto value=position(at);
        if(appearance_) {
            const auto &look=source(appearance_,at);
            value.uv=look.uv;value.q=look.q;value.uv_w=look.uv_w;value.extra=look.extra;
        }
        return value;
    }
    WorldNormalPrefixPlan::Weight weight(std::size_t i) const override {
        assert(i<count_);
        if(uniform_weights_)return *uniform_weights_;
        const auto at=slot(i);
        const auto &p=position(at);
        const auto &a=appearance_ ? source(appearance_,at) : p;
        return {p.local[3],p.normal[3],a.q,a.uv_w};
    }
    bool identical(const WeightView &other) const noexcept override {
        const auto *v=dynamic_cast<const WorldVertexView *>(&other);
        return v && table_==v->table_ && position_==v->position_ && appearance_==v->appearance_ && deferred_==v->deferred_ &&
            first_==v->first_ && count_==v->count_ && carry_==v->carry_;
    }
    const WorldNormalPrefixPlan::Weight *uniform_weights() const noexcept override {return uniform_weights_.get();}
};

} // namespace ps2::scene_source
