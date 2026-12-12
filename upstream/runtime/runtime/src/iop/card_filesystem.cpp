#include "card_filesystem.hpp"
#include "sio2.hpp"

#include <algorithm>
#include <bitset>
#include <cstring>
#include <map>
#include <optional>
#include <stdexcept>
#include <utility>

namespace ps2::card {

Image::Image(std::vector<std::uint8_t> bytes,bool ecc_verified)
    : original_(std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes))), blocks_(block_count) {
    if (!ecc_verified) unchecked_ecc_.fill(UINT64_MAX);
    if (original_->size()!=std::size_t(page_count)*page_bytes)
        throw std::invalid_argument("invalid mounted memory card size");
}

const std::uint8_t *Image::page(unsigned number) const noexcept {
    const auto &block=blocks_[number/block_pages];
    return block ? block->data()+(number%block_pages)*page_bytes : original_->data()+number*page_bytes;
}

std::uint8_t *Image::edit_page(unsigned number) {
    const auto index=number/block_pages;
    auto &block=blocks_[index];
    if (block.use_count()!=1) {
        auto copy=std::make_shared_for_overwrite<Block>();
        std::copy_n(page(index*block_pages),block_bytes,copy->begin());
        block=std::move(copy);
    }
    return block->data()+(number%block_pages)*page_bytes;
}

void Image::erase_block(unsigned index) {
    static const auto erased=[] {
        auto block=std::make_shared_for_overwrite<Block>();
        block->fill(0xff);
        return block;
    }();
    blocks_[index]=erased;
    for (unsigned i=0;i<block_pages;++i) page_ecc_verified(index*block_pages+i,true);
}

namespace {

constexpr unsigned page_size = 512;
constexpr unsigned spare_size = 16;
constexpr unsigned page_stride = page_size + spare_size;
constexpr unsigned cluster_count = 8192;
constexpr unsigned cluster_size = 2 * page_size;
constexpr unsigned fat_entries = cluster_size / 4;
constexpr unsigned page_count = 2 * cluster_count;
constexpr unsigned live = 0x8000, regular = 0x10, directory = 0x20;
constexpr std::uint32_t fat_free = 0x7fffffff, fat_end = 0xffffffff, fat_allocated = 0x80000000;
struct PendingPage {
    std::array<std::uint8_t,page_stride> bytes;
    std::uint8_t *destination{};
};

unsigned read16(const std::uint8_t *p) {
    return unsigned{p[0]} | (unsigned{p[1]} << 8);
}
unsigned read32(const std::uint8_t *p) {
    return read16(p) | (read16(p + 2) << 16);
}
void write16(std::uint8_t *p, unsigned value) {
    p[0] = static_cast<std::uint8_t>(value);
    p[1] = static_cast<std::uint8_t>(value >> 8);
}
void write32(std::uint8_t *p, unsigned value) {
    write16(p, value);
    write16(p + 2, value >> 16);
}

std::string_view name_at(const std::uint8_t *p) {
    const auto *name = reinterpret_cast<const char *>(p + 64);
    return {name, std::find(name, name + 32, '\0')};
}

Entry entry_at(const std::uint8_t *p) {
    Entry entry{std::string(name_at(p)), static_cast<std::uint16_t>(read16(p)), read32(p + 4)};
    std::copy_n(p + 8, 8, entry.created.begin());
    std::copy_n(p + 24, 8, entry.modified.begin());
    entry.attributes = read32(p + 32);
    return entry;
}

bool matches(std::string_view pattern, std::string_view value) {
    std::size_t next = 0, tried = 0, star = std::string_view::npos;
    for (std::size_t i = 0; i < value.size();) {
        if (next != pattern.size() && (pattern[next] == '?' || pattern[next] == value[i])) {
            ++next;
            ++i;
        } else if (next != pattern.size() && pattern[next] == '*') {
            star = next++;
            tried = i;
        } else if (star != std::string_view::npos) {
            next = star + 1;
            i = ++tried;
        } else {
            return false;
        }
    }
    return pattern.substr(next).find_first_not_of('*') == std::string_view::npos;
}

struct Location {
    unsigned page{}, slot{}, cluster{}, length{};
};

struct Directory {
    Location entry{};
    std::vector<unsigned> clusters;
};

class Volume {
public:
    explicit Volume(const Image &image) : image_(image) {
        if (!image.mounted()) {
            status = Status::absent;
            return;
        }
        static_assert(page_stride==Image::page_bytes && page_count==Image::page_count);
        const auto *super=image.page(0);
        constexpr std::string_view signature = "Sony PS2 Memory Card Format ";
        if (!std::equal(signature.begin(), signature.end(), super)) {
            if (std::all_of(super, super + page_stride, [](auto byte) { return byte == 0xff; }))
                status = Status::unformatted;
            return;
        }
        if (read16(super + 40) != page_size || read16(super + 42) != 2 ||
            read32(super + 48) != cluster_count) return;
        base = read32(super + 52);
        size = read32(super + 56);
        root = read32(super + 60);
        if (base == 0 || base >= cluster_count || size == 0 || size > cluster_count - base || root >= size) return;

        std::bitset<cluster_count> metadata;
        for (unsigned index = 0; index * fat_entries < size; ++index) {
            const auto indirect = read32(super + 80 + (index / fat_entries) * 4);
            if (indirect == 0 || indirect >= base) return;
            const auto offset = (index % fat_entries) * 4;
            const auto table = read32(page(2 * indirect + offset / page_size) + offset % page_size);
            if (table == 0 || table >= base || table == indirect || metadata.test(table)) return;
            metadata.set(table);
            fat_[index] = table;
        }
        status = Status::ok;
    }

