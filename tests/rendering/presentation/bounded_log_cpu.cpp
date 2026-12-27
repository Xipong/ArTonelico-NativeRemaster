#include "bounded_log.hpp"
#include <cassert>
#include <cstdio>
#include <string>
#include <string_view>

int main() {
    auto *file = std::tmpfile();
    assert(file);
    ps2::host::BoundedLog log;
    log.record(file, "startup\r");
    log.record(file, "\n");
    assert(std::ftell(file) == 9);
    // Odd pipe reads split both the records and the CRLF. Keep enough
    // history to force several turns of the suffix buffer.
    const std::string row = "[at1-gpu-pass] " + std::string(220, 'x') + "\r\n";
    std::string block;
    while (block.size() < 65536) block += row;
    for (unsigned i = 1; i <= 1100; ++i) {
        for (std::size_t offset = 0; offset < block.size(); offset += 8191)
            log.record(file, std::string_view(block).substr(offset, 8191));
        if (i == 1010) {
            log.flush(file);
            assert(std::ftell(file) == static_cast<long>(9 + i * block.size()));
        }
    }
    log.record(file, "[session-timing] ");
    log.record(file, "summary\n");
    log.flush(file);
    const auto offset = std::ftell(file);
    // Terminal failures can report several lines, flushing each before _Exit.
    log.record(file, "terminal error\n");
    log.flush(file);
    log.flush(file);
    assert(std::ftell(file) == offset + 15);
    assert(log.reserve_emergency(8192 + 640 + 1));
    assert(std::ftell(file) + 8192 + 640 + 1 <= (64 << 20));
    assert(!log.reserve_emergency(64 << 20));
    std::rewind(file);
    char line[512];
    const auto read = [&]() -> std::string_view {
        assert(std::fgets(line, sizeof line, file));
        return line;
    };
    assert(read() == "startup\r\n");
    unsigned prefix = 0, suffix = 0;
    while (read() == row) ++prefix;
    assert(prefix && std::string_view(line) == "\n");
    const auto gap = read();
    assert(gap.starts_with("[log] local log truncated "));
    std::fputs(line, stdout);
    while (read() == row) ++suffix;
    assert(suffix && std::string_view(line) == "[session-timing] summary\n");
    assert(read() == "terminal error\n");
    assert(std::fgetc(file) == EOF);
    std::fclose(file);
}
