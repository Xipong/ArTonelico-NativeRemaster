#pragma once

#include "at1_resource_identity.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string_view>

namespace at1::battle_materials {
enum class Atlas : unsigned { names, headings, commands };
struct Sheet {
    std::string_view path;
    unsigned psm, width_bits, height_bits;
};
inline constexpr std::array sheets{
    Sheet{"res/TIM/battle/AT_BATTLE.tm2", 0x13, 8, 7},
    Sheet{"res/TIM/battle/AT_BATTLE2.tm2", 0x13, 7, 7},
    Sheet{"res/TIM/battle/AT_RING_MOJI.tm2", 0x14, 7, 8},
};
inline constexpr std::string_view container = "fpack/battle.fp";

struct Slot { Atlas atlas; unsigned x, y, width, height; };
inline constexpr unsigned commands = 0, names = 10, headings = 18, stats = 19;
// Original 20-byte sprite records at 49de30, 49d970, 49e118, 49da10, and 49da24.
inline constexpr std::array<Slot, 21> slots = [] {
    std::array<Slot, 21> out{};
    for (unsigned i = 0; i < 10; ++i)
        out[commands+i] = {Atlas::commands, 0, 23*i, 91, 23};
    for (unsigned i = 0; i < 8; ++i)
        out[names+i] = {Atlas::names, 54+64*(i/3), 22+18*(i%3), 64, 18};
    out[headings] = {Atlas::headings, 38, 63, 83, 40};
    out[stats] = {Atlas::names, 192, 85, 26, 14};
    out[stats+1] = {Atlas::names, 218, 85, 28, 14};
    return out;
}();

inline bool owns(unsigned slot, const resources::SourceAsset &asset) {
    if (slot >= slots.size() || asset.container != container || asset.asset_id.empty()) return false;
    const auto path = sheets[unsigned(slots[slot].atlas)].path;
    return asset.original_name.size() == path.size()+4 && asset.original_name.starts_with(path) &&
           asset.original_name.ends_with(".lzr");
}

// Cold-boot resources are immutable. Only the source/EE owner consults this
// receipt; a submitted caption retains its selected asset across later remounts.
inline std::atomic_bool battle_resource_served{false};
inline ps2::PublishedLease<resources::SourceCatalog> sources;

// The EE owner admits the three authored sheets once per immutable catalog.
// A caption still owns its selected asset, but does not reacquire the publication
// or search the package inventory merely because another sprite is drawn.
class SourceBindings {
    using Channel=ps2::PublishedLease<resources::SourceCatalog>;
    const Channel &source_;
    Channel::Observer observed_;
    std::array<std::shared_ptr<const resources::SourceAsset>,sheets.size()> selected_{};
public:
    struct Work {
        std::uint64_t requests{},publications{},catalog_scans{},asset_checks{},reused{};
    };
private:
    Work work_;

    void bind() {
        selected_={};
        const auto &catalog=observed_.value();
        if(!catalog)return;
        ++work_.catalog_scans;
        // All slots on one sheet have the same source identity. Preserve the
        // original first matching record policy for caller-supplied catalogs.
        constexpr std::array representatives{names,headings,commands};
        unsigned remaining=selected_.size();
        for(const auto &asset:catalog->assets) {
            for(unsigned i=0;i<selected_.size();++i) {
                if(selected_[i])continue;
                ++work_.asset_checks;
                if(owns(representatives[i],asset)) {
                    selected_[i]={catalog,&asset};
                    --remaining;
                }
            }
            if(!remaining)break;
        }
    }
public:
    // The channel outlives this single-EE-owner binding. It is never moved to
    // another owner; retained caption leases may outlive either one.
    explicit SourceBindings(const Channel &source) :source_(source) {}
    SourceBindings(const SourceBindings &)=delete;
    SourceBindings &operator=(const SourceBindings &)=delete;
    const Work &work() const noexcept {return work_;}

    std::shared_ptr<const resources::SourceAsset> original(unsigned slot,bool served) {
        ++work_.requests;
        if(!served) {
            selected_={};observed_.reset();
            return {};
        }
        if(slot>=slots.size())return {};
        const auto *previous=observed_.value().get();
        if(source_.refresh(observed_)) {
            ++work_.publications;
            if(previous!=observed_.value().get())bind();
        } else ++work_.reused;
        return selected_[unsigned(slots[slot].atlas)];
    }
};

inline SourceBindings &source_bindings() {
    static SourceBindings value(sources);
    return value;
}
inline std::shared_ptr<const resources::SourceAsset> original(unsigned slot) {
    return source_bindings().original(slot,battle_resource_served.load());
}
}