    Status status{Status::corrupt};
    unsigned base{}, size{}, root{};

    const std::uint8_t *page(unsigned number) const {
        const auto modified = pending_.find(number);
        return modified == pending_.end() ? image_.page(number) : modified->second.bytes.data();
    }

    std::uint8_t *edit(unsigned number) {
        auto [modified, inserted] = pending_.try_emplace(number);
        if (inserted) std::copy_n(image_.page(number), page_stride, modified->second.bytes.begin());
        return modified->second.bytes.data();
    }

    void publish(Image &image) {
        // The image lock keeps these pointers private through the commit.
        // A failed allocation leaves every page and ECC proof untouched.
        for (auto &[number,edit]:pending_) {
            edit.destination=image.edit_page(number);
            iop::sio2::page_ecc(edit.bytes.data(),edit.bytes.data()+page_size);
        }
        for (const auto &[number,edit]:pending_) {
            std::ranges::copy(edit.bytes,edit.destination);
            image.page_ecc_verified(number,true);
        }
    }

    unsigned page_of(unsigned cluster) const { return (base + cluster) * 2; }

    std::uint32_t fat(unsigned cluster) const {
        const unsigned offset = (cluster % fat_entries) * 4;
        return read32(page(fat_base(cluster) + offset / page_size) + offset % page_size);
    }

    void set_fat(unsigned cluster, std::uint32_t value) {
        const unsigned offset = (cluster % fat_entries) * 4;
        write32(edit(fat_base(cluster) + offset / page_size) + offset % page_size, value);
    }

    bool chain(unsigned cluster, std::vector<unsigned> &out) const {
        std::bitset<cluster_count> seen;
        while (cluster < size && !seen.test(cluster)) {
            seen.set(cluster);
            out.push_back(cluster);
            const auto link = fat(cluster);
            if (link == fat_end) return true;
            if ((link & fat_allocated) == 0) break;
            cluster = link & ~fat_allocated;
        }
        return false;
    }

    unsigned slot_page(const Directory &dir, unsigned slot) const {
        return page_of(dir.clusters[slot / 2]) + slot % 2;
    }

    Status directory_at(Location loc, Directory &out) const {
        if (loc.length < 2 || loc.length > 2 * size ||
            !chain(loc.cluster, out.clusters) || loc.length > 2 * out.clusters.size()) return Status::corrupt;
        out.entry = loc;
        return Status::ok;
    }

    std::optional<Location> lookup(const Directory &dir, std::string_view name) const {
        for (unsigned i = 0; i < dir.entry.length; ++i) {
            const unsigned position = slot_page(dir, i);
            const auto *p = page(position);
            if (read16(p) & live && name_at(p) == name) return Location{position, i, read32(p + 16), read32(p + 4)};
        }
        return std::nullopt;
    }

    Status parent(std::string_view &path, Directory &out) const {
        if (status != Status::ok) return status;
        if (path.starts_with('/')) path.remove_prefix(1);
        const unsigned root_page = page_of(root);
        const auto *dot = page(root_page);
        if ((read16(dot) & (live | directory)) != (live | directory) || name_at(dot) != ".") return Status::corrupt;
        auto result = directory_at({root_page, 0, root, read32(dot + 4)}, out);
        if (result != Status::ok) return result;
        for (auto slash = path.find('/'); slash != std::string_view::npos; slash = path.find('/')) {
            const auto component = path.substr(0, slash);
            if (!valid_name(component)) return Status::denied;
            const auto next = lookup(out, component);
            if (!next) return Status::missing;
            if (!(read16(page(next->page)) & directory)) return Status::denied;
            out.clusters.clear();
            result = directory_at(*next, out);
            if (result != Status::ok) return result;
            path.remove_prefix(slash + 1);
        }
        return Status::ok;
    }

