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
// Publish only the available bytes. Source failure leaves the position unchanged.
int read_to(int fd, std::uint32_t size, const disc::ByteSink &sink);
int write(int fd, const std::uint8_t *data, std::uint32_t size);
std::int64_t seek(int fd, std::int64_t offset, int whence);
bool stat(const std::string &path, std::uint32_t &mode, std::uint32_t &size);
void reset();

}
