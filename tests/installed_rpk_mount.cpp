// Exercise the public Layout reader, not the split-bank implementation in isolation.
#include "at1_game_data_layout.hpp"
#include <array>
#include <fstream>
#include <iostream>
#include <stdexcept>
int main(int argc, char **argv) {
    if (argc != 3) return 2;
    ps2::at1::data::Layout layout;
    std::string why;
    if (!layout.open(argv[1], why)) { std::cerr << why << '\n'; return 1; }
    std::ifstream original(argv[2], std::ios::binary);
    auto files = layout.components();
    for (std::size_t i=0;i<files.size();++i) {
        const auto &f=files[i];
        if (f.path != "assets/RPK.BIN") continue;
        std::array<char,4097> oracle{}, named{}, logical{};
        for (unsigned j=0;j<257;++j) {
            auto at=(f.size-oracle.size())*j/256;
            original.seekg(at); original.read(oracle.data(),oracle.size());
            layout.read_component(i,at,named.data(),named.size());
            if (!original || layout.read(f.offset+at,logical.data(),logical.size())!=logical.size() || logical!=oracle || named!=oracle) return 1;
        }
        std::cout << "257 file-relative and 257 logical reads equal original; mounted " << f.size << " bytes\n";
        return 0;
    }
    return 1;
}
