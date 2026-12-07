// Exercise the public Layout reader, not the split-bank implementation in isolation.
#include "at1_game_data_layout.hpp"
#include "at1_installed_rpk.hpp"
#include <algorithm>
#include <array>
#include <fstream>
#include <iostream>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#endif
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    ps2::at1::data::Layout layout;
    std::string why;
    if (!layout.open(argv[1], why)) { std::cerr << why << '\n'; return 1; }
    auto files = layout.components();
    for (const auto &file : files) if (file.path == "assets/RPK.BIN") return 1;
    const auto event = layout.named_resource("Event/1.evd", 1u << 20);
    if (!event || event->empty()) return 1;
    const auto size = event->size();
    std::ifstream expected(std::filesystem::path(argv[1]).parent_path() / "assets/rpk/Event/1.evd", std::ios::binary);
    const std::vector<std::uint8_t> disk{std::istreambuf_iterator<char>(expected), {}};
    if (disk != *event || layout.named_resource("../Event/1.evd", size)) return 1;
    try { layout.named_resource("Event/1.evd", size-1); return 1; }
    catch (const std::runtime_error &) { if (disk != *event) return 1; }
    const auto entry = layout.archive_member("Event/1.evd");
    if (!entry || layout.archive_resource(*entry) != event) return 1;
    const auto root = std::filesystem::path(argv[1]).parent_path() / "assets/rpk";
    std::array<bool, ps2::at1::installed_rpk::member_count> seen{};
    for (const auto &file : std::filesystem::recursive_directory_iterator(root)) {
        if (!file.is_regular_file()) continue;
        const auto name = file.path().lexically_relative(root).generic_string();
        const auto member = layout.archive_member(name);
        if (!member || member->ordinal >= seen.size() || seen[member->ordinal] ||
            member->bytes != file.file_size()) return 1;
        seen[member->ordinal] = true;
    }
    if (std::ranges::find(seen, false) != seen.end()) return 1;
    expected.close();
#ifdef _WIN32
    // Request delete access directly so the probe only tests the fpack pin.
    // A cross-directory rename can also depend on the destination directory.
    HANDLE parent = CreateFileW((root / "fpack").c_str(), DELETE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (parent != INVALID_HANDLE_VALUE) { CloseHandle(parent); return 1; }
    if (GetLastError() != ERROR_SHARING_VIOLATION) return 1;
#elif defined(__linux__)
    // Even if the replacement ancestor points at the *same* inode, a cached
    // read must still authenticate the whole path.
    std::filesystem::rename(root / "Event", root / "saved-events");
    std::filesystem::create_directory_symlink("saved-events", root / "Event");
    try { layout.archive_resource(*entry); return 1; }
    catch (const std::runtime_error &) {}
    std::filesystem::remove(root / "Event");
    std::filesystem::rename(root / "saved-events", root / "Event");
    if (*layout.archive_resource(*entry) != disk) return 1;
#endif
    const auto leaf = root / "Event/1.evd";
#ifdef _WIN32
    // A live Windows mount allows writing a leaf. Its old lease stays valid
    // while a subsequent read must reject the changed file.
    std::filesystem::resize_file(leaf, size - 1);
#else
    std::filesystem::rename(leaf, root / "original.evd");
    {
        std::ofstream replacement(leaf, std::ios::binary);
        replacement.write(reinterpret_cast<const char *>(disk.data()), disk.size());
        if (!replacement) return 1;
    }
#endif
    try { layout.named_resource("Event/1.evd", size); return 1; }
    catch (const std::runtime_error &) {}
    return *event == disk ? 0 : 1;
}
