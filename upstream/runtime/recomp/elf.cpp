// ELF extent/window checks adapted from ps2-native-recomp f203a0ad (MIT; see ../LICENSE).
#include "elf.hpp"

#include "ps2/os.hpp"

#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace recomp {

namespace {

template <typename T>
T read(std::span<const std::uint8_t> data, std::size_t offset) {
    if (offset + sizeof(T) > data.size()) throw std::runtime_error("truncated ELF file");
    T value;
    std::memcpy(&value, data.data() + offset, sizeof(T));
    return value;
}

}

Image Image::load(const std::string &path) {
    std::ifstream file(ps2::os::path(path), std::ios::binary);
    if (!file) throw std::runtime_error("cannot open " + path);
    const std::vector<std::uint8_t> data{std::istreambuf_iterator<char>(file), {}};
    return load(data);
}

Image Image::load(std::span<const std::uint8_t> data) {
    if (data.size() < 52 || std::memcmp(data.data(), "\x7f" "ELF\x01\x01", 6) != 0)
        throw std::runtime_error("not a little endian ELF32 file");

    Image image;
    image.entry_ = read<std::uint32_t>(data, 24);
    const auto phoff = read<std::uint32_t>(data, 28);
    const auto shoff = read<std::uint32_t>(data, 32);
    const auto phentsize = read<std::uint16_t>(data, 42), phnum = read<std::uint16_t>(data, 44);
    const auto shentsize = read<std::uint16_t>(data, 46), shnum = read<std::uint16_t>(data, 48);
    const auto extent = [&](std::uint64_t offset, std::uint64_t size) {
        if (offset > data.size() || size > data.size() - offset)
            throw std::runtime_error("ELF table outside the file");
    };
    if (phnum) {
        if (phentsize < 32) throw std::runtime_error("invalid ELF program header size");
        extent(phoff, std::uint64_t(phnum) * phentsize);
    }
    if (shoff && shnum) {
        if (shentsize < 40) throw std::runtime_error("invalid ELF section header size");
        extent(shoff, std::uint64_t(shnum) * shentsize);
    }

    for (std::uint32_t i = 0; i < phnum; ++i) {
        const std::size_t ph = std::size_t(phoff) + std::size_t(i) * phentsize;
        if (read<std::uint32_t>(data, ph) != 1) continue;
        const auto offset = read<std::uint32_t>(data, ph + 4), vaddr = read<std::uint32_t>(data, ph + 8);
        const auto filesz = read<std::uint32_t>(data, ph + 16), memsz = read<std::uint32_t>(data, ph + 20);
        const auto flags = read<std::uint32_t>(data, ph + 24);
        if (std::uint64_t(offset) + filesz > data.size()) throw std::runtime_error("segment outside the file");
        // An executable segment with no file contents is a code window: the
        // game rewrites it at runtime, so it holds no code to translate here
        // and any call into it walks to the images the game puts there.
        if (!filesz && (flags & 1u)) continue;
        if (!filesz && !memsz) continue;
        // Segments outside the 32 MiB of main memory (the scratchpad at
        // 0x70000000, or an empty marker at 0x03000000..0x04000000) hold no
        // main-memory code or data for the static translator.
        if (vaddr >= 0x02000000u) continue;
        if (filesz > memsz || memsz > 0x02000000u - vaddr)
            throw std::runtime_error("segment exceeds main-memory extent");
        if (!filesz) {
            bool merged = false;
            for (auto &existing : image.segments_) {
                if (!existing.executable && existing.initialized_size == 0 && existing.address == vaddr) {
                    if (memsz > existing.bytes.size()) existing.bytes.resize(memsz);
                    merged = true;
                    break;
                }
            }
            if (merged) continue;
        }
        Segment segment{vaddr, std::vector<std::uint8_t>(memsz), (flags & 1u) != 0, filesz};
        std::memcpy(segment.bytes.data(), data.data() + offset, filesz);
        image.segments_.push_back(std::move(segment));
    }

    const auto shstrndx = read<std::uint16_t>(data, 50);
    for (std::uint32_t i = 0; shoff && i < shnum; ++i) {
        const std::size_t sh = std::size_t(shoff) + std::size_t(i) * shentsize;
        if (read<std::uint32_t>(data, sh + 4) == 1 && shstrndx < shnum) {
            const std::size_t strings = std::size_t(shoff) + std::size_t(shstrndx) * shentsize;
            const auto offset = read<std::uint32_t>(data, strings + 16), size = read<std::uint32_t>(data, strings + 20);
            extent(offset, size);
            const auto name = read<std::uint32_t>(data, sh);
            if (name <= size && size - name >= 6 && std::memcmp(data.data() + offset + name, ".text", 6) == 0) {
                const auto address = read<std::uint32_t>(data, sh + 12), size = read<std::uint32_t>(data, sh + 20);
                image.text_ = {address, address + size};
            }
        }
        if (read<std::uint32_t>(data, sh + 4) != 2) continue;
        const auto symoff = read<std::uint32_t>(data, sh + 16), symsize = read<std::uint32_t>(data, sh + 20);
        const auto link = read<std::uint32_t>(data, sh + 24);
        extent(symoff, symsize);
        if (link >= shnum || symsize % 16) throw std::runtime_error("invalid ELF symbol table");
        const std::size_t strings = std::size_t(shoff) + std::size_t(link) * shentsize;
        const auto stroff = read<std::uint32_t>(data, strings + 16), strsize = read<std::uint32_t>(data, strings + 20);
        extent(stroff, strsize);
        for (std::size_t s = symoff; s < std::size_t(symoff) + symsize; s += 16) {
            const auto name = read<std::uint32_t>(data, s), value = read<std::uint32_t>(data, s + 4);
            if ((data[s + 12] & 15u) != 2u || !value) continue;
            if (name >= strsize) throw std::runtime_error("ELF symbol name outside string table");
            const auto *begin = reinterpret_cast<const char *>(data.data() + stroff + name);
            const auto *end = static_cast<const char *>(std::memchr(begin, 0, strsize - name));
            if (!end) throw std::runtime_error("unterminated ELF symbol name");
            image.symbols_[value] = std::string(begin, end);
        }
    }
    return image;
}

Image Image::raw(std::uint32_t address, std::vector<std::uint8_t> bytes, std::pair<std::uint32_t, std::uint32_t> text) {
    Image image;
    const auto initialized_size = static_cast<std::uint32_t>(bytes.size());
    image.segments_.push_back(Segment{address, std::move(bytes), true, initialized_size});
    image.text_ = text;
    return image;
}

std::optional<std::uint32_t> Image::word(std::uint32_t address, bool initialized_only) const {
    for (const auto &segment : segments_) {
        if (address < segment.address) continue;
        const std::size_t offset = address - segment.address;
        if (std::uint64_t(offset) + 4 <= segment.bytes.size()) {
            if (initialized_only && offset + 4 > segment.initialized_size) return std::nullopt;
            std::uint32_t value;
            std::memcpy(&value, segment.bytes.data() + offset, 4);
            return value;
        }
    }
    return std::nullopt;
}

bool Image::executable(std::uint32_t address) const {
    // Zero-filled memory is data until the game loads code there. Translating its
    // initial zeroes would mask a fixed-address overlay loaded into that space.
    for (const auto &segment : segments_)
        if (segment.executable && address >= segment.address && address - segment.address < segment.initialized_size)
            return true;
    return false;
}

}

