#include <windows.h>
#include <evntrace.h>
#include <cstddef>
#include <cstdio>
#include <cwchar>

// Poll a caller-owned ETW session. This program never changes the session.
struct QueryBuffer {
    EVENT_TRACE_PROPERTIES properties{};
    wchar_t session[256]{};
    wchar_t file[512]{};
};

int wmain(int argc, wchar_t **argv) {
    wchar_t *end{};
    const long seconds=argc==3 ? std::wcstol(argv[2],&end,10) : 0;
    LARGE_INTEGER frequency{}, start{}, stamp{};
    if (seconds<1 || seconds>1200 || *end || !QueryPerformanceFrequency(&frequency) ||
        !QueryPerformanceCounter(&start)) {
        std::fputs("usage: etw_session_loss SESSION SECONDS\n",stderr);
        return 1;
    }
    const auto limit=start.QuadPart+seconds*frequency.QuadPart;
    std::puts("qpc,status,events_lost,logging_buffers_lost,realtime_buffers_lost");
    bool seen=false;
    do {
        QueryBuffer buffer;
        buffer.properties.Wnode.BufferSize=sizeof(buffer);
        buffer.properties.LoggerNameOffset=offsetof(QueryBuffer,session);
        buffer.properties.LogFileNameOffset=offsetof(QueryBuffer,file);
        const auto status=ControlTraceW(0,argv[1],&buffer.properties,EVENT_TRACE_CONTROL_QUERY);
        if (!QueryPerformanceCounter(&stamp)) return 3;
        std::printf("%lld,%lu,%lu,%lu,%lu\n",stamp.QuadPart,status,buffer.properties.EventsLost,
                    buffer.properties.LogBuffersLost,buffer.properties.RealTimeBuffersLost);
        std::fflush(stdout);
        if (seen && status==ERROR_WMI_INSTANCE_NOT_FOUND) return 0;
        seen|=status==ERROR_SUCCESS;
        Sleep(500);
    } while (stamp.QuadPart<limit);
    return seen ? 0 : 2;
}