    std::optional<unsigned> allocate() {
        for (; first_free_ < size; ++first_free_) {
            if (fat(first_free_) != fat_free) continue;
            set_fat(first_free_, fat_end);
            return first_free_++;
        }
        return std::nullopt;
    }

    std::optional<Location> insert(Directory &dir, const Timestamp &now) {
        for (unsigned i = 2; i < dir.entry.length; ++i) {
            const auto position = slot_page(dir, i);
            if (!(read16(page(position)) & live)) return Location{position, i};
        }
        const unsigned slot = dir.entry.length;
        if (slot == 2 * dir.clusters.size()) {
            const auto additional = allocate();
            if (!additional) return std::nullopt;
            set_fat(dir.clusters.back(), fat_allocated | *additional);
            dir.clusters.push_back(*additional);
            std::fill_n(edit(page_of(*additional)), page_size, 0);
            std::fill_n(edit(page_of(*additional) + 1), page_size, 0);
        }
        auto *parent = edit(dir.entry.page);
        write32(parent + 4, ++dir.entry.length);
        std::ranges::copy(now, parent + 24);
        return Location{slot_page(dir, slot), slot};
    }

    static bool valid_name(std::string_view name) {
        return !name.empty() && name.size() <= 32 && name != "." && name != ".." &&
               name.find_first_of("*?") == std::string_view::npos && name.find('\0') == std::string_view::npos;
    }

private:
    unsigned fat_base(unsigned cluster) const { return fat_[cluster / fat_entries] * 2; }
    const Image &image_;
    std::array<unsigned, cluster_count / fat_entries> fat_;
    std::map<unsigned, PendingPage> pending_;
    unsigned first_free_{};
};

// Resolve the parent and leaf once. A missing leaf is valid for creation,
// and a write past card capacity reports "full" before testing existence.
struct FilePath : Volume {
    Directory dir;
    std::string_view name;
    std::optional<Location> entry;

    FilePath(const Image &image, std::string_view path) : Volume(image), name(path) {
        status = parent(name, dir);
        if (status != Status::ok) return;
        if (!valid_name(name)) status = Status::denied;
        else entry = lookup(dir, name);
    }
};

void make_entry(std::uint8_t *p, unsigned mode, std::string_view name, unsigned length,
                unsigned cluster, unsigned back_index, const Timestamp &now) {
    std::fill_n(p, page_size, 0);
    write16(p, mode);
    write32(p + 4, length);
    std::ranges::copy(now, p + 8);
    write32(p + 16, cluster);
    write32(p + 20, back_index);
    std::ranges::copy(now, p + 24);
    std::ranges::copy(name, p + 64);
}

bool file_chain(const Volume &volume, const Location &file, std::vector<unsigned> &clusters) {
    if (file.length == 0 && file.cluster == fat_end) return true;
    if (file.length > volume.size * cluster_size || !volume.chain(file.cluster, clusters)) return false;
    return clusters.size() >= (file.length + cluster_size - 1) / cluster_size;
}

void file_chunks(const Volume &volume, std::span<const unsigned> clusters, std::size_t position,
                 std::size_t bytes, auto visit) {
    for (std::size_t copied = 0; copied < bytes;) {
        const auto offset = position % page_size;
        const auto count = std::min(bytes - copied, page_size - offset);
        const auto page = volume.page_of(clusters[position / cluster_size]) + (position % cluster_size) / page_size;
        visit(page, offset, copied, count);
        position += count;
        copied += count;
    }
}

}

