#include "crash.hpp"
#include "ps2/crash.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string_view>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace {

LPTOP_LEVEL_EXCEPTION_FILTER filter;
LONG nested_result = EXCEPTION_EXECUTE_HANDLER;
std::atomic<bool> original_reported{false};

void check_report(bool crashed, const char *report, std::size_t length) {
    const std::string_view text(report, length);
    original_reported.store(crashed &&
        text.find("[crash] original failure: access violation reading address 0x1234") != text.npos &&
        text.find("[crash] the program crashed: access violation reading address 0x1234") != text.npos &&
        text.find("[crash] thread: not named by us") != text.npos, std::memory_order_release);
}

DWORD WINAPI faulting_thread(void *) {
    CONTEXT context{};
    RtlCaptureContext(&context);
    EXCEPTION_RECORD fault{};
    fault.ExceptionCode = EXCEPTION_ACCESS_VIOLATION;
    fault.ExceptionAddress = reinterpret_cast<void *>(context.Rip);
    fault.NumberParameters = 2;
    fault.ExceptionInformation[1] = 0x1234;
    EXCEPTION_POINTERS info{&fault, &context};
    return filter(&info) == EXCEPTION_CONTINUE_SEARCH && nested_result == EXCEPTION_CONTINUE_SEARCH &&
           original_reported.load(std::memory_order_acquire) ? 0 : 1;
}

}  // namespace

namespace ps2::crash {

void set_thread_hook(void (*)()) {}
const char *thread_name() { return nullptr; }
Where where() {
    // Re-enter the actual exception filter while the first caller is preparing its report.
    CONTEXT context{};
    RtlCaptureContext(&context);
    EXCEPTION_RECORD fault{};
    fault.ExceptionCode = EXCEPTION_ILLEGAL_INSTRUCTION;
    fault.ExceptionAddress = reinterpret_cast<void *>(context.Rip);
    EXCEPTION_POINTERS info{&fault, &context};
    nested_result = filter(&info);
    return {};
}

}  // namespace ps2::crash

int main() {
    crash::install(check_report);
    filter = SetUnhandledExceptionFilter(nullptr);
    if (!filter) return 1;
    SetUnhandledExceptionFilter(filter);
    HANDLE thread = CreateThread(nullptr, 0, faulting_thread, nullptr, 0, nullptr);
    if (!thread) return 1;
    // A reentrant crash must not wait for the report it is itself preparing.
    if (WaitForSingleObject(thread, 5000) != WAIT_OBJECT_0) {
        std::fputs("crash reporter waited on its own thread\n", stderr);
        std::_Exit(1);
    }
    DWORD result = 1;
    const bool finished = GetExitCodeThread(thread, &result);
    CloseHandle(thread);
    return finished && result == 0 ? 0 : 1;
}
