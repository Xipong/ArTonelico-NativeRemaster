#pragma once
#include <algorithm>
#include <concepts>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <ranges>
#include <type_traits>
namespace at1::source_ui {
// Read-only retail RAM adapter, not a general span validator or native UI API.
// Preserves the original nonzero/32 MiB domain and failed-read sentinels.
class SourceRamView {
    using Observe = void (*)(std::uint32_t,std::size_t);
    std::span<const std::uint8_t> bytes_;
    Observe observe_{};
    void observe(std::size_t at,std::size_t size) const {
        if(observe_)observe_(static_cast<std::uint32_t>(at),size);
    }
    template<unsigned Width,class T>
    bool read_le(std::uint64_t address,T &value) const {
        if(!range(address,Width))return false;
        observe(address,Width);
        value=0;
        for(unsigned i=0;i<Width;++i)value|=T(bytes_[address+i])<<(8*i);
        return true;
    }
public:
    SourceRamView(std::span<const std::uint8_t> bytes) noexcept:bytes_(bytes){}
    template<class Bytes> requires std::ranges::contiguous_range<Bytes> &&
        std::ranges::sized_range<Bytes> &&
        std::is_same_v<std::ranges::range_value_t<Bytes>,std::uint8_t>
    SourceRamView(Bytes &bytes) noexcept:bytes_(bytes){}
    template<class Byte> requires std::is_same_v<Byte,std::uint8_t>
    SourceRamView(std::span<Byte> bytes) noexcept:bytes_(bytes){}
    SourceRamView(const std::uint8_t *bytes,std::size_t size,Observe observer=nullptr) noexcept:
        bytes_(bytes,size),observe_(observer){}
    std::size_t size() const noexcept {return bytes_.size();}
    const void *identity() const noexcept {return bytes_.data();}
    std::uint8_t operator[](std::size_t at) const {
        observe(at,1);
        return bytes_[at];
    }
    bool range(std::uint64_t address,unsigned size) const noexcept {
        const auto limit = std::min<std::size_t>(bytes_.size(), 32u * 1024u * 1024u);
        return address != 0 && address <= limit && size <= limit - address;
    }
    std::span<const std::uint8_t> read(std::uint32_t address,unsigned size) const {
        if(!range(address,size))return {};
        observe(address,size);
        return bytes_.subspan(address,size);
    }
    bool read_u16(std::uint64_t address,unsigned &value) const {
        return read_le<2>(address,value);
    }
    bool read_u32(std::uint64_t address,std::uint32_t &value) const {
        return read_le<4>(address,value);
    }
    unsigned u16(std::uint64_t address) const {
        unsigned value=0xffffu;read_u16(address,value);return value;
    }
    std::uint32_t u32(std::uint64_t address) const {
        std::uint32_t value=0xffffffffu;read_u32(address,value);return value;
    }
    int s16(std::uint64_t address) const {return static_cast<std::int16_t>(u16(address));}
    int s32(std::uint64_t address) const {return static_cast<std::int32_t>(u32(address));}
    bool eq16(std::uint64_t address,unsigned expected) const {
        unsigned value;return read_u16(address,value)&&value==expected;
    }
    bool eq32(std::uint64_t address,std::uint32_t expected) const {
        std::uint32_t value;return read_u32(address,value)&&value==expected;
    }
};

// Focus setters authenticate through the same read view as the draw. The
// guest owner publishes the exact halfword write to its RAM revision tracker.
class WritableSourceRamView : public SourceRamView {
    using Store = void(std::uint32_t, std::uint16_t);
    std::span<std::uint8_t> local_;
    Store *store_{};
public:
    template<class Bytes> requires std::constructible_from<std::span<std::uint8_t>, Bytes &>
    WritableSourceRamView(Bytes &bytes) noexcept : SourceRamView(bytes), local_(bytes) {}
    WritableSourceRamView(std::span<std::uint8_t> bytes) noexcept : SourceRamView(bytes), local_(bytes) {}
    WritableSourceRamView(std::uint8_t *bytes, std::size_t size) noexcept :
        WritableSourceRamView(std::span<std::uint8_t>{bytes, size}) {}
    WritableSourceRamView(SourceRamView bytes, Store &store) noexcept : SourceRamView(bytes), store_(store) {}

    void store_u16(std::uint32_t address, std::uint16_t value) const {
        if (!range(address, 2)) throw std::out_of_range("selector halfword outside guest RAM");
        if (store_) {
            store_(address, value);
        } else {
            local_[address] = static_cast<std::uint8_t>(value);
            local_[address + 1] = static_cast<std::uint8_t>(value >> 8);
        }
    }
};
}
