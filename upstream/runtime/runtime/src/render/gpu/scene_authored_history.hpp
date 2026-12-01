#pragma once

#include "at1/effect_author.hpp"
#include <utility>

namespace ps2::renderer::gpu::hw {

// Ordered provenance, not a replay ticket. A surface clear, feedback write
// or unrepresented operation prevents this suffix from proving full coverage.
// Kept on the actual target, not in the transient submit command tape.
class SceneAuthoredHistory {
public:
    static constexpr std::size_t limit=8, budget=2u<<20;
    using Group=::at1::effect_author::Group;
    struct Batch {
        std::shared_ptr<const Group> group;
        std::size_t bytes{};
    };
    struct SealedSuffix {
        std::uint64_t picture{},bank{},layout{};
        std::uint64_t first_submit{},last_submit{};
        std::array<Batch,limit> suffix;
        std::size_t count{};
    };

    static Batch retain(const Group &g) {
        namespace author=::at1::effect_author;
        if (g.surfaces.size()!=1 || g.passes.empty() || g.passes.size()>127 || g.images.size()>64) return {};
        std::size_t bytes=sizeof(Group)+sizeof(author::Surface)+
            g.passes.size()*sizeof(author::Pass)+g.images.size()*sizeof(author::Image);
        const auto add=[&](std::size_t count,std::size_t element) {
            if (count>(budget-bytes)/element) return false;
            bytes+=count*element;
            return true;
        };
        for (const auto &image:g.images) {
            if (const auto *rgb=std::get_if<author::Image::Rgba>(&image.pixels)) {
                if (!*rgb || !add((*rgb)->pixels.size(),sizeof(::at1::hse_source::Pixel))) return {};
            } else {
                const auto &tim=std::get<author::Image::Indexed>(image.pixels);
                if (!tim || !add(256,sizeof(std::uint16_t)) || !add(tim->indices.size(),1)) return {};
            }
        }
        for (const auto &pass:g.passes) {
            if (const auto *mesh=std::get_if<author::MeshDraw>(&pass)) {
                if (mesh->target || !mesh->geometry ||
                    !add(mesh->geometry->vertices.size(),sizeof(author::MeshVertex)) ||
                    !add(mesh->geometry->indices.size(),sizeof(std::uint32_t))) return {};
            } else {
                const auto *quad=std::get_if<author::ImageQuad>(&pass);
                if (!quad || quad->target) return {};
            }
        }
        return {std::make_shared<const Group>(g),bytes};
    }

    void barrier() noexcept {
        history_={};
        bytes_=0;
        refused_=false;
    }

    void append(const Batch &batch,std::uint64_t submit,std::uint64_t layout) noexcept {
        if (!batch.group || !submit || !layout) { barrier(); return; }
        if (history_.layout!=layout) { barrier(); history_.layout=layout; }
        if (refused_) return;
        if (history_.count==limit || batch.bytes>budget-bytes_ ||
            (history_.last_submit && submit<history_.last_submit)) {
            barrier();
            history_.layout=layout;
            refused_=true;
            return;
        }
        if (!history_.count) history_.first_submit=submit;
        history_.last_submit=submit;
        history_.suffix[history_.count++]=batch;
        bytes_+=batch.bytes;
    }

    [[nodiscard]] SealedSuffix take(std::uint64_t picture,std::uint64_t bank,std::uint64_t layout) noexcept {
        if (!picture || !bank || !layout) { barrier(); return {}; }
        if (history_.layout!=layout) barrier();
        history_.layout=layout;
        history_.picture=picture;
        history_.bank=bank;
        auto snapshot=std::move(history_);
        barrier();
        return snapshot;
    }

private:
    SealedSuffix history_{};
    std::size_t bytes_{};
    bool refused_{};
};

} // namespace ps2::renderer::gpu::hw
