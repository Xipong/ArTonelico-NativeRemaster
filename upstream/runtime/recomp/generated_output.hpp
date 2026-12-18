#pragma once

#include "ps2/os.hpp"

#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>

namespace recomp {

// Keep unchanged output timestamps so incremental builds can reuse objects.
// Headers become known only after lowering a whole unit. Compare and write the
// two spans in file order instead of copying each body into a new string.
inline void write_generated(const std::filesystem::path &path, std::string_view text, std::string_view prefix = {}) {
    const auto size = std::ssize(prefix) + std::ssize(text);
    if (std::ifstream input(path, std::ios::binary | std::ios::ate); input && input.tellg() == size) {
        std::string previous(size, '\0');
        if (input.seekg(0).read(previous.data(), previous.size()) &&
            previous.starts_with(prefix) && previous.ends_with(text)) return;
    }
    std::ofstream output(path, std::ios::binary);
    if (!prefix.empty()) output.write(prefix.data(), prefix.size());
    output.write(text.data(), text.size());
    output.close();
    if (!output) throw std::runtime_error("cannot write generated source " + ps2::os::utf8(path));
}

}
