#pragma once
#include "at1_dds.hpp"
#include <array>
#include <filesystem>
#include <fstream>

namespace at1::dds {
// Opened-file intake, independent of texture keys, cache budgets and VRAM.
// Constructor reads only the bounded header and validates the complete extent.
// The caller admits/allocates its final base payload before read_base().
class File final {
public:
    static constexpr std::size_t maximum_bytes=128u<<20;
    // delivered_bytes counts bytes returned to the consumer, including failed
    // partial reads, not physical disk traffic. It must outlive this reader.
    File(const std::filesystem::path &path,std::uint64_t &delivered_bytes)
        : delivered_bytes_(delivered_bytes) {
#ifdef _WIN32
        // The Windows SDK's libc++ refills its file buffer during a large
        // read(). Use bounded larger refills to avoid thousands of small UNC
        // reads. This does not change header admission or delivered bytes.
        stream_.rdbuf()->pubsetbuf(nullptr, 64 * 1024);
#endif
        stream_.open(path,std::ios::binary|std::ios::ate);
        detail::require(bool(stream_),"cannot open DDS");
        extent_=stream_.tellg();
        detail::require(extent_>=0 && extent_<=std::streamoff(maximum_bytes),"DDS file exceeds bounded intake");
        const auto size=static_cast<std::size_t>(extent_);
        detail::require(size>=128,"invalid DDS header");
        stream_.seekg(0);
        std::array<std::uint8_t,148> header{};
        read_exact(header.data(),128);
        const auto n=header_size(header);
        if(n>128)read_exact(header.data()+128,n-128);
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
        stream_.seekg(0,std::ios::end);
        detail::require(bool(stream_) && stream_.tellg()==extent_,"DDS extent changed during read");
    }
    std::ifstream stream_;
    std::uint64_t &delivered_bytes_;
    Layout layout_{};
    std::streamoff extent_{};
    bool consumed_{};
    void read_exact(void *destination,std::size_t bytes) {
        stream_.read(static_cast<char *>(destination),std::streamsize(bytes));
        delivered_bytes_+=static_cast<std::uint64_t>(stream_.gcount());
        detail::require(bool(stream_),"cannot read DDS");
    }
};
}
