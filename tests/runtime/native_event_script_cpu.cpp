#include "at1_event_script.hpp"
#include "at1_event_vm.hpp"
#include "ps2/disc.hpp"
#include "ps2/generated.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
alignas(16) std::uint8_t g_spr[kScratchpadSize]{};
#define LOAD(N, T) T slow_ld##N(std::uint32_t) { throw std::runtime_error("unexpected IO load"); }
LOAD(8, std::uint8_t) LOAD(16, std::uint16_t) LOAD(32, std::uint32_t) LOAD(64, std::uint64_t)
#undef LOAD
#define STORE(N, T) void slow_st##N(std::uint32_t, T) { throw std::runtime_error("unexpected IO store"); }
STORE(8, std::uint8_t) STORE(16, std::uint16_t) STORE(32, std::uint32_t) STORE(64, std::uint64_t)
#undef STORE
bool preempt(Cpu &) { throw std::runtime_error("unexpected preemption"); }
void at1_event_vm::publish_labels(std::uint32_t, const ::at1::event::LabelIndex &) {
    throw std::runtime_error("unexpected event link during resource loading");
}
} // namespace ps2

namespace {
using namespace ps2;
constexpr unsigned raw = 0x1001000, descriptor = 0x1201000, records = 0x1301000, frame = 0x1401000;
constexpr unsigned capacity = 400, record_bytes = 24, descriptor_bytes = 818, frame_bytes = 304;
constexpr unsigned guard = 16, return_pc = 0x195dd0;
std::string current_path;
std::vector<std::uint8_t> payload;
unsigned current_id{};
std::uint64_t mount{};

void check(bool result, const char *message) {
    if (!result) throw std::runtime_error(message);
}

void seed(std::uint32_t start, unsigned bytes) {
    for (unsigned i = 0; i < bytes + guard * 2; ++i)
        g_ram[start - guard + i] = static_cast<std::uint8_t>(0xa5 + i * 17);
}

Cpu prepare() {
    seed(raw, payload.size());
    seed(descriptor, descriptor_bytes);
    seed(records, capacity * record_bytes);
    seed(frame, frame_bytes);
    st32(descriptor + 4, records);
    Cpu cpu{};
    cpu.r[4].w[0] = current_id;
    cpu.r[16].w[0] = raw;
    cpu.r[18].w[0] = descriptor;
    cpu.r[29].w[0] = frame;
    cpu.pc = return_pc;
    cpu.budget = 10'000'000;
    return cpu;
}

void original_parser(Cpu &c) {
#include "retail_event_parser.inc"
}

struct Snapshot {
    std::vector<std::uint8_t> data;
    explicit Snapshot(std::uint32_t start, unsigned size)
        : data(g_ram + start - guard, g_ram + start + size + guard) {}
    void compare(std::uint32_t start, const char *region) const {
        const auto miss = std::mismatch(data.begin(), data.end(), g_ram + start - guard);
        if (miss.first != data.end()) {
            const auto offset = (miss.first - data.begin()) - guard;
            throw std::runtime_error(std::string(region) + " byte mismatch at offset " +
                                     std::to_string(offset) + " expected " +
                                     std::to_string(*miss.first) + " got " + std::to_string(*miss.second));
        }
    }
};

struct Counts {
    std::uint64_t file_bytes = 0, lines = 0, stream_words = 0, groups = 0, choices = 0;
    unsigned max_lines = 0, max_groups = 0, max_options = 0;
} counts;

void compare_event(const std::filesystem::path &root, unsigned id) {
    current_id = id;
    current_path = "Event/" + std::to_string(id) + ".evd";
    std::ifstream input(root / (std::to_string(id) + ".evd"), std::ios::binary);
    if (!input) throw std::runtime_error("missing installed event");
    payload.assign(std::istreambuf_iterator<char>(input), {});
    check(payload.size() >= 16 && payload.size() < (1u << 20), "invalid fixture extent");

    auto query = prepare();
    query.pc = 0x195d4c;
    query.r[4].d[0] = id;
    query.r[31].w[0] = return_pc;
    unsigned captured=0;
    constexpr auto unrelated=kRamSize-32;
    defer_ram_write(unrelated,1,[&](std::uint8_t *out) {*out=0x5a;++captured;});
    at1_event::size(query);
    check(captured==0,"event catalog observed an unrelated framebuffer while reading opcode widths");
    check(ld8(unrelated)==0x5a && captured==1,"event read lost an unrelated deferred write");
    check(query.r[2].d[0] == payload.size() && query.pc == return_pc, "native size/return ABI drift");

    auto original = prepare();
    // Original file reader and memcpy have completed when 0x195dd0 runs.
    std::memcpy(g_ram + raw, payload.data(), payload.size());
    original_parser(original);
    check(original.pc == 0x196014, "original parser did not reach the continuation");
    check(original.r[17].w[0] == raw + payload.size(), "original parser did not consume the complete EVD");

    if (id == 433) {
        const auto words = ld32(descriptor + 8);
        check(ld32(words + 43 * 4) == 0x7ffff084 && ld32(words + 44 * 4) == std::uint32_t(-5) &&
              ld32(words + 45 * 4) == 15 && ld32(words + 46 * 4) == 20 && ld32(words + 47 * 4) == 0x7ffff0ac,
              "expected original power-plant refusal's relative jump");
        // Only the target and relative/absolute addressing mode may change.
        st32(words + 44 * 4, 270);
        st32(words + 45 * 4, 230);
        st32(words + 46 * 4, 40);
        st32(words + 47 * 4, 0x7ffff0b1);
    }
    Snapshot bytes(raw, payload.size()), desc(descriptor, descriptor_bytes);
    Snapshot lines(records, capacity * record_bytes);
    auto native = prepare();
    Snapshot stack(frame, frame_bytes);
    check(at1_event::load(native), "native event load failed");
    bytes.compare(raw, "raw source");
    desc.compare(descriptor, "descriptor");
    lines.compare(records, "dialogue record storage");
    stack.compare(frame, "caller stack");

    counts.file_bytes += payload.size();
    const auto line_count = ld32(descriptor);
    const unsigned group_count = ld16(descriptor + 816);
    counts.lines += line_count;
    counts.groups += group_count;
    counts.max_lines = std::max(counts.max_lines, line_count);
    counts.max_groups = std::max(counts.max_groups, group_count);
    for (auto field : {8u, 12u}) {
        const auto start = ld32(descriptor + field);
        check(start >= raw + 4 && start <= raw + payload.size(), "command pointer outside raw source");
        const auto words = ld32(start - 4);
        check(words <= (raw + payload.size() - start) / 4, "command extent outside raw source");
        counts.stream_words += words;
    }
    for (unsigned group = 0; group < group_count; ++group) {
        unsigned options = 0;
        while (options < 10 && ld32(descriptor + 16 + (group * 10 + options) * 4)) ++options;
        check(options < 10, "missing choice terminator");
        counts.choices += options;
        counts.max_options = std::max(counts.max_options, options);
    }
}

void malformed_cases() {
    current_path = "Event/0.evd";
    current_id = 0;
    for (const auto &bad : std::vector<std::vector<std::uint8_t>>{
             {0, 0, 0}, {0xff, 0xff, 0xff, 0xff}, std::vector<std::uint8_t>(17),
             {0, 0, 0, 0, 0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 0}}) {
        ++mount;
        payload = bad;
        auto cpu = prepare();
        Snapshot bytes(raw, payload.size()), desc(descriptor, descriptor_bytes);
        Snapshot lines(records, capacity * record_bytes), stack(frame, frame_bytes);
        bool rejected = false;
        try { (void)at1_event::load(cpu); }
        catch (const std::runtime_error &) { rejected = true; }
        check(rejected, "malformed EVD accepted");
        bytes.compare(raw, "malformed raw source");
        desc.compare(descriptor, "malformed descriptor");
        lines.compare(records, "malformed record storage");
        stack.compare(frame, "malformed caller stack");
    }
    ++mount;
    payload = {0, 0, 0, 0, 1, 0, 0, 0, 0x3f, 0xf0, 0xff, 0x7f,
               1, 0, 0, 0, 0x3f, 0xf0, 0xff, 0x7f, 0, 0, 0, 0};
    auto cpu = prepare();
    Snapshot bytes(raw, payload.size()), desc(descriptor, descriptor_bytes);
    Snapshot lines(records, capacity * record_bytes), stack(frame, frame_bytes);
    cpu.r[16].w[0] = frame;
    check(!at1_event::load(cpu), "overlapping frame and payload accepted");
    bytes.compare(raw, "refused raw source");
    desc.compare(descriptor, "refused descriptor");
    lines.compare(records, "refused record storage");
    stack.compare(frame, "refused caller stack");
}

} // namespace

