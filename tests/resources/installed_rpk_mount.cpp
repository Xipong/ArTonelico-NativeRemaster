// Exercise the public Layout reader, not the split-bank implementation in isolation.
#include "at1_game_data_layout.hpp"
#include <array>
#include <fstream>
#include <iostream>
#include <stdexcept>
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    ps2::at1::data::Layout layout;
    std::string why;
    if (!layout.open(argv[1], why)) { std::cerr << why << '\n'; return 1; }
    auto files = layout.components();
    for (std::size_t i=0;i<files.size();++i) {
        const auto &f=files[i];
        if (f.path != "assets/RPK.BIN") continue;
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
        return 0;
    }
    return 1;
}
