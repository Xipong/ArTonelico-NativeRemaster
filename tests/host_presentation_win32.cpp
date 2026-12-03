// NO GAME. Run the exact host scheduling functions on an owned SDL window.
// The WGPU endpoints are controlled here. Production submit/ACK and real
// GPU pixels are checked separately by the GPU fixture and Windows PLAYER.
#define wmain old_input_wmain
#include "desktop_input_win32.cpp"
#undef wmain
#include "presentation.hpp"
#include "stretch.hpp"
#include "ps2/at1_tail_trace.hpp"
#include "ps2/system.hpp"
#include "render/gpu/gpu.hpp"
#include <psapi.h>
#include <thread>

namespace {
SDL_Window *g_window=nullptr;
bool g_menu_redraw=false,g_scheduled_gpu=false,g_gpu_present=true;
bool available=false, pending_capture=false, surface_ok=true, needs_present=false, repeat_due=true;
unsigned attempts=0, suspended=0;
std::string g_speed_title,g_notice_text,g_game_title;
ps2sound::SoundPipe *g_pipe=nullptr;
}
namespace ps2 {
Options g_options;
std::uint32_t picture_frame(){return 0;}
double gpu_busy_ms(){return 0;}
namespace renderer::gpu {
bool prepare_scheduled_source_drawable(){return false;}
bool scheduled_picture_available(){return available;}
bool scheduled_picture_needs_present(){return needs_present;}
bool scheduled_repeat_due(){return repeat_due;}
bool capture_source_pending(){return pending_capture;}
void suspend_presentation(){++suspended;pending_capture=false;}
bool present_again(){
    ++attempts;
    if (!available || !host_presentation::boundary.begin()) return false;
    host_presentation::boundary.completed(surface_ok);
    return surface_ok;
}
bool present_overlay_change(){return present_again();}
ScheduledMotionPair scheduled_motion_pair(){return {};}
PresentationClock::time_point scheduled_source_deadline(){return {};}
PictureAdmission present_scheduled_picture(bool allow_idle_repeat,bool redraw,const ScheduledMotionSlot *slot){
    if (slot || !(redraw || needs_present || (allow_idle_repeat && repeat_due))) return PictureAdmission::no_work;
    return present_again() ? PictureAdmission::completed : PictureAdmission::rejected;
}
}
}
namespace {
#include "window_boundary_slice.hpp"
}
void presentation_cases() {
    namespace hp=host_presentation;
    int limit=-1;
    check(hp::parse_limit(nullptr,limit)&&limit==60,"presentation_default_60");
    for(int n:{0,30,60,90,120,144,165,240,1000,1001,2147483647})check(hp::parse_limit(std::to_string(n).c_str(),limit)&&limit==n,"all_frontend_rates_have_exact_host_consumer");
    for(const char *bad:{"","-1","+60","60.0"," 60","60 ","2147483648","999999999999999999"})check(!hp::parse_limit(bad,limit),"invalid_FPS_refused_before_window_creation");
    using namespace std::chrono;
    const hp::Clock::time_point zero{};
    hp::Boundary boundary;boundary.configure(30);
    check(boundary.begin(zero),"first_surface_present_admitted");boundary.completed(true,zero);
    check(!boundary.begin(zero+milliseconds(10))&&boundary.snapshot().presents==1,"capped_request_never_counts_as_present");
    check(boundary.begin(zero+milliseconds(34)),"next_30Hz_surface_slot_admitted");boundary.completed(false,zero+milliseconds(34));
    check(boundary.snapshot().presents==1&&boundary.snapshot().failed==1,"failed_surface_result_not_reported_as_FPS");
    check(boundary.begin(zero+seconds(2))&&!boundary.begin(zero+seconds(2)),"long_stall_does_not_accumulate_unbounded_catchup_burst");
    hp::Boundary source;source.configure(120);
    for(int i=0;i<60;++i){source.ee_vblank();auto now=zero+nanoseconds(std::int64_t(i)*1000000000/60);if(source.begin(now))source.completed(true,now);}
    check(source.snapshot().ee==60&&source.snapshot().presents==60,"120_cap_does_not_invent_120_animation_frames_from_60_sources");
    hp::Boundary jitter;jitter.configure(60);
    for(int i=0;i<600;++i){auto now=zero+nanoseconds(std::int64_t(i)*16500000);if(jitter.begin(now))jitter.completed(true,now);}
    check(jitter.snapshot().presents>=590&&jitter.snapshot().presents<=595,"deadline_phase_absorbs_small_60Hz_source_jitter_without_halving_FPS");
    hp::Boundary concurrent;concurrent.configure(0);
    std::thread producer([&]{for(int i=0;i<10000;++i){concurrent.ee_vblank();concurrent.completed((i%4)!=0);}});
    bool coherent=true;for(int i=0;i<10000;++i){const auto s=concurrent.snapshot();coherent=coherent&&s.presents+s.failed<=10000;}
    producer.join();check(coherent,"thread_safe_completion_snapshot");
    check(concurrent.snapshot().ee==10000&&concurrent.snapshot().presents==7500&&concurrent.snapshot().failed==2500,"EE_and_actual_present_producers_count_independently");
    hp::Boundary timing;timing.configure(0);
    for(int i=0;i<10;++i)timing.completed(true,zero+milliseconds(i*20));
    const auto times=timing.snapshot();
    check(times.intervals==9&&times.p95_ms==20&&times.max_ms==20&&times.interval_ms==180,"bounded_successful_present_interval_mean_p95_max");
    // Real SDL visibility selects the production WGPU scheduling branch.
    Harness h;
    g_window=h.window;
    SDL_ShowWindow(h.window);
    g_scheduled_gpu=true;
    g_menu_redraw=true;
    const auto initial=hp::boundary.snapshot();
    hp::boundary.configure(1);
    service_gpu_presentation();
    check(attempts==0 && presentation_wait_timeout()==4,"no_source_no_busy_pump");
    available=true;
    menu_show_again();
    check(attempts==0 && g_menu_redraw,"scheduled_pump_owns_menu_redraw");
    service_gpu_presentation();
    check(attempts==1 && !g_menu_redraw && hp::boundary.snapshot().presents==initial.presents+1,"source_present_commits_redraw");
    g_menu_redraw=true;
    service_gpu_presentation();
    check(attempts==1 && g_menu_redraw,"future_deadline_does_not_queue_present");
    hp::boundary.configure(0);
    surface_ok=false;
    service_gpu_presentation();
    check(attempts==2 && g_menu_redraw && hp::boundary.snapshot().failed==initial.failed+1,"surface_failure_does_not_commit_redraw");
    surface_ok=true;
    service_gpu_presentation();
    check(attempts==3 && !g_menu_redraw,"retry_retained_picture_without_new_source");
    pending_capture=true;
    check(capture_holds_source(),"capture_holds_source_on_scheduled_owner");
    SDL_HideWindow(h.window);
    service_gpu_presentation();
    check(attempts==3 && suspended==1 && !capture_holds_source() && presentation_wait_timeout()==4,"hidden_surface_suspends_without_present_or_capture_hold");
    SDL_ShowWindow(h.window);
    g_scheduled_gpu=false;
    pending_capture=true;
    check(!capture_holds_source(),"unscheduled_capture_does_not_hold_scheduler");
    service_gpu_presentation();
    check(attempts==3,"unscheduled_surface_does_not_run_timer_present");
    g_menu_redraw=true;menu_show_again();
    check(attempts==4 && !g_menu_redraw,"unscheduled_menu_uses_the_same_gpu_presenter");
    g_scheduled_gpu=true;
    service_gpu_presentation(false);
    check(attempts==4,"source_backlog_defers_an_unchanged_picture");
    needs_present=true;
    service_gpu_presentation(false);
    check(attempts==5,"source_backlog_does_not_defer_a_first_present");
    needs_present=false;g_menu_redraw=true;
    service_gpu_presentation(false);
    check(attempts==6 && !g_menu_redraw,"source_backlog_does_not_defer_a_menu_redraw");
    service_gpu_presentation();
    check(attempts==7,"idle_scheduler_still_repeats_an_unchanged_picture");
    repeat_due=false;
    service_gpu_presentation();
    check(attempts==7 && presentation_wait_timeout()==4,"deferred duplicate waits for source work instead of polling the cap");
    needs_present=true;
    service_gpu_presentation();
    check(attempts==8,"fresh source and urgent redraw ignore the identical-picture grace period");
    show_speed();
    for(int i=0;i<60;++i)hp::boundary.ee_vblank();
    SDL_Delay(1010);show_speed();
    const std::string title=SDL_GetWindowTitle(h.window);
    check(title.find("EE/vblank ")!=std::string::npos && title.find(" Hz | present 0.0 FPS")!=std::string::npos &&
          title.find("GPU-time est ")!=std::string::npos,"actual_window_title_separates_ee_present_gpu_time");
    g_window=nullptr;
}
int presentation_worker(const wchar_t *report) {
    std::string failure;try{presentation_cases();}catch(const std::exception &e){failure=e.what();}
    auto *f=_wfopen(report,L"wb");if(!f)return 7;
    std::fprintf(f,"{\"status\":\"%s\",\"game_launched\":false,\"boundary\":\"production WGPU host pump with controlled surface outcomes\",\"checks\":%zu,\"cases\":[",failure.empty()?"passed":"failed",passed.size());
    for(std::size_t i=0;i<passed.size();++i) std::fprintf(f,"%s\"%s\"",i?",":"",passed[i].c_str());
    std::fprintf(f,"],\"failure\":\"%s\"}\n",failure.c_str());std::fclose(f);return failure.empty()?0:1;
}
int wmain(int argc,wchar_t **argv) {
    if(argc==3&&std::wstring(argv[1])==L"--worker")return presentation_worker(argv[2]);if(argc!=2)return 2;
    wchar_t self[32768]{};if(!GetModuleFileNameW(nullptr,self,32768))return 3;
    auto name=L"ArTonelicoPresent_"+std::to_wstring(GetCurrentProcessId());HDESK desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);if(!desktop)return 4;
    std::wstring desk=L"WinSta0\\"+name,command=L"\""+std::wstring(self)+L"\" --worker \""+argv[1]+L"\"";
    STARTUPINFOW si{};si.cb=sizeof si;si.lpDesktop=desk.data();PROCESS_INFORMATION pi{};
    if(!CreateProcessW(self,command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi)){CloseDesktop(desktop);return 5;}
    CloseHandle(pi.hThread);DWORD code=6;if(WaitForSingleObject(pi.hProcess,30000)==WAIT_OBJECT_0)GetExitCodeProcess(pi.hProcess,&code);else{TerminateProcess(pi.hProcess,6);WaitForSingleObject(pi.hProcess,3000);}
    CloseHandle(pi.hProcess);CloseDesktop(desktop);return int(code);
}
