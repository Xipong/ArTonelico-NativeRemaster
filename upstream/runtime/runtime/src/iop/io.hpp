#pragma once

#include <cstdint>
#include <string>
#include "ps2/disc.hpp"

namespace ps2::state {
class Stream;
}

namespace ps2::iop::io {

void state(ps2::state::Stream &s);

int open(const std::string &path, std::uint32_t flags);
int close(int fd);
int read(int fd, std::uint8_t *out, std::uint32_t size);
// Native files can publish verified spans without whole-request staging.
// nullopt leaves the fd/sink untouched when this source needs the legacy path.
// Errors/EOF resolve normally; native read failures publish nothing and retain the fd position.
std::optional<int> read_native(int fd, std::uint32_t size, const disc::ByteSink &sink);
int write(int fd, const std::uint8_t *data, std::uint32_t size);
std::int64_t seek(int fd, std::int64_t offset, int whence);
bool stat(const std::string &path, std::uint32_t &mode, std::uint32_t &size);
void reset();

}
