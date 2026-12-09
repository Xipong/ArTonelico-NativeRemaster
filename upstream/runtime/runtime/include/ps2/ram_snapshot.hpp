#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace ps2 {

// An immutable projection of a logical device write. Reading it may wait
// for storage, but never reads or mutates EE RAM or the writer's metadata.
struct DeviceRamBytes {
    virtual ~DeviceRamBytes() = default;
    virtual bool readable() const = 0;
    virtual void copy(std::size_t extent, std::size_t offset, std::span<std::uint8_t> out) const = 0;
};

class OwnedRamSnapshot {
    struct Part {
        std::shared_ptr<const DeviceRamBytes> source;
        std::size_t extent, offset, destination, bytes;
    };
    std::vector<Part> parts_;
    std::vector<std::uint8_t> bytes_;
    std::size_t length_{};
    // Before resolution bytes_ contains just the gaps between device slices.
    // Snapshotting almost a full device frame after a one-byte edit therefore
    // copies just that byte on the EE.
    void capture_cpu(std::span<const std::uint8_t> live) {
        length_=live.size();
        std::size_t n=length_;
        for(const auto &part:parts_)n-=part.bytes;
        bytes_.reserve(n);
        std::size_t at=0;
        for(const auto &part:parts_) {
            bytes_.insert(bytes_.end(),live.begin()+at,live.begin()+part.destination);
            at=part.destination+part.bytes;
        }
        bytes_.insert(bytes_.end(),live.begin()+at,live.end());
    }
    friend std::optional<OwnedRamSnapshot> snapshot_deferred_ram_region(std::uint32_t, std::size_t);
public:
    OwnedRamSnapshot() = default;
    explicit OwnedRamSnapshot(std::span<const std::uint8_t> bytes):bytes_(bytes.begin(),bytes.end()) {}
    std::vector<std::uint8_t> take() && {resolve();return std::move(bytes_);}
    OwnedRamSnapshot(OwnedRamSnapshot &&) = default;
    OwnedRamSnapshot &operator=(OwnedRamSnapshot &&) = default;

    template<class Store> auto retain_cpu(Store &store) {
        return store.capture(bytes_,[](auto,auto write){write();});
    }
    template<class Storage> void restore_cpu(const Storage &storage) {storage.restore(bytes_);}

    std::size_t retained_bytes() const noexcept {
        return bytes_.capacity()+parts_.capacity()*sizeof(Part);
    }

    bool ready() const {
        return std::all_of(parts_.begin(), parts_.end(), [](const Part &p) { return p.source->readable(); });
    }

    std::size_t size() const {return parts_.empty() ? bytes_.size() : length_;}

    void copy_to(std::span<std::uint8_t> resolved) const {
        if(resolved.size()!=size())throw std::invalid_argument("RAM snapshot destination has the wrong size");
        if(parts_.empty()) {
            std::copy(bytes_.begin(),bytes_.end(),resolved.begin());
            return;
        }
        std::size_t at=0,packed=0;
        for(const auto &p:parts_) {
            const auto gap=p.destination-at;
            if(gap)std::copy_n(bytes_.data()+packed,gap,resolved.data()+at);
            packed+=gap;
            p.source->copy(p.extent,p.offset,std::span(resolved).subspan(p.destination,p.bytes));
            at=p.destination+p.bytes;
        }
        if(at<length_)std::copy_n(bytes_.data()+packed,length_-at,resolved.data()+at);
    }

    std::span<const std::uint8_t> resolve() & {
        if(parts_.empty())return bytes_;
        std::vector<std::uint8_t> resolved(length_);
        copy_to(resolved);
        bytes_=std::move(resolved);
        parts_.clear();
        return bytes_;
    }
};

}
