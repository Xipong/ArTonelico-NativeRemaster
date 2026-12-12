#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ps2::card {

// Mounted bytes are immutable. Copying an image leases its erase blocks for
// the single disk writer. A later write detaches only its shared blocks.
class Image {
public:
    static constexpr unsigned page_bytes=528, page_count=0x4000, block_pages=16;
    static constexpr unsigned block_bytes=block_pages*page_bytes, block_count=page_count/block_pages;
    Image() = default;
    explicit Image(std::vector<std::uint8_t> bytes,bool ecc_verified);
    bool mounted() const noexcept { return bool(original_); }
    const std::uint8_t *page(unsigned number) const noexcept;
    std::uint8_t *edit_page(unsigned number);
    void erase_block(unsigned block);

    void page_ecc_verified(unsigned page,bool verified) noexcept {
        auto &word=unchecked_ecc_[page/64];
        const auto mask=std::uint64_t{1}<<(page%64);
        if (verified) word&=~mask;
        else word|=mask;
    }
    std::uint64_t unchecked_ecc(unsigned word) const noexcept { return unchecked_ecc_[word]; }

    // Coalesce untouched neighbors from the mounted image into one file write.
    bool visit_regions(auto &&visit) const {
        for (std::size_t i=0;i<blocks_.size();) {
            if (blocks_[i]) {
                if (!visit(std::span<const std::uint8_t>(*blocks_[i]))) return false;
                ++i;
            } else {
                const auto first=i++;
                while (i<blocks_.size() && !blocks_[i]) ++i;
                if (!visit(std::span(*original_).subspan(first*block_bytes,(i-first)*block_bytes))) return false;
            }
        }
        return true;
    }
private:
    using Block=std::array<std::uint8_t,block_bytes>;
    std::shared_ptr<const std::vector<std::uint8_t>> original_;
    std::vector<std::shared_ptr<Block>> blocks_;
    // Pages with newly generated ECC, erased pages and verified mounted
    // pages keep their proof until a raw write replaces their bytes.
    std::array<std::uint64_t,page_count/64> unchecked_ecc_{};
};

enum class EntryKind { file, directory };

enum class Status { ok, absent, unformatted, corrupt, missing, exists, denied, full, range };

using Timestamp = std::array<std::uint8_t, 8>;

struct Entry {
    std::string name;
    std::uint16_t mode{};
    std::uint32_t length{};
    Timestamp created{}, modified{};
    std::uint32_t attributes{};
};

struct Result {
    Status status{};
    std::size_t count{};
};

// Operates on the mounted owner's image with its lock held. Each mutating
// call stages the affected pages and publishes them together on success.
std::vector<std::uint8_t> formatted_card();
Result free_clusters(const Image &image);
// Omit the output span to count every match after skip.
Result list(const Image &image, std::string_view pattern, std::size_t skip,
            std::optional<std::span<Entry>> entries = std::nullopt);
Status stat(const Image &image, std::string_view path, Entry &entry);
Result read(const Image &image, std::string_view path, std::size_t position,
            std::span<std::uint8_t> destination);
Result write(Image &image, std::string_view path, std::size_t position,
             std::span<const std::uint8_t> source, const Timestamp &now);
Status create(Image &image, std::string_view path, EntryKind kind, const Timestamp &now);
Status set_directory_mode(Image &image, std::string_view path, std::uint16_t mode);
Status erase(Image &image, std::string_view path, const Timestamp &now);

}
