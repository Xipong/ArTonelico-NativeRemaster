#pragma once

#include "at1_native_ui.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace ps2::renderer::gpu::detail {

// The transient canvas stream grows from the front of the storage buffer.
// Pack immutable catalog rasters from the other end, in the same binding:
// direct draws and held captures still read the exact same untinted words.
class CaptionArena {
    using Raster=at1::native_ui::CaptionRaster;
    struct Slot {
        std::weak_ptr<const Raster> owner;
        std::shared_ptr<const Raster> pending;
        std::size_t extent{}; // distance in words from the buffer end; zero until uploaded
    };
    struct Use { std::size_t row; Slot *slot; };
    std::unordered_map<const Raster *,Slot> slots_;
    std::vector<Use> uses_;
    std::size_t pending_words_{},missing_words_{},occupied_{};
public:
    void record(std::size_t row,const std::shared_ptr<const Raster> &image) {
        auto &slot=slots_[image.get()];
        if(!slot.pending) {
            // A new allocation can reuse an expired catalog address.
            if(slot.owner.expired())slot={image,{},0};
            slot.pending=image;
            pending_words_+=image->blocks.size();
            if(!slot.extent)missing_words_+=image->blocks.size();
        }
        uses_.push_back({row,&slot}); // map rehash preserves slot addresses
    }
    std::size_t pending_words() const {return pending_words_;}

    // Called once at the physical submission frontier. A grow or pressure
    // from transient data invalidates the old layout BEFORE assigning any
    // offsets. Prior readers precede these writes on the same Vulkan queue.
    template<class Rows,class Write>
    void upload(std::size_t capacity,std::size_t transient,bool replaced,Rows &rows,Write write) {
        if(replaced || occupied_+missing_words_>capacity-transient) {
            for(auto &[key,slot]:slots_)slot.extent=0;
            occupied_=0;
        }
        for(const auto &[row,slot]:uses_) {
            if(!slot->extent) {
                const auto &pixels=slot->pending->blocks;
                const auto end=occupied_+pixels.size();
                write(capacity-end,pixels);
                slot->extent=occupied_=end;
            }
            rows[row][6]=std::uint32_t(capacity-slot->extent);
        }
    }
    // Logical-only turns must not mark unissued bytes resident. The Vulkan
    // upload owns its copy on physical turns; do not pin a retired catalog.
    void finish() {
        for(const auto &use:uses_)use.slot->pending.reset();
        uses_.clear();
        pending_words_=missing_words_=0;
        std::erase_if(slots_,[](const auto &entry){return !entry.second.extent || entry.second.owner.expired();});
    }
};

} // namespace ps2::renderer::gpu::detail
