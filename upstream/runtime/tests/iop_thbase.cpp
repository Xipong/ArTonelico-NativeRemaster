// Link the thread and semaphore imports used by retail IRX, then run blocking callers in IOP threads.
#include "iop_module_fixture.hpp"
#include "iop/kernel.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>

namespace {
namespace iop = ps2::iop;
namespace kernel = ps2::iop::kernel;

int failed = 0, checks = 0;
void check(bool ok, const char *message) {
    ++checks;
    if (!ok) { ++failed; std::fprintf(stderr, "FAIL: %s\n", message); }
}
void check_eq(std::int64_t got, std::int64_t want, const char *message) {
    ++checks;
    if (got != want) { ++failed; std::fprintf(stderr, "FAIL: %s (got %lld, want %lld)\n", message, static_cast<long long>(got), static_cast<long long>(want)); }
}

// Import tables inside the loaded image: thbase at 0x000, thsemap at 0x100. Code: 0x1E0 is the module start (jr ra).
const std::vector<unsigned> kThbase{6, 10, 22, 24, 26, 33};
const std::vector<unsigned> kThsemap{4, 6, 8};

std::vector<std::uint8_t> module() {
    const iop_fixture::Imports imports[]{{0, "thbase", kThbase}, {0x100, "thsemap", kThsemap}};
    return iop_fixture::module(0x200, 0x1E0, imports);
}

std::map<unsigned, std::uint32_t> g_thbase, g_thsemap;
std::uint32_t g_base = 0, g_scratch = 0;

std::uint32_t call(std::map<unsigned, std::uint32_t> &library, unsigned index, std::uint32_t a0 = 0, std::uint32_t a1 = 0, std::uint32_t a2 = 0, std::uint32_t a3 = 0) {
    iop::Cpu c{};
    c.r[4] = a0; c.r[5] = a1; c.r[6] = a2; c.r[7] = a3;
    iop::call_hle(c, library.at(index));
    return c.r[2];
}
std::int32_t th(unsigned index, std::uint32_t a0 = 0, std::uint32_t a1 = 0, std::uint32_t a2 = 0, std::uint32_t a3 = 0) {
    return static_cast<std::int32_t>(call(g_thbase, index, a0, a1, a2, a3));
}
std::uint32_t stub_address(const std::vector<unsigned> &list, unsigned index, std::uint32_t table_at) {
    const auto it = std::find(list.begin(), list.end(), index);
    return g_base + table_at + 0x14 + static_cast<std::uint32_t>(it - list.begin()) * 8;
}
int status(int id) { return kernel::thread(id)->status; }
void run() { iop::run(65536); }

}  // namespace

int main() {
    iop::reset();
    const int module_id = iop::load_module_buffer(module(), "thbase-test.irx", "");
    check(module_id > 0, "synthetic IOP module loads");
    if (module_id <= 0) return 1;
    g_base = kernel::modules().at(module_id).base;
    for (unsigned index : kThbase) {
        const std::uint32_t op = iop::ram32(stub_address(kThbase, index, 0));
        check(op >> 26 == iop::kHleOpcode, "thbase import links to an HLE function");
        g_thbase[index] = op & 0x03FFFFFFu;
    }
    for (unsigned index : kThsemap) g_thsemap[index] = iop::ram32(stub_address(kThsemap, index, 0x100)) & 0x03FFFFFFu;
    run();  // finish the module's start thread
    g_scratch = kernel::alloc(0x1000);

    const int S = kernel::create_thread(stub_address(kThbase, 24, 0), 0x1000, 10, 0, 0, 0);
    kernel::start_thread(S, 0);
    run();
    check_eq(status(S), kernel::kWait, "thread S sleeps");
    check_eq(th(22, S, g_scratch), 0, "ReferThreadStatus");
    check_eq(iop::ram32(g_scratch + 36), 1, "ReferThreadStatus: wait type SLEEP");
    check_eq(th(26, S), 0, "iWakeupThread releases the sleeper");
    run();
    check_eq(status(S), kernel::kDormant, "the sleeper returns after waking");

    // Each run advances ~222 us. The 300 us timer from the old execution
    // expires during the second run, well before the restarted thread is due.
    const int delayed = kernel::create_thread(stub_address(kThbase, 33, 0), 0x1000, 10, 0, 0, 0);
    kernel::start_thread(delayed, 300);
    run();
    check_eq(status(delayed), kernel::kWait, "first delay is pending");
    check_eq(th(10, delayed), 0, "terminate a delayed thread");
    check_eq(th(6, delayed, 600), 0, "restart with a longer delay");
    run();
    check_eq(status(delayed), kernel::kWait, "an older delay cannot wake the new execution");
    run();
    run();
    check_eq(status(delayed), kernel::kDormant, "the current delay returns once");

    iop::set_ram32(g_scratch + 12, 1);
    iop::set_ram32(g_scratch + 8, 0);
    const auto sema = call(g_thsemap, 4, g_scratch);
    const auto waiter = kernel::create_thread(stub_address(kThsemap, 8, 0x100), 0x1000, 10, 0, 0, 0);
    kernel::start_thread(waiter, sema);
    run();
    check_eq(th(22, waiter, g_scratch), 0, "ReferThreadStatus on a semaphore waiter");
    check_eq(iop::ram32(g_scratch + 36), 3, "wait type SEMA");
    check_eq(iop::ram32(g_scratch + 40), sema, "wait id identifies the semaphore");
    check_eq(call(g_thsemap, 6, sema), 0, "SignalSema releases the waiter");
    run();
    check_eq(status(waiter), kernel::kDormant, "the semaphore waiter returns");
    check_eq(th(6, waiter, sema), 0, "start a second wait");
    run();
    check_eq(status(waiter), kernel::kWait, "no token before termination");
    check_eq(th(10, waiter), 0, "terminate a semaphore waiter");
    check_eq(call(g_thsemap, 6, sema), 0, "signal after termination retains one token");
    check_eq(th(6, waiter, sema), 0, "restart the waiter");
    run();
    check_eq(status(waiter), kernel::kDormant, "restarted thread consumes the retained token");

    std::printf("thbase: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
