#pragma once

#include "ps2/disc.hpp"
#include "ps2/os.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace installed_disc_fixture {
// Standalone component tests use the same named Layout admission as PLAYER.
// This constructs files; it neither parses ISO metadata nor injects a reader.
inline void open(std::span<const std::uint8_t> resource = {},
                 std::string cnf = "BOOT2 = cdrom0:\\SLPS_256.04;1\r\n") {
    namespace fs = std::filesystem;
    struct Storage {
        fs::path root = fs::temp_directory_path() / ("at1-installed-fixture-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
        ~Storage() { ps2::disc::close(); std::error_code error; fs::remove_all(root, error); }
    };
    static Storage storage;
    ps2::disc::close();
    fs::create_directories(storage.root);
    std::string rows;
    std::uint64_t offset = 0;
    unsigned gap = 0;
    const auto append = [&](const std::string &name, std::span<const std::uint8_t> bytes) {
        const auto path = storage.root / name;
        fs::create_directories(path.parent_path());
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
        if (!file) throw std::runtime_error("cannot write installed fixture");
        rows += std::to_string(offset) + '\t' + std::to_string(bytes.size()) + '\t' +
                std::string(64, '0') + '\t' + name + '\n';
        offset += bytes.size();
    };
    const auto align = [&] {
        if (const auto n = (ps2::disc::kSector - offset % ps2::disc::kSector) % ps2::disc::kSector; n) {
            const std::vector<std::uint8_t> zeros(n);
            append("_disc/gap-" + std::to_string(gap++) + ".bin", zeros);
        }
    };
    append("system/SYSTEM.CNF", {reinterpret_cast<const std::uint8_t *>(cnf.data()), cnf.size()});
    align();
    std::vector<std::uint8_t> elf(64);
    const std::uint8_t magic[]{0x7f, 'E', 'L', 'F', 1, 1, 1};
    std::copy(std::begin(magic), std::end(magic), elf.begin());
    append("boot.elf", elf);
    align();
    const std::vector<std::uint8_t> default_resource(ps2::disc::kSector);
    append("system/MODULES/FIXTURE.IRX", resource.empty() ? std::span(default_resource) : resource);
    align();
    constexpr char image[] = "PsIIloadfile3000";
    append("system/MODULES/IOPRP300.IMG", {reinterpret_cast<const std::uint8_t *>(image), sizeof image});
    align();
    const auto index = storage.root / "disc.at1layout";
    { std::ofstream file(index, std::ios::binary | std::ios::trunc);
      file << "AT1LAY01\n" << offset << '\t' << std::string(64, '0') << '\n' << rows;
      if (!file) throw std::runtime_error("cannot write installed fixture index"); }
    if (!ps2::disc::open(ps2::os::utf8(index))) throw std::runtime_error("cannot mount installed fixture");
}
} // namespace installed_disc_fixture