std::uint64_t ps2::disc::mount_revision() { return mount; }

ps2::disc::AssetBytes ps2::disc::named_resource(std::string_view path, std::size_t limit) {
    if (path != current_path || payload.empty() || payload.size() > limit) return {};
    return std::make_shared<const std::vector<std::uint8_t>>(payload);
}

int main(int argc, char **argv) {
    try {
        check(argc == 4, "expected retail ELF, event directory and file count");
        const unsigned event_count = std::stoul(argv[3]);
        std::ifstream input(argv[1], std::ios::binary);
        const std::vector<std::uint8_t> elf(std::istreambuf_iterator<char>(input), {});
        check(elf.size() == 9974324, "wrong ELF extent");
        std::memcpy(g_ram + 0x100000, elf.data() + 0x1000, 9938616);
        for (unsigned id = 0; id < event_count; ++id) compare_event(argv[2], id);
        malformed_cases();
        std::cout << "EVD differential PASS files=" << event_count << " bytes=" << counts.file_bytes
                  << " dialogues=" << counts.lines << " stream_words=" << counts.stream_words
                  << " choice_groups=" << counts.groups << " choices=" << counts.choices
                  << " max_dialogues=" << counts.max_lines << " max_groups=" << counts.max_groups
                  << " max_choices=" << counts.max_options << '\n';
    } catch (const std::exception &error) {
        std::cerr << current_path << ": " << error.what() << '\n';
        return 1;
    }
}
