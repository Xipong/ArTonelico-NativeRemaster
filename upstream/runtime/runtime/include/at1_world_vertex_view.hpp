#pragma once

#include <array>
#include "at1_deferred_order.hpp"
#include <cassert>
#include <cstdint>

namespace ps2::scene_source {

using Vector = std::array<float,4>;
struct WorldVertex {
    Vector local{};
    std::array<float,2> uv{}; // texels for fixed UV, normalized ST otherwise
    std::uint32_t rgba{};
    float fog{255.f};
    float q{1.f};
    float uv_w{};
    Vector normal{};
    Vector extra{};
    bool operator==(const WorldVertex &) const = default;
};

// A HiP group owns a window into an immutable source table, not a second
// vector of WorldVertex. Ordered geometry and authored appearance may have
// different index streams. Fan continuation inserts the original center.
// Source tables and index streams are frozen by the source importer; all
// indices in an order are into its table. No guest memory is read here.
class WorldVertexView {
public:
    using Weight=std::array<float,4>;
    using Table=std::vector<WorldVertex>;
    using Order=std::vector<std::uint32_t>;
private:
    const std::shared_ptr<const Table> table_;
    const std::shared_ptr<const Order> position_,appearance_;
    const std::shared_ptr<const DeferredIndexOrder> deferred_;
    const std::shared_ptr<const Weight> uniform_weights_;
    const std::size_t first_,count_;
    const bool carry_,validated_;

    std::size_t slot(std::size_t i) const noexcept {
        assert(i<count_);
        return carry_ && !i ? 0 : first_+i-std::size_t(carry_);
    }
    const WorldVertex &source(const std::shared_ptr<const Order> &order,std::size_t at) const noexcept {
        const auto index=order ? (*order)[at] : at;
        assert(index<table_->size());
        return (*table_)[index];
    }
    const WorldVertex &position(std::size_t at) const {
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
                    std::shared_ptr<const Weight> uniform_weights={})
        :table_(std::move(table)),position_(std::move(position)),appearance_(std::move(appearance)),
         deferred_(std::move(deferred)),uniform_weights_(std::move(uniform_weights)),
         first_(first),count_(count),carry_(carry),validated_(validated) {
        const auto extent=deferred_ ? deferred_->size() : position_ ? position_->size() : table_ ? table_->size() : 0;
        if((position_ && deferred_) || !table_ || !count_ || (carry_ && (!first_ || count_<2)) || first_>extent ||
           count_-std::size_t(carry_)>extent-first_ ||
           (appearance_ && appearance_->size()!=extent))
            throw std::logic_error("Invalid HiP vertex window");
    }
    std::size_t size() const noexcept {return count_;}
    bool validated() const noexcept {return validated_;}
    bool deferred_order() const noexcept {return bool(deferred_);}
    bool ready() const noexcept {return !deferred_ || deferred_->ready();}
    WorldVertex vertex(std::size_t i) const {
        const auto at=slot(i);
        auto value=position(at);
        if(appearance_) {
            const auto &look=source(appearance_,at);
            value.uv=look.uv;value.q=look.q;value.uv_w=look.uv_w;value.extra=look.extra;
        }
        return value;
    }
    Weight weight(std::size_t i) const {
        assert(i<count_);
        if(uniform_weights_)return *uniform_weights_;
        const auto at=slot(i);
        const auto &p=position(at);
        const auto &a=appearance_ ? source(appearance_,at) : p;
        return {p.local[3],p.normal[3],a.q,a.uv_w};
    }
    bool identical(const WorldVertexView &other) const noexcept {
        return table_==other.table_ && position_==other.position_ && appearance_==other.appearance_ &&
            deferred_==other.deferred_ && first_==other.first_ && count_==other.count_ && carry_==other.carry_;
    }
    const Weight *uniform_weights() const noexcept {return uniform_weights_.get();}
};

} // namespace ps2::scene_source
