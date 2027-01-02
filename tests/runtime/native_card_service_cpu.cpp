#include "../fixtures/ram_probe.hpp"
#include "at1_card_service.hpp"
#include "iop/sio2.hpp"
#include "iop/iop_hw.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>
#include <chrono>
#include <thread>

#ifdef AT1_CARD_MENU_WITNESS
#include "units.hpp"

namespace {
unsigned card_wait_callbacks;
}

namespace ps2 {
void call(Cpu &cpu, std::uint32_t target, std::uint32_t) {
    assert(target == 0x30c948);
    ++card_wait_callbacks;
    cpu.pc = cpu.r[31].w[0];
}

bool preempt(Cpu &) { std::abort(); } // The original invalid submit retries until preemption.
}
#endif

#define AT1_FIXTURE_ABORT_MMIO
#include "../fixtures/ee_ram_only.hpp"
namespace ps2 {
Options g_options;
namespace os {
// Keep a real writer in flight until the first nonblocking poll returns.
std::atomic<bool> hold_publication{};
void cut_before_publish_for_test() { hold_publication.wait(true); }
}
std::uint64_t frames_run() { return 0; }
namespace iop {
std::uint8_t read8(std::uint32_t) { std::abort(); }
void write8(std::uint32_t, std::uint8_t) { std::abort(); }
void hw::raise_interrupt(unsigned) { std::abort(); }
void hw::dma_done(unsigned) { std::abort(); }
}
std::uint64_t rtc_seconds() { return 1795776000; }
}

namespace {
using namespace ps2;
namespace game = at1_card_service;
namespace device = iop::sio2;
using game::Operation;
constexpr unsigned sp = 0x15000, gp = 0x21000, arguments = 0x25000, name_at = 0x26000, payload_at = 0x100000;
constexpr unsigned command = arguments + 20, result = arguments + 24;
constexpr auto status(unsigned value) { return static_cast<std::int32_t>(0x81010000u | value); }
constexpr char folder[] = "BISLPS-25604AT";
constexpr char gamefile[] = "BISLPS-25604AT/GAMEFILE";
constexpr char icon[] = "BISLPS-25604AT/stan.ico";
constexpr char iconsys[] = "BISLPS-25604AT/icon.sys";
constexpr char slots[] = "BISLPS-25604AT/BISLPS-25604AT";

// Save halfway through a serial request, then change its final byte after
// restoring. Both mode replies must arrive at the published byte offset.
void serial_mode_query() {
    constexpr unsigned data = 0x1f808260, reply = 0x1f808264;
    device::write(0x1f808268, 0xc);
    device::write(0x1f808200, (4u << 8) | (9u << 18));
    for (unsigned byte : {1u, 0x4cu, 0u}) device::write(data, byte);
    state::Writer partial;
    device::state(partial);
    for (unsigned selector : {0u, 1u}) {
        state::Reader saved(partial.out.data(), partial.out.size());
        device::state(saved);
        saved.require_end();
        device::write(data, selector);
        for (auto byte : {0xffu, 0x41u, 0x5au, 0u, 0u, 0u, selector ? 7u : 4u, 0u, 0u})
            assert(device::read(reply) == byte);
    }
    device::reset();
}

class Fixture {
public:
    Cpu cpu{};

    Fixture() {
        cpu.r[28].w[0] = gp;
        cpu.r[29].w[0] = sp;
        cpu.r[31].w[0] = 0xabc000;
        game::start(cpu);
        game::open(cpu);
        expect(0);
    }

    void expect(std::int32_t value) {
        assert(cpu.pc == cpu.r[31].w[0] && cpu.r[2].sd[0] == value);
    }

    void submit(Operation operation, unsigned arg1 = 0, unsigned arg2 = 0, unsigned arg3 = 0,
                unsigned arg4 = 0, unsigned arg5 = 0) {
        cpu.r[4].w[0] = 0;
        cpu.r[5].w[0] = arg1;
        cpu.r[6].w[0] = arg2;
        cpu.r[7].w[0] = arg3;
        cpu.r[8].w[0] = arg4;
        cpu.r[9].w[0] = arg5;
        game::submit(cpu, operation);
        expect(0);
    }

