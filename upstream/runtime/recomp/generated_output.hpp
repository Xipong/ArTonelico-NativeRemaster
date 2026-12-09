#pragma once

#include "ps2/os.hpp"

#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>

namespace recomp {

// Keep unchanged output timestamps so incremental builds can reuse objects.
inline void write_generated(const std::filesystem::path &path, std::string_view text) {
    if (std::ifstream input(path, std::ios::binary | std::ios::ate); input && input.tellg() == std::ssize(text)) {
        std::string previous(text.size(), '\0');
        if (input.seekg(0).read(previous.data(), previous.size()) && previous == text) return;
    }
    std::ofstream output(path, std::ios::binary);
    output.write(text.data(), text.size());
    output.close();
    if (!output) throw std::runtime_error("cannot write generated source " + ps2::os::utf8(path));
}

}
