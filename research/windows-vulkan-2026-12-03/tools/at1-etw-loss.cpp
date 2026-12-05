#include <windows.h>
#include <evntrace.h>
#include <cstddef>
#include <cstdio>
#include <cwchar>

struct TraceQuery {
    EVENT_TRACE_PROPERTIES properties{};
    wchar_t session[256]{};
    wchar_t filename[512]{};
};

int wmain(int argc, wchar_t **argv) {
    if (argc != 3) return 1;
    wchar_t *end = nullptr;
    const auto seconds = std::wcstol(argv[2], &end, 10);
    LARGE_INTEGER frequency{}, start{}, stamp{};
    if (*end || seconds < 1 || seconds > 1200 || !QueryPerformanceFrequency(&frequency) ||
        !QueryPerformanceCounter(&start)) return 1;

    const auto limit = start.QuadPart + seconds * frequency.QuadPart;
    std::puts("qpc,status,events_lost,logging_buffers_lost,realtime_buffers_lost,buffers_written");
    bool seen = false;
    do {
        TraceQuery query{};
        query.properties.Wnode.BufferSize = sizeof(query);
        query.properties.LoggerNameOffset = offsetof(TraceQuery, session);
        query.properties.LogFileNameOffset = offsetof(TraceQuery, filename);
        const auto status = ControlTraceW(0, argv[1], &query.properties, EVENT_TRACE_CONTROL_QUERY);
        QueryPerformanceCounter(&stamp);
        std::printf("%lld,%lu,%lu,%lu,%lu,%lu\n", stamp.QuadPart, status, query.properties.EventsLost,
                    query.properties.LogBuffersLost, query.properties.RealTimeBuffersLost, query.properties.BuffersWritten);
        std::fflush(stdout);
        if (seen && status == ERROR_WMI_INSTANCE_NOT_FOUND) return 0;
        seen |= status == ERROR_SUCCESS;
        Sleep(500);
    } while (stamp.QuadPart < limit);
    return seen ? 0 : 2;
}
