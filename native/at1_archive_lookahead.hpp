#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace ps2::at1::archive_lookahead {

// A small, process-local plan learned only from actual resolved requests.
// Two different preceding roots disambiguate commonly shared packs.
// Neither a predicted read nor a cache hit on that read trains this table.
struct Root {
    std::uint32_t ordinal{},bytes{};
    explicit operator bool() const noexcept {return bytes!=0;}
    bool operator==(const Root &) const =default;
};

class History {
    struct Edge {
        Root first,second,next;
        unsigned confidence{};
    };
    static constexpr std::size_t capacity=2048;
    std::array<Edge,capacity> edges_{};
    std::uint64_t mount_{};
    Root older_,last_;
    static std::size_t slot(Root a,Root b) noexcept {
        return (std::uint64_t(a.ordinal)*0x9e3779b1u ^
                std::uint64_t(b.ordinal)*0x85ebca77u) & (capacity-1);
    }
    Root predict(Root a,Root b) const noexcept {
        if(!a || !b)return {};
        const auto &edge=edges_[slot(a,b)];
        return edge.first==a && edge.second==b && edge.confidence>=2 ? edge.next : Root{};
    }
public:
    void interrupt() noexcept {older_={};last_={};}
    std::array<Root,2> observe(std::uint64_t mount,Root current) noexcept {
        if(mount_!=mount) {
            edges_={};interrupt();mount_=mount;
        }
        if(!mount || !current) {interrupt();return {};}
        // Consecutive consumers of one packed root are not scene transitions.
        if(current!=last_) {
            if(older_ && last_) {
                auto &edge=edges_[slot(older_,last_)];
                if(edge.first!=older_ || edge.second!=last_ || edge.next!=current)
                    edge={older_,last_,current,1};
                else if(edge.confidence<2)++edge.confidence;
            }
            older_=last_;last_=current;
        }
        const auto next=predict(older_,last_);
        if(!next || next==current || next==older_)return {};
        const auto after=predict(current,next);
        return {next,after && after!=next && after!=current && after!=older_ ? after : Root{}};
    }
};

} // namespace ps2::at1::archive_lookahead