// The fixed 8 MB PS2 filesystem layout documented in scripts/mcformat.py ([mymc] format and [ps2sdk mcman] mcman_format2).
// Only the superblock, indirect FAT, FAT and two root directory entries are written. All other pages (including both
// backup blocks) are erased. This builds a new image in memory; it never takes existing card data as input.
std::vector<std::uint8_t> formatted_card() {
    constexpr unsigned first_ifc = 8, first_fat = 9, root = 41;
    constexpr unsigned backup1 = 1023, backup2 = 1022, alloc_end = backup2 * (Image::block_pages / 2) - root;
    std::vector<std::uint8_t> image(page_count * page_stride, 0xFF);
    const auto page = [&](unsigned n) { return image.data() + n * page_stride; };
    auto *super = page(0);
    std::memset(super, 0, 512);
    constexpr char version[] = "Sony PS2 Memory Card Format 1.2.0.0";
    std::memcpy(super, version, sizeof version - 1);
    write16(super + 40, 512);
    write16(super + 42, 2);
    write16(super + 44, Image::block_pages);
    write16(super + 46, 0xFF00);
    write32(super + 48, cluster_count);
    write32(super + 52, root);
    write32(super + 56, alloc_end);
    write32(super + 64, backup1);
    write32(super + 68, backup2);
    write32(super + 80, first_ifc);
    std::memset(super + 208, 0xFF, 128);  // no bad blocks
    super[336] = 2;  // PS2 card
    super[337] = 0x2B;
    iop::sio2::page_ecc(super, super + page_size);

    for (unsigned cluster = first_fat; cluster < root; ++cluster)
        write32(page(first_ifc * 2) + (cluster - first_fat) * 4, cluster);
    for (unsigned index = 1; index < alloc_end; ++index)
        write32(page(first_fat * 2 + index / 128) + (index % 128) * 4, fat_free);

    // A deterministic 2000-01-01 timestamp for the two root records.
    constexpr Timestamp epoch{0, 0, 0, 0, 1, 1, 0xd0, 0x07};
    make_entry(page(root * 2), 0x8427, ".", 2, 0, 0, epoch);
    make_entry(page(root * 2 + 1), 0xA426, "..", 0, 0, 0, epoch);
    for (unsigned n = first_ifc * 2; n < (root + 1) * 2; ++n) iop::sio2::page_ecc(page(n), page(n) + 512);
    return image;
}

Result free_clusters(const Image &image) {
    const Volume volume(image);
    if (volume.status != Status::ok) return {volume.status};
    unsigned available = 0;
    for (unsigned cluster = 0; cluster < volume.size; ++cluster)
        available += volume.fat(cluster) == fat_free;
    return {Status::ok, available};
}

Result list(const Image &image, std::string_view pattern, std::size_t skip,
            std::optional<std::span<Entry>> entries) {
    const Volume volume(image);
    Directory dir;
    const auto parent = volume.parent(pattern, dir);
    if (parent != Status::ok) return {parent};
    if (pattern.size() > 32 || pattern.find('\0') != std::string_view::npos) return {Status::denied};
    if (pattern.empty()) pattern = "*";
    unsigned count = 0;
    for (unsigned i = 0; i < dir.entry.length && (!entries || count != entries->size()); ++i) {
        const auto *p = volume.page(volume.slot_page(dir, i));
        if (!(read16(p) & live) || !matches(pattern, name_at(p))) continue;
        if (skip) --skip;
        else {
            if (entries) (*entries)[count] = entry_at(p);
            ++count;
        }
    }
    return {Status::ok, count};
}

Status stat(const Image &image, std::string_view path, Entry &entry) {
    const FilePath volume(image, path);
    if (volume.status != Status::ok) return volume.status;
    const auto &file = volume.entry;
    if (!file) return Status::missing;
    entry = entry_at(volume.page(file->page));
    return Status::ok;
}

Result read(const Image &image, std::string_view path, std::size_t position,
            std::span<std::uint8_t> destination) {
    const FilePath volume(image, path);
    if (volume.status != Status::ok) return {volume.status};
    const auto &file = volume.entry;
    if (!file) return {Status::missing};
    if ((read16(volume.page(file->page)) & (regular | 1)) != (regular | 1)) return {Status::denied};
    if (position > file->length) return {Status::range};
    if (position == file->length) return {Status::ok, 0};
    std::vector<unsigned> clusters;
    if (!file_chain(volume, *file, clusters)) return {Status::corrupt};
    const auto size = std::min(destination.size(), file->length - position);
    file_chunks(volume, clusters, position, size, [&](unsigned page, auto offset, auto copied, auto count) {
        std::copy_n(volume.page(page) + offset, count, destination.begin() + copied);
    });
    return {Status::ok, size};
}

