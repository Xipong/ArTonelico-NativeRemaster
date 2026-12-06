#pragma once
#include "at1_dds.hpp"
#include <array>
#include <filesystem>
#include <memory>
#include "../at1_asset_input.hpp"

namespace at1::dds {
// Opened-file intake, independent of texture keys, cache budgets and VRAM.
// Constructor reads only the bounded header and validates the complete extent.
// The caller admits/allocates its final base payload before read_base().
class File final {
public:
    static constexpr std::size_t maximum_bytes=128u<<20;
    // delivered_bytes counts bytes returned to the consumer, including failed
    // partial reads, not physical disk traffic. It must outlive this reader.
    File(const std::filesystem::path &path,std::uint64_t &delivered_bytes,
         std::shared_ptr<asset_input::File> bank={},std::uint64_t offset=0,std::uint32_t member_size=0, std::uint32_t admitted_bank_bytes=0)
        : file_(bank ? bank : std::make_shared<asset_input::File>(path)), delivered_bytes_(delivered_bytes),
          extent_(admitted_bank_bytes ? admitted_bank_bytes : file_->extent()), cursor_(offset),
          checked_by_batch_(admitted_bank_bytes!=0) {
        const std::uint64_t length=bank ? member_size : extent_;
        detail::require(offset<=extent_ && length<=extent_-offset,"DDS member outside opened texture bank");
        detail::require(length>=128 && length<=maximum_bytes,"DDS file size outside bounded intake");
        const auto size=static_cast<std::size_t>(length);
        std::array<std::uint8_t,148> header{};
        read_exact(header.data(),128);
        const auto n=header_size(header);
        detail::require(n <= size, "DDS header outside member extent");
        if (n > 128) read_exact(header.data() + 128, n - 128);
        layout_=inspect(std::span(header).first(n),size);
    }
    File(const File &)=delete;
    File &operator=(const File &)=delete;
    const Layout &layout() const noexcept {return layout_;}
    // Single publication attempt into caller-owned final storage; no payload
    // staging/copy and no delivery of discarded mip levels. A failed read may leave
    // partial destination bytes: never publish it before this method succeeds.
    void read_base(std::span<std::uint32_t> destination) {
        static_assert(std::endian::native==std::endian::little,"native DDS words require little endian");
        detail::require(destination.size_bytes()==layout_.bytes,"DDS destination size");
        begin_base();
        read_exact(destination.data(),layout_.bytes);
        verify_extent();
    }
    // Visit an oversized candidate without allocating final storage. An early
    // false only rejects; a match requires every byte and a stable file extent.
    template<class Visit>
    bool visit_base(const Visit &visit) {
        begin_base();
        std::array<char,64u<<10> chunk;
        for (std::size_t offset=0;offset<layout_.bytes;) {
            const auto n=std::min(chunk.size(),layout_.bytes-offset);
            read_exact(chunk.data(),n);
            if (!visit(offset,std::span(chunk).first(n))) return false;
            offset+=n;
        }
        verify_extent();
        return true;
    }
private:
    void begin_base() {
        detail::require(!consumed_,"DDS base level already consumed");
        consumed_=true;
    }
    void verify_extent() {
        // The extent belongs to this opened file, not a separate path stat.
        // Also detect truncation/growth of mip bytes that were not consumed.
        detail::require(checked_by_batch_ || file_->extent()==extent_,"DDS extent changed during read");
    }
    std::shared_ptr<asset_input::File> file_;
    std::uint64_t &delivered_bytes_;
    std::uint64_t extent_, cursor_;
    Layout layout_{};
    bool checked_by_batch_{}, consumed_{};
    void read_exact(void *destination,std::size_t bytes) {
        file_->read_at(cursor_,destination,bytes,delivered_bytes_);
        cursor_+=bytes;
    }
};
}
