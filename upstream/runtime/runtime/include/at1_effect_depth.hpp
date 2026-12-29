#pragma once
#include "at1_screen_source.hpp"
#include <algorithm>
#include "ps2/visual_order.hpp"
#include <mutex>
#include <stdexcept>

namespace ps2::screen_source {
// Source face numbers never change. The renderer selects their draw order
// once for this mesh, including the retail prepend rule for equal depths.
class DepthMesh {
public:
    static constexpr unsigned points=81,faces=156,buckets=1024;
    struct Point {
        std::uint32_t x,y,z,rgba;
        Vertex vertex() const noexcept {return {x,y,z,rgba};}
    };
    using Vertices=std::array<Point,points>;
    struct Face {TriangleRun::Indices points;std::uint16_t bucket;};
    using Faces=std::array<Face,faces>;
    DepthMesh(Vertices vertices,Faces topology)
        :vertices_(std::move(vertices)),topology_(std::move(topology)) {
        for(const auto &face:topology_) {
            if(face.bucket>=buckets || std::ranges::any_of(face.points,[](auto i){return i>=points;}))
                throw std::invalid_argument("invalid depth mesh face");
        }
    }
    const auto &vertices() const noexcept {return vertices_;}
    const auto &topology() const noexcept {return topology_;}
    const auto &draw_order() const {
        std::call_once(sorted_,[&] {
            static_assert(faces<=256);
            std::array<std::uint32_t,faces> links;
            unsigned next=0;
            visual_state::prepend_order<buckets>(links,[&](auto i){return topology_[i].bucket;},
                [&](auto i){order_[next++]=static_cast<std::uint8_t>(i);});
        });
        return order_;
    }
private:
    Vertices vertices_;
    Faces topology_;
    mutable std::once_flag sorted_;
    mutable std::array<std::uint8_t,faces> order_{};
};
}
