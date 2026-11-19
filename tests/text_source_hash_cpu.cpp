// Exercise the shipping SHA consumer, including its optional complete scan.
#include "at1_text_overlay.cpp"
#include <iostream>

int main(int argc, char **argv) try {
    using namespace ps2::at1_text;
    if (argc != 4) throw std::runtime_error("MODE INPUT EXPECTED_SHA256 required");
    const std::string mode = argv[1];
    auto bytes = read_file(argv[2], 64u << 20);
    const auto expected = unhex(argv[3]);
    unsigned positioned = 0, scans = 0;
    SourceReader source{bytes.size(), [&](std::uint64_t at, std::span<std::uint8_t> out) {
        ++positioned;
        if (mode != "positioned" && mode != "read-failure") throw std::runtime_error("unexpected random read");
        if (mode == "read-failure") return false;
        std::copy_n(bytes.data() + at, out.size(), out.data()); return true;
    }};
    if (mode != "positioned" && mode != "read-failure") {
        source.scan = [&](std::span<std::uint8_t> buffer, const SourceChunkSink &sink) {
            ++scans;
            if (mode == "throw") throw std::runtime_error("scan failed");
            if (mode == "empty") { sink({}); return; }
            const auto count = bytes.size() - (mode == "short" ? 1 : 0);
            for (std::size_t at = 0; at < count;) {
                const auto n = std::min(buffer.size(), count - at);
                std::copy_n(bytes.data() + at, n, buffer.data());
                sink(std::span<const std::uint8_t>(buffer).first(n)); at += n;
            }
            if (mode == "long") sink(std::span<const std::uint8_t>(buffer).first(1));
        };
    }
    if (mode == "zero") source.size = 0;
    if (mode == "too-large") source.size = (8ull << 30) + 1;
    if (mode == "no-reader") source.read = {};
    bool refused = false;
    Hash result{};
    try { result = source_hash(source); }
    catch (const std::runtime_error &) { refused = true; }
    if (mode != "scan" && mode != "positioned") {
        if (!refused || (mode != "read-failure" && positioned)) throw std::runtime_error("invalid scan accepted or silently retried");
        std::cout << mode << " refused without fallback\n"; return 0;
    }
    if (refused || result != expected || (mode == "scan" && (scans != 1 || positioned)))
        throw std::runtime_error("source digest/count/reader mismatch");
    if (source_hash(source) != expected) throw std::runtime_error("valid repeat changed digest");
    bytes.back() ^= 1;
    if (source_hash(source) == expected) throw std::runtime_error("same-size mutation reused a trusted digest");
    std::cout << mode << " PASS full SHA, fresh repeat, same-size corruption detected\n";
    return 0;
} catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
