#include "at1_game_data_pak.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace ps2::at1::data {
namespace {
std::uint32_t u32(const std::uint8_t *p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) |
           (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}
std::uint64_t u64(const std::uint8_t *p) { return u32(p) | (std::uint64_t(u32(p + 4)) << 32); }
[[noreturn]] void fail(const char *why) { throw std::runtime_error(std::string("[AT1PAK01] ") + why); }
std::uint32_t crc32(const std::uint8_t *p, std::size_t size) {
    // CRC32/IEEE slicing-by-8: verify every byte without the serial per-byte
    // dependency on the full-RPK startup path. No ISA requirement (SSE4.2's
    // CRC32 instruction uses a different polynomial), alignment or read-ahead.
    static const auto table = [] {
        std::array<std::array<std::uint32_t, 256>, 8> t{};
        for (unsigned i = 0; i < t[0].size(); ++i) {
            auto c = i;
            for (int bit = 0; bit < 8; ++bit) c = (c >> 1) ^ ((c & 1) ? 0xedb88320u : 0);
            t[0][i] = c;
        }
        for (unsigned slice = 1; slice < t.size(); ++slice)
            for (unsigned i = 0; i < t[slice].size(); ++i) {
                const auto c = t[slice - 1][i];
                t[slice][i] = t[0][c & 255] ^ (c >> 8);
            }
        return t;
    }();
    std::uint32_t c = 0xffffffffu;
    while (size >= 8) {
        const auto lo = u32(p) ^ c, hi = u32(p + 4);
        c = table[7][lo & 255] ^ table[6][(lo >> 8) & 255] ^
            table[5][(lo >> 16) & 255] ^ table[4][lo >> 24] ^
            table[3][hi & 255] ^ table[2][(hi >> 8) & 255] ^
            table[1][(hi >> 16) & 255] ^ table[0][hi >> 24];
        p += 8;
        size -= 8;
    }
    while (size--) c = table[0][(c ^ *p++) & 255] ^ (c >> 8);
    return c ^ 0xffffffffu;
}
}

namespace pak_format {
Header decode_header(std::span<const std::uint8_t, header_bytes> bytes, std::uint64_t physical) {
    // Keep byte offsets confined here. Consumers operate on checked native
    // values; alignment, padding and host endianness cannot affect decoding.
    const auto *p = bytes.data();
    const auto version = u32(p + 8), width = u32(p + 12);
    const auto sector = u32(p + 16), block = u32(p + 20);
    const auto index_offset = u64(p + 40);
    if (std::memcmp(p, "AT1PAK01", 8) || version != 1 || width != header_bytes ||
        sector != sector_bytes || block != block_bytes || index_offset != header_bytes ||
        std::any_of(bytes.begin() + 88, bytes.end(), [](auto b) { return b != 0; }))
        fail("unsupported magic/version/geometry/reserved fields");
    const Header h{u64(p + 24), u64(p + 32), u64(p + 48)};
    // Bound logical size and count before multiplication/allocation. Preserve
    // the v1 16 GiB admission policy, including canonical sparse zero blocks.
    if (!h.logical_bytes || h.logical_bytes > max_logical_bytes || h.logical_bytes % sector_bytes ||
        h.block_count != (h.logical_bytes + block_bytes - 1) / block_bytes ||
        h.data_offset != header_bytes + h.index_bytes() || h.data_offset > physical)
        fail("invalid logical size/index bounds");
    return h;
}

std::uint32_t Header::block_size(std::uint64_t ordinal) const {
    if (ordinal >= block_count) fail("block ordinal outside index");
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(block_bytes, logical_bytes - ordinal * block_bytes));
}

BlockExtent decode_extent(std::span<const std::uint8_t, extent_bytes> bytes,
                          std::uint32_t expected_size, std::uint64_t tail, std::uint64_t physical) {
    const BlockExtent e{u64(bytes.data()), u32(bytes.data() + 8), u32(bytes.data() + 12)};
    if (!e.size) {
        if (e.offset || e.crc) fail("noncanonical zero block");
    } else if (e.size != expected_size || e.offset != tail || e.offset > physical || e.size > physical - e.offset) {
        fail("invalid/truncated/overlapping block extent");
    }
    return e;
}
} // namespace pak_format

void Pak::exact(std::uint64_t offset, void *out, std::size_t size) {
    if (offset > physical_ || size > physical_ - offset) fail("physical read outside container");
    file_.clear();
    file_.seekg(static_cast<std::streamoff>(offset));
    if (!file_ || !file_.read(static_cast<char *>(out), static_cast<std::streamsize>(size))) fail("seek/short physical read");
    ++stats_.physical_reads;
    stats_.physical_bytes += size;
}