    std::int32_t poll(std::int32_t expected) {
        cpu.r[4].w[0] = 1;
        cpu.r[5].w[0] = command;
        cpu.r[6].w[0] = result;
        game::poll(cpu);
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        // Nonblocking save polls may complete on a later frame.
        while(expected==1 && cpu.r[2].sd[0]==0 && std::chrono::steady_clock::now()<deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            game::poll(cpu);
        }
        expect(expected);
        return static_cast<std::int32_t>(ld32(result));
    }

    void path(const char *text) { copy_to_ram(name_at, text, std::strlen(text) + 1); }
};

std::vector<std::uint8_t> disk_image(const char *file) {
    std::ifstream input(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}


}

int main(int argc, char **argv) {
    assert(argc == 3);
    const bool retail = std::string_view(argv[2]) == "retail";
    g_options.memcard_path = argv[1];
    device::reset();
    serial_mode_query();
    Fixture test;
    assert(test.poll(-1) == 0);

    test.submit(Operation::info, arguments);
    assert(test.poll(1) == status(retail ? 0x9003 : 0x2f));
    assert(ld32(arguments) == 2 && ld32(arguments + 4) == unsigned{retail});
    bool output_joined=false;
    publish_ram_probe(arguments,4,[&](std::uint8_t *dst){std::memset(dst,0xcc,4);output_joined=true;});
    test.submit(Operation::info,arguments);
    assert(!output_joined); // validating an output address is not a read
    assert(test.poll(1)==(retail ? 0 : status(0x2f)));
    assert(ld32(arguments)==2 && !output_joined); // a full store supersedes the pending bytes
    if (!retail) {
        test.submit(Operation::format);
        assert(test.poll(1) == 0);
        test.path(folder);
        test.submit(Operation::mkdir, name_at);
        assert(test.poll(1) == 0);
        test.path(gamefile);
        test.submit(Operation::create, name_at);
        assert(test.poll(1) == 0);
    }
    test.path(gamefile);
    bool after_path_joined=false;
    constexpr unsigned after_path=name_at+sizeof gamefile;
    publish_ram_probe(after_path,1,[&](std::uint8_t *dst){*dst=123;after_path_joined=true;});
    test.submit(Operation::create, name_at);
    assert(test.poll(1) == status(0x11));
    assert(!after_path_joined);
    assert(*ram_access_range(after_path,1)==123 && after_path_joined);

    // Load menu presence probe (13B208 -> 13AE84 -> 351F38). The original
    // stack holds just one entry, while the result is in the count field.
    constexpr auto count_only = UINT32_MAX;
    constexpr auto directory_entry_size = 56;
    fill_ram(payload_at, 0x6a, directory_entry_size);
    for (const auto *name : {"/BISLPS-25604AT", "/BISLPS-NOT-PRESENT"}) {
        test.path(name);
        const bool present = std::strcmp(name, "/BISLPS-25604AT") == 0;
        st32(gp - 17264u, 0x30c948);
#ifdef AT1_CARD_MENU_WITNESS
        const auto callbacks_before = card_wait_callbacks;
        test.cpu.r[4].w[0] = 0;
        test.cpu.r[5].w[0] = name_at;
        test.cpu.budget = 5000;
        gen::unit_000E(test.cpu, 199, 0);
        test.expect(present);
        assert(card_wait_callbacks == callbacks_before + 1);
#endif
        st32(arguments, UINT32_MAX);
        test.submit(Operation::list, name_at, 0, count_only, payload_at, arguments);
        test.poll(0);
        assert(ld32(arguments) == UINT32_MAX);
        assert(test.poll(1) == 0);
        assert(ld32(arguments) == unsigned{present});
        assert(std::all_of(PS2_RAM + payload_at, PS2_RAM + payload_at + directory_entry_size,
                           [](auto byte) { return byte == 0x6a; }));
    }
    st32(gp - 17264u, 0);
    test.path("/BISLPS-25604AT/GAMEFILE");
    test.submit(Operation::list, name_at, 0, 1, payload_at, arguments);
    assert(test.poll(1) == 0 && ld32(arguments) == 1);
    assert(std::strcmp(reinterpret_cast<const char *>(PS2_RAM + payload_at + 24), "GAMEFILE") == 0);

    test.path("BISLPS-25604AT/*");
    test.submit(Operation::list, name_at, 2, 4, payload_at, arguments);
    assert(test.poll(1) == 0);
    assert(ld32(arguments) == (retail ? 4u : 1u));
    if (retail) {
        assert(std::strcmp(reinterpret_cast<const char *>(PS2_RAM + payload_at + 24), "icon.sys") == 0);
        assert(std::strcmp(reinterpret_cast<const char *>(PS2_RAM + payload_at + 3 * 56 + 24), "GAMEFILE") == 0);
    }

    test.path(gamefile);
    test.submit(Operation::stat, name_at, payload_at);
    assert(test.poll(1) == 0);
    assert(ld32(payload_at + 16) == (retail ? 341832u : 0u));
    assert(std::strcmp(reinterpret_cast<const char *>(PS2_RAM + payload_at + 24), "GAMEFILE") == 0);

    std::vector<std::uint8_t> original(retail ? 341832 : 0), icon_before(36280), icon_system(964), metadata(1434);
    if (retail) {
        assert(device::read_card_data(gamefile, 0, original).count == original.size());
        assert(device::read_card_data(icon, 0, icon_before).count == icon_before.size());
        assert(device::read_card_data(iconsys, 0, icon_system).count == icon_system.size());
        assert(device::read_card_data(slots, 0, metadata).count == metadata.size());
        test.submit(Operation::read, name_at, payload_at, 341820, 32);
        assert(test.poll(1) == 12);
        assert(std::equal(original.end() - 12, original.end(), PS2_RAM + payload_at));
    }
    test.submit(Operation::read, name_at, payload_at, static_cast<unsigned>(original.size() + 1), 32);
    assert(test.poll(1) == status(0x16));

    // Write proceeds after the authored wait callback gets its ordinary turn,
    // so the original on-disk card cannot reflect an unconsumed request.
    const auto on_disk_before = disk_image(argv[1]);
    std::array<std::uint8_t, 1400> bytes{};
    for (unsigned i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<std::uint8_t>(i * 83);
    const unsigned offset = retail ? 1017 : 0;
    copy_to_ram(payload_at, bytes.data(), bytes.size());
    st32(gp - 17264u, 0x30c948);
    test.submit(Operation::write, name_at, payload_at, offset, static_cast<unsigned>(bytes.size()));
    test.poll(0);
    assert(disk_image(argv[1]) == on_disk_before);
    ps2::state::Writer snapshot;
    game::state(snapshot);
    game::close(test.cpu);
    test.expect(0);
    test.poll(-1);
    assert(disk_image(argv[1]) == on_disk_before);
    game::reset();
    game::open(test.cpu);
    test.expect(status(0x8001));
    ps2::state::Reader restored(snapshot.out.data(),snapshot.out.size());
    game::state(restored);
    restored.require_end();
    assert(test.poll(1) == static_cast<std::int32_t>(bytes.size()));
    st32(gp - 17264u, 0);
    test.poll(-1);
    original.resize(std::max(original.size(), offset + bytes.size()));
    std::ranges::copy(bytes, original.begin() + offset);
    test.submit(Operation::read, name_at, payload_at, 0, 0);
    assert(test.poll(1) == static_cast<std::int32_t>(original.size()));
    assert(std::equal(original.begin(), original.end(), PS2_RAM + payload_at));

    std::vector<std::uint8_t> before, after;
    assert(device::card_image(before, true));
    assert(!device::card_differs(before));
    assert(device::card_differs(std::span(before).first(before.size()-1)));
    before.back() ^= 1;
    assert(device::card_differs(before));
    before.back() ^= 1;
    // The game's write completion means the actual card file is durable.
    assert(disk_image(argv[1])==before);
    const auto temp=std::filesystem::path(std::string(argv[1])+".tmp");
    assert(std::filesystem::create_directory(temp));
    st8(payload_at,static_cast<std::uint8_t>(original[0]^0xffu));
    test.submit(Operation::write,name_at,payload_at,0,1);
    assert(test.poll(1)==status(0x05));
    assert(ps2::memory_card_write_failed());
    assert(!ps2::flush_memory_card(false));
    assert(disk_image(argv[1])==before);
    assert(std::filesystem::remove(temp));
    test.submit(Operation::write,name_at,payload_at,0,1);
    assert(test.poll(1)==1);
    assert(!ps2::memory_card_write_failed() && ps2::flush_memory_card(false));
    assert(device::card_image(before,true) && disk_image(argv[1])==before);

    // Unlike the callback-only cancellation above, the first poll here has
    // already changed the mounted image. Closing must not lose the receipt.
    unsigned saved = 0;
    g_options.on_memcard_saved = [&] { ++saved; };
    st8(payload_at, original[0]);
    const auto begin_write = [&] {
        os::hold_publication = true;
        test.submit(Operation::write, name_at, payload_at, 0, 1);
        test.poll(0);
        os::hold_publication = false;
        os::hold_publication.notify_all();
    };
#ifdef _WIN32
    // An ordinary reader without FILE_SHARE_DELETE prevents atomic replacement.
    std::ifstream reader(argv[1], std::ios::binary);
    assert(reader);
    begin_write();
    game::close(test.cpu);
    test.expect(status(0x05));
    test.poll(-1);
    assert(!saved && ps2::memory_card_write_failed() && disk_image(argv[1]) == before);
    game::open(test.cpu);
    test.expect(0);
    // Saving a checkpoint must settle an applied write. Loading its receipt
    // after the lock is gone cannot turn an I/O failure into a second write.
    begin_write();
    ps2::state::Writer failed_write;
    game::state(failed_write);
    assert(test.poll(1) == status(0x05));
    reader.close();
    ps2::state::Reader failed_receipt(failed_write.out.data(),failed_write.out.size());
    game::state(failed_receipt);
    failed_receipt.require_end();
    assert(test.poll(1) == status(0x05));
    test.poll(-1);
    assert(!saved && disk_image(argv[1]) == before);
#endif
    begin_write();
    game::stop(test.cpu);
    test.expect(0);
    test.poll(-1);
    assert(saved == 1 && !ps2::memory_card_write_failed());
    g_options.on_memcard_saved = {};
    assert(device::card_image(after, true) && after != before && disk_image(argv[1]) == after);
    before.swap(after);
    game::start(test.cpu);
    game::open(test.cpu);
    test.expect(0);
    test.submit(Operation::write, name_at, payload_at, 0, 8192 * 1024);
    assert(test.poll(1) == status(0x1c));
    assert(device::card_image(after, true) && before == after);
    if (retail) {
        std::vector<std::uint8_t> untouched(icon_before.size());
        assert(device::read_card_data(icon, 0, untouched).count == untouched.size() && untouched == icon_before);
        untouched.resize(icon_system.size());
        assert(device::read_card_data(iconsys, 0, untouched).count == untouched.size() && untouched == icon_system);
        untouched.resize(metadata.size());
        assert(device::read_card_data(slots, 0, untouched).count == untouched.size() && untouched == metadata);
    }
    game::close(test.cpu);
    test.expect(0);
    assert(device::card_problem(after.data(), after.size()).empty());
    ps2::flush_memory_card(false);
    assert(disk_image(argv[1]) == after);
}