Result write(Image &image, std::string_view path, std::size_t position,
             std::span<const std::uint8_t> source, const Timestamp &now) {
    FilePath volume(image, path);
    if (volume.status != Status::ok) return {volume.status};
    const auto capacity = volume.size * cluster_size;
    if (position > capacity || source.size() > capacity - position) return {Status::full};
    const auto &file = volume.entry;
    if (!file) return {Status::missing};
    if (position > file->length) return {Status::range};
    std::vector<unsigned> clusters;
    if ((read16(volume.page(file->page)) & (regular | 2)) != (regular | 2)) return {Status::denied};
    if (!file_chain(volume, *file, clusters)) return {Status::corrupt};
    for (const auto cluster : volume.dir.clusters)
        if (std::ranges::find(clusters, cluster) != clusters.end()) return {Status::corrupt};

    const unsigned length = static_cast<unsigned>(std::max<std::size_t>(file->length, position + source.size()));
    const auto needed = (length + cluster_size - 1) / cluster_size;
    while (clusters.size() < needed) {
        const auto cluster = volume.allocate();
        if (!cluster) return {Status::full};
        clusters.push_back(*cluster);
        std::fill_n(volume.edit(volume.page_of(*cluster)), page_size, 0);
        std::fill_n(volume.edit(volume.page_of(*cluster) + 1), page_size, 0);
    }
    for (std::size_t i = 0; i < clusters.size(); ++i) {
        const auto next = i >= needed ? fat_free : i + 1 == needed ? fat_end : fat_allocated | clusters[i + 1];
        if (volume.fat(clusters[i]) != next) volume.set_fat(clusters[i], next);
    }
    file_chunks(volume, clusters, position, source.size(), [&](unsigned page, auto offset, auto copied, auto count) {
        std::copy_n(source.begin() + copied, count, volume.edit(page) + offset);
    });
    const unsigned start = needed ? clusters.front() : fat_end;
    auto *entry = volume.edit(file->page);
    write16(entry, read16(entry) | 0x0080);
    write32(entry + 4, length);
    write32(entry + 16, start);
    std::ranges::copy(now, entry + 24);
    std::ranges::copy(now, volume.edit(volume.dir.entry.page) + 24);
    volume.publish(image);
    return {Status::ok, source.size()};
}

Status create(Image &image, std::string_view path, EntryKind kind, const Timestamp &now) {
    FilePath volume(image, path);
    if (volume.status != Status::ok) return volume.status;
    if (volume.entry) return Status::exists;
    const bool folder = kind == EntryKind::directory;
    const auto cluster = folder ? volume.allocate() : std::optional<unsigned>(fat_end);
    if (!cluster) return Status::full;
    const auto slot = volume.insert(volume.dir, now);
    if (!slot) return Status::full;
    make_entry(volume.edit(slot->page), folder ? 0x8427 : 0x8417, volume.name,
               folder ? 2 : 0, *cluster, 0, now);
    if (folder) {
        const auto first = volume.page_of(*cluster);
        make_entry(volume.edit(first), 0x8427, ".", 0, volume.dir.entry.cluster, slot->slot, now);
        make_entry(volume.edit(first + 1), 0x8427, "..", 0, 0, 0, now);
    }
    std::ranges::copy(now, volume.edit(volume.dir.entry.page) + 24);
    volume.publish(image);
    return Status::ok;
}

Status set_directory_mode(Image &image, std::string_view path, std::uint16_t mode) {
    FilePath volume(image, path);
    if (volume.status != Status::ok) return volume.status;
    const auto &entry = volume.entry;
    if (!entry) return Status::missing;
    const auto old_mode = read16(volume.page(entry->page));
    if (!(old_mode & directory)) return Status::denied;
    write16(volume.edit(entry->page), (old_mode & 0xe7f0) | (mode & 0x180f));
    volume.publish(image);
    return Status::ok;
}

Status erase(Image &image, std::string_view path, const Timestamp &now) {
    FilePath volume(image, path);
    if (volume.status != Status::ok) return volume.status;
    const auto &entry = volume.entry;
    if (!entry) return Status::missing;
    const auto mode = read16(volume.page(entry->page));
    std::vector<unsigned> clusters;
    if (mode & directory) {
        Directory removed;
        const auto checked = volume.directory_at(*entry, removed);
        if (checked != Status::ok) return checked;
        for (unsigned i = 2; i < entry->length; ++i)
            if (read16(volume.page(volume.slot_page(removed, i))) & live) return Status::denied;
        clusters = std::move(removed.clusters);
    } else if (!(mode & regular) || !file_chain(volume, *entry, clusters)) {
        return Status::corrupt;
    }
    for (const auto cluster : volume.dir.clusters)
        if (std::ranges::find(clusters, cluster) != clusters.end()) return Status::corrupt;
    for (const auto cluster : clusters) volume.set_fat(cluster, fat_free);
    write16(volume.edit(entry->page), mode & ~live);
    std::ranges::copy(now, volume.edit(volume.dir.entry.page) + 24);
    volume.publish(image);
    return Status::ok;
}

}
