// NO GAME. Compile exact byte-preserved window.cpp function slices emitted by
// the runner. COFF links resolve unused whole-window game symbols before GC;
// the slice avoids fake implementations of an entire unexecuted game runtime.
// Only picture identity/ACK and GPU-time producers below are fixtures.
#define wmain old_input_wmain
#include "desktop_input_win32.cpp"
#undef wmain
#include "presentation.hpp"
#include "quickmenu.hpp"
#include "stretch.hpp"
#include "ps2/system.hpp"
#include "ps2/native_pointer.hpp"
#include "ps2/native_video.hpp"
#include <psapi.h>
#include <array>
#include <thread>
#include <limits>

namespace {
std::uint32_t fixture_frame=701;
std::vector<std::pair<std::uint64_t,bool>> acknowledgements;
unsigned measured_requests=0;std::uint64_t measured_presents=0,measured_capped=0;double measured_seconds=0;
struct ScheduledMeasurement { int rate; unsigned sources; std::uint64_t presents; double wall, cpu; };
std::vector<ScheduledMeasurement> scheduled_measurements;
}
namespace ps2 {
Options g_options;
std::uint32_t picture_frame(){return fixture_frame;}
void native_pointer_presented(std::uint64_t frame,bool ok){acknowledgements.emplace_back(frame,ok);}
void native_pointer_presented(std::uint64_t frame,bool ok,bool){native_pointer_presented(frame,ok);}
double gpu_busy_ms(){return 0;}
}
namespace {
SDL_Window *g_window=nullptr;
SDL_Renderer *g_renderer=nullptr;
SDL_Texture *g_texture=nullptr,*g_menu_texture=nullptr;
std::uint32_t g_tex_w=0,g_tex_h=0;
bool g_overlay_on=false,g_menu_redraw=false,g_scheduled_sdl=false;
host_presentation::LatestPicture g_sdl_picture;
quickmenu::Picture g_menu_picture;
std::string g_speed_title,g_notice_text,g_game_title;
ps2sound::SoundPipe *g_pipe=nullptr;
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
    // The actual production show_pixels() -> SDL_RenderPresent, not a mock.
    Harness h;
    g_window=h.window;
    ps2::g_options.sync_pictures=true; // exact-current transfer contract used by the SDL window runtime
    g_renderer=SDL_CreateRenderer(h.window,-1,SDL_RENDERER_SOFTWARE);
    check(g_renderer!=nullptr,"actual_private_desktop_SDL_surface_renderer");
    hp::boundary.configure(30);
    std::array<std::uint32_t,16> pixels{};pixels.fill(0xff28a0e0);
    const auto initial=hp::boundary.snapshot();
    const auto start=hp::Clock::now();unsigned requests=0;
    do {fixture_frame=701+requests++;hp::boundary.ee_vblank();show_pixels(pixels.data(),4,4);SDL_Delay(1);}while(hp::Clock::now()-start<milliseconds(240));
    const auto after=hp::boundary.snapshot();
    const auto shown=after.presents-initial.presents, dropped=after.capped-initial.capped;
    measured_requests=requests;measured_presents=shown;measured_capped=dropped;
    measured_seconds=std::chrono::duration<double>(hp::Clock::now()-start).count();
    check(requests>30&&shown>=5&&shown<=9&&dropped>10,"real_SDL_present_calls_capped_while_source_EE_requests_continue");
    check(after.ee-initial.ee==requests&&acknowledgements.size()==requests,"every_source_request_retires_exactly_once_without_throttling_EE_fixture");
    std::size_t success=0,refused=0;
    bool exact=true;for(std::size_t i=0;i<acknowledgements.size();++i){exact=exact&&acknowledgements[i].first==701+i;if(acknowledgements[i].second)++success;else++refused;}
    check(exact,"exact_queued_native_pointer_frame_not_latest_EE_frame");
    check(success==shown&&refused==requests-shown,"never_ACK_true_for_skipped_SDL_present");
    hp::boundary.configure(1);const auto redraws=hp::boundary.snapshot().presents,acks=acknowledgements.size();
    g_menu_redraw=true;menu_show_again();
    g_menu_redraw=true;menu_show_again();
    check(g_menu_redraw&&hp::boundary.snapshot().presents==redraws+1,"capped_menu_redraw_stays_dirty_without_fabricated_present");
    hp::boundary.configure(0);menu_show_again();
    check(!g_menu_redraw&&hp::boundary.snapshot().presents==redraws+2&&acknowledgements.size()==acks,"dirty_menu_redraw_retries_without_game_frame_ACK");
    hp::boundary.configure(0);const auto before=hp::boundary.snapshot().presents;
    for(int i=0;i<12;++i){++fixture_frame;show_pixels(pixels.data(),4,4);}
    check(hp::boundary.snapshot().presents-before==12,"zero_limit_really_allows_every_native_SDL_presentation");
    const auto before_hidden=hp::boundary.snapshot().presents;
    SDL_HideWindow(h.window);++fixture_frame;show_pixels(pixels.data(),4,4);
    check(hp::boundary.snapshot().presents==before_hidden&&!acknowledgements.back().second,"hidden_window_never_ACKs_or_counts_unshown_image");
    SDL_ShowWindow(h.window);
    ps2::g_options.sync_pictures=false;++fixture_frame;show_pixels(pixels.data(),4,4);
    check(!acknowledgements.back().second,"unidentified_async_readback_can_never_ACK_current_pointer_snapshot");
    ps2::g_options.sync_pictures=true;
    show_speed(); // baseline, then real window header refresh while EE and present differ
    for(int i=0;i<60;++i)hp::boundary.ee_vblank();
    SDL_Delay(1010);show_speed();
    const std::string title=SDL_GetWindowTitle(h.window);
    check(title.find("EE/vblank ")!=std::string::npos&&title.find(" Hz | present 0.0 FPS")!=std::string::npos&&title.find("CPU ")!=std::string::npos&&title.find(" cores")!=std::string::npos&&title.find("GPU-time est ")!=std::string::npos,"actual_window_header_separates_EE_present_CPUcores_GPUtime_estimate");
    // Independent production source upload -> timer pump -> real SDL present.
    // A frame-ID fixture is not EE/SPU execution, and repeats are not animation.
    acknowledgements.clear();g_scheduled_sdl=true;hp::boundary.configure(0);
    const auto staged_before=hp::boundary.snapshot().presents;
    fixture_frame=3001;show_pixels(pixels.data(),4,4);
    fixture_frame=3002;show_pixels(pixels.data(),4,4);
    check(hp::boundary.snapshot().presents==staged_before&&acknowledgements==std::vector<std::pair<std::uint64_t,bool>>{{3001,false}},"source_upload_is_not_a_present_and_unseen_replacement_retires_only_old_token");
    fixture_frame=9999; // mutable/latest EE ID MUST NOT replace retained picture ID
    service_sdl_presentation();service_sdl_presentation();
    check(hp::boundary.snapshot().presents==staged_before+2&&acknowledgements==std::vector<std::pair<std::uint64_t,bool>>{{3001,false},{3002,true}},"scheduled_native_presents_ACK_exact_picture_once_not_latest_EE_or_repeats");
    fixture_frame=3003;show_pixels(pixels.data(),4,4);SDL_HideWindow(h.window);
    const auto hidden_before=hp::boundary.snapshot().presents;
    service_sdl_presentation();service_sdl_presentation();
    check(hp::boundary.snapshot().presents==hidden_before&&acknowledgements.back()==std::make_pair(std::uint64_t(3003),false)&&presentation_wait_timeout()==4,"hidden_timer_pump_never_counts_or_ACKs_unshown_image_and_does_not_spin");
    SDL_ShowWindow(h.window);
    service_sdl_presentation();
    check(hp::boundary.snapshot().presents==hidden_before+1&&acknowledgements.size()==3,"restored_last_picture_repeat_does_not_resurrect_retired_token");
    ps2::g_options.sync_pictures=false;fixture_frame=3004;show_pixels(pixels.data(),4,4);service_sdl_presentation();
    check(acknowledgements.back()==std::make_pair(std::uint64_t(3004),false),"scheduled_unknown_async_pixels_never_ACK_current_frame");
    ps2::g_options.sync_pictures=true;
    for (int rate : {60,120,165,200,240}) {
        g_sdl_picture.clear([](std::uint64_t frame,bool ok){ps2::native_pointer_presented(frame,ok);});acknowledgements.clear();
        hp::boundary.configure(rate);
        const auto before_rate=hp::boundary.snapshot();
        const auto start_rate=hp::Clock::now();auto source_due=start_rate;
        const double cpu_before=process_cpu_seconds();unsigned sources=0;
        do {
            const auto now=hp::Clock::now();
            if(now>=source_due) {
                source_due+=nanoseconds(1000000000/60);++fixture_frame;++sources;
                hp::boundary.ee_vblank();show_pixels(pixels.data(),4,4);
            }
            // Exact functions called by the production owner, including the
            // queue-empty branch. Source publication remains 60 Hz at all caps.
            service_sdl_presentation();
            const int timeout=presentation_wait_timeout();
            if(timeout)SDL_Delay(Uint32(timeout));else std::this_thread::yield();
        } while(hp::Clock::now()-start_rate<milliseconds(500));
        const double wall=duration<double>(hp::Clock::now()-start_rate).count();
        const auto after_rate=hp::boundary.snapshot();
        const auto shown=after_rate.presents-before_rate.presents;
        scheduled_measurements.push_back({rate,sources,shown,wall,process_cpu_seconds()-cpu_before});
        g_sdl_picture.clear([](std::uint64_t frame,bool ok){ps2::native_pointer_presented(frame,ok);});
        bool exact=acknowledgements.size()==sources;
        for(std::size_t i=0;i<acknowledgements.size();++i)exact=exact&&acknowledgements[i].first==fixture_frame-sources+1+i;
        check(exact&&after_rate.ee-before_rate.ee==sources,"scheduled_all_source_tokens_retire_exactly_once_and_EE_fixture_count_is_independent");
        check(shown>=std::uint64_t(rate*wall*.70)&&shown<=std::uint64_t(std::ceil(rate*wall))+2,"bounded_native_SDL_rate_observed_not_inferred_from_config");
        if(rate>60)check(shown>sources,"more_native_presents_than_60Hz_source_pictures_without_more_simulation");
    }
    // No source while paused: live cap must still immediately affect presenter.
    fixture_frame=4001;show_pixels(pixels.data(),4,4);hp::boundary.configure(1);service_sdl_presentation();
    const auto paused_acks=acknowledgements.size(),paused_before=hp::boundary.snapshot().presents;
    hp::boundary.configure(240);service_sdl_presentation();
    check(hp::boundary.snapshot().presents==paused_before+1&&acknowledgements.size()==paused_acks,"live_cap_rearms_paused_picture_without_new_source_or_pointer_ACK");
    g_sdl_picture.clear([](std::uint64_t frame,bool ok){ps2::native_pointer_presented(frame,ok);});g_scheduled_sdl=false;
    SDL_DestroyTexture(g_texture);g_texture=nullptr;g_tex_w=g_tex_h=0;
    SDL_DestroyRenderer(g_renderer);g_renderer=nullptr;g_window=nullptr;
}
int presentation_worker(const wchar_t *report) {
    std::string failure;try{presentation_cases();}catch(const std::exception &e){failure=e.what();}
    auto *f=_wfopen(report,L"wb");if(!f)return 7;
    std::fprintf(f,"{\"status\":\"%s\",\"game_launched\":false,\"boundary\":\"production window.cpp SDL_RenderPresent\",\"checks\":%zu,\"cases\":[",failure.empty()?"passed":"failed",passed.size());
    for(std::size_t i=0;i<passed.size();++i)std::fprintf(f,"%s\"%s\"",i?",":"",passed[i].c_str());
    std::fprintf(f,"],\"measurements\":{\"source_requests\":%u,\"successful_SDL_present_calls\":%llu,\"capped_requests\":%llu,\"wall_seconds\":%.6f},\"failure\":\"%s\"",measured_requests,static_cast<unsigned long long>(measured_presents),static_cast<unsigned long long>(measured_capped),measured_seconds,failure.c_str());
    // Append bounded per-cap native observations, not configured/invented FPS.
    std::fputs(",\"scheduled_measurements\":[",f);
    for(std::size_t i=0;i<scheduled_measurements.size();++i) {
        const auto &m=scheduled_measurements[i];
        std::fprintf(f,"%s{\"requested_cap\":%d,\"source_pictures\":%u,\"successful_SDL_present_calls\":%llu,\"wall_seconds\":%.6f,\"process_cpu_seconds\":%.6f}",i?",":"",m.rate,m.sources,static_cast<unsigned long long>(m.presents),m.wall,m.cpu);
    }
    std::fputs("]}\n",f);std::fclose(f);return failure.empty()?0:1;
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