bool Pak::open(const std::filesystem::path &path, std::string &why) {
    std::lock_guard lock(mutex_);
    file_.close();
    file_.clear();
    index_.clear();
    logical_ = physical_ = 0;
    stats_ = {};
    next_ = 0;
    for (auto &c : cache_) c.block = UINT64_MAX;
    why.clear();
    try {
        // libc++ defaults to 4 KiB refills: costly on the native Windows UNC route.
        // Keep exact seeks/CRC/refusals; let filebuf own one bounded block buffer.
        file_.rdbuf()->pubsetbuf(nullptr, block_bytes);
        file_.open(path, std::ios::binary | std::ios::ate);
        const auto end = file_ ? file_.tellg() : std::streampos(-1);
        if (end < static_cast<std::streamoff>(pak_format::header_bytes)) fail("missing/truncated header");
        physical_ = static_cast<std::uint64_t>(end);
        std::array<std::uint8_t, pak_format::header_bytes> raw_header{};
        exact(0, raw_header.data(), raw_header.size());
        const auto header = pak_format::decode_header(raw_header, physical_);
        std::vector<std::uint8_t> raw(static_cast<std::size_t>(header.index_bytes()));
        exact(pak_format::header_bytes, raw.data(), raw.size());
        std::uint64_t tail = header.data_offset;
        index_.reserve(static_cast<std::size_t>(header.block_count));
        for (std::size_t i = 0; i < header.block_count; ++i) {
            const auto e = pak_format::decode_extent(
                std::span<const std::uint8_t, pak_format::extent_bytes>(
                    raw.data() + i * pak_format::extent_bytes, pak_format::extent_bytes),
                header.block_size(i), tail, physical_);
            tail += e.size;
            index_.push_back(e);
        }
        if (tail != physical_) fail("unindexed/trailing bytes");
        logical_ = header.logical_bytes;
        return true;
    } catch (const std::exception &e) {
        why = e.what();
        file_.close();
        index_.clear();
        logical_ = physical_ = 0;
        return false;
    }
}

std::shared_ptr<const Pak::Block> Pak::load_block(std::uint64_t block) {
    auto c = std::find_if(cache_.begin(), cache_.end(), [block](const Cache &c) { return c.block == block; });
    if (c != cache_.end()) {
        ++stats_.cache_hits;
        return c->data;
    }
    const auto &e = index_[static_cast<std::size_t>(block)];
    c = cache_.begin() + next_;
    // A prepared transfer owns an immutable snapshot. Ordinary reads reuse the
    // four buffers; only a still-pinned slot needs another bounded block.
    if (!c->data || c->data.use_count() != 1) c->data = std::make_shared<Block>();
    next_ = (next_ + 1) % cache_blocks;
    c->block = UINT64_MAX;
    exact(e.offset, c->data->bytes.data(), e.size);
    if (crc32(c->data->bytes.data(), e.size) != e.crc) fail("block CRC mismatch");
    c->block = block;
    return c->data;
}

std::size_t Pak::read(std::uint64_t offset, void *out, std::size_t size) {
    std::lock_guard lock(mutex_);
    if (!file_.is_open() || offset > logical_ || size > logical_ - offset || (size && !out))
        fail("read outside logical disc or closed reader");
    const auto requested = size;
    auto *dst = static_cast<std::uint8_t *>(out);
    while (size) {
        const auto block = offset / block_bytes;
        const auto within = static_cast<std::size_t>(offset % block_bytes);
        const auto n = std::min(size, block_bytes - within);
        const auto &e = index_[static_cast<std::size_t>(block)];
        if (!e.size) {
            std::memset(dst, 0, n);
        } else {
            const auto data = load_block(block);
            std::memcpy(dst, data->bytes.data() + within, n);
        }
        dst += n;
        offset += n;
        size -= n;
    }
    return requested;
}

std::size_t Pak::read_spans(std::uint64_t offset, std::size_t size, const Sink &sink) {
    struct Span {
        std::shared_ptr<const Block> data;
        std::size_t within = 0, size = 0;
    };
    // The common short transfer needs no plan allocation. Larger requests pin
    // at most one block per covered extent, bounded by the admitted request.
    std::array<Span, cache_blocks> local{};
    std::vector<Span> larger;
    Span *spans = local.data();
    std::size_t used = 0;
    const auto requested = size;
    {
        std::lock_guard lock(mutex_);
        if (!file_.is_open() || offset > logical_ || size > logical_ - offset || (size && !sink))
            fail("span read outside logical disc, closed reader or missing sink");
        const auto count = static_cast<std::size_t>((std::uint64_t(size) + offset % block_bytes + block_bytes - 1) / block_bytes);
        if (count > local.size()) {
            larger.resize(count);
            spans = larger.data();
        }
        while (size) {
            const auto block = offset / block_bytes;
            const auto within = static_cast<std::size_t>(offset % block_bytes);
            const auto n = std::min(size, block_bytes - within);
            auto &span = spans[used++];
            span.within = within;
            span.size = n;
            if (index_[static_cast<std::size_t>(block)].size) span.data = load_block(block);
            offset += n;
            size -= n;
        }
    }
    // No caller-visible bytes exist until every block and allocation succeeded.
    // Release the reader mutex before invoking code that can re-enter the reader.
    static constexpr std::array<std::uint8_t, block_bytes> zero{};
    std::size_t delivered = 0;
    for (std::size_t i = 0; i < used; ++i) {
        const auto &span = spans[i];
        sink(delivered, span.data ? span.data->bytes.data() + span.within : zero.data(), span.size);
        delivered += span.size;
    }
    return requested;
}

Pak::Stats Pak::stats() const {
    std::lock_guard lock(mutex_);
    return stats_;
}
} // namespace ps2::at1::data
