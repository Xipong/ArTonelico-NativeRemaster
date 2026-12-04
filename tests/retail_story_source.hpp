#pragma once

// Included after at1_text_overlay.cpp by original-resource differential fixtures.
namespace retail_story_fixture {
using namespace ps2::at1_text;

inline bool configure(const std::filesystem::path &package, const std::filesystem::path &program,
                      const std::filesystem::path &archive, Mode mode, const NativeFontConfig &font,
                      std::string &error, const std::filesystem::path &edits = {}) {
    try {
        const auto elf = read_file(program, 16u << 20);
        std::ifstream rpk(archive, std::ios::binary);
        if (!rpk) throw std::runtime_error("cannot open source input");
        const auto named = [&](std::string_view name, std::size_t limit) -> std::shared_ptr<const Bytes> {
            for (unsigned i = 0; i < 2805; ++i) {
                const std::size_t row = 0x2e7d88 + 12 * i;
                const auto ptr = word(elf, row);
                if (ptr < 0x100000 || ptr - 0xff000 >= elf.size()) continue;
                const auto offset = ptr - 0xff000;
                if (name.size() >= elf.size() - offset || elf[offset + name.size()] != 0 ||
                    std::memcmp(elf.data() + offset, name.data(), name.size())) continue;
                const auto size = word(elf, row + 8);
                if (size > limit) throw std::runtime_error("event exceeds size limit");
                auto bytes = std::make_shared<Bytes>(size);
                rpk.seekg(std::uint64_t{word(elf, row + 4)} * 2048);
                if (!rpk.read(reinterpret_cast<char *>(bytes->data()), size))
                    throw std::runtime_error("source input read failed");
                return bytes;
            }
            return {};
        };
        return ps2::at1_text::configure(package, elf, named, mode, font, error, edits);
    } catch (const std::exception &e) {
        error = e.what();
        return false;
    }
}
}
