#include "settings.hpp"
#include "presentation.hpp"
#include <cassert>
#include <iostream>
int main(int argc,char**argv){
    assert(argc==2);
    namespace player=at1_player_settings;
    host_settings::Session s;s.path=argv[1];
    player::atomic_ini(s.path,{{"fps_limit","60"},{"no_limit","0"}});
    host_presentation::Boundary pacing;pacing.configure(60);
    int applied=60;bool device_ok=true;
    const auto setter=[&](const host_settings::Video&v,std::string&error){
        if(!device_ok){error="display unavailable";return false;}
        applied=v.fps;pacing.configure(v.fps);return true;
    };
    s.edit();
    const auto choices=host_presentation::rates_for_display(host_presentation::presentation_rates,170,s.draft.fps);
    while(s.draft.fps!=170)s.draft.fps=host_settings::cycle(s.draft.fps,1,choices);
    assert(s.apply(100,setter)&&s.preview&&applied==170);
    assert(player::read_player(s.path).at("fps_limit")=="60"); // preview is not saved
    assert(s.apply(101,setter)&&!s.preview&&s.current.fps==170);
    assert(player::read_player(s.path).at("fps_limit")=="170");
    assert(player::read_player(s.path).at("no_limit")=="0"); // simulation setting untouched
    s.edit();
    const auto moved=host_presentation::rates_for_display(host_presentation::presentation_rates,75,s.draft.fps);
    assert(std::find(moved.begin(),moved.end(),170)!=moved.end());
    assert(std::find(moved.begin(),moved.end(),75)!=moved.end());
    assert(s.current.fps==170&&applied==170); // detection alone never applies
    s.draft.fps=75;assert(s.apply(1000,setter)&&applied==75);
    assert(s.tick(1001,false,setter)&&applied==170&&s.draft.fps==170); // focus-loss rollback
    s.edit();s.draft.fps=75;assert(s.apply(2000,setter));
    assert(!s.tick(16999,true,setter));assert(s.tick(17000,true,setter)&&applied==170);
    s.edit();s.draft.fps=75;device_ok=false;
    assert(!s.apply(18000,setter)&&s.preview&&s.recovery&&applied==170&&s.current.fps==170);
    device_ok=true;
    assert(s.cancel(setter)&&!s.preview);
    // Applying unchanged FPS with an unrelated video setting retains deadline.
    s.edit();s.draft.cursor=150;
    const auto now=host_presentation::Clock::time_point{};
    assert(pacing.begin(now));
    assert(s.apply(19000,setter));
    assert(!pacing.begin(now+std::chrono::milliseconds(1)));
    assert(s.cancel(setter)&&!pacing.begin(now+std::chrono::milliseconds(2)));
    assert(player::read_player(s.path).at("fps_limit")=="170");
    const auto ultrawide=host_presentation::sizes_for_display({3440,1440},{1920,1080});
    assert(std::count(ultrawide.begin(),ultrawide.end(),std::pair{3440,1440})==1);
    const auto same=host_presentation::sizes_for_display({1920,1080},{1920,1080});
    assert(std::count(same.begin(),same.end(),std::pair{1920,1080})==1);
    const auto reported = host_presentation::sizes_for_display({1920,1080}, {1920,1080},
        {{1366,768}, {1366,768}, {2560,1080}, {-1,768}, {999999,1440}});
    for (auto size : same) assert(std::find(reported.begin(),reported.end(),size)!=reported.end());
    assert(std::count(reported.begin(),reported.end(),std::pair{1366,768}) == 1);
    assert(std::count(reported.begin(),reported.end(),std::pair{2560,1080}) == 1);
    assert(host_presentation::sizes_for_display({0,0},{1920,1080})==same);
    assert(host_presentation::sizes_for_display({999999,1440},{1920,1080})==same);
    const auto moved_size=host_presentation::sizes_for_display({1920,1200},{3440,1440});
    assert(std::find(moved_size.begin(),moved_size.end(),std::pair{3440,1440})!=moved_size.end());
    assert(std::find(moved_size.begin(),moved_size.end(),std::pair{1920,1200})!=moved_size.end());
    s.edit();s.draft.width=3440;s.draft.height=1440;
    assert(s.apply(20000,setter)&&s.preview);
    assert(s.apply(20001,setter)&&s.current.width==3440);
    const auto saved=player::read_player(s.path);
    assert(saved.at("width")=="3440"&&saved.at("height")=="1440"&&saved.at("fps_limit")=="170"&&saved.at("no_limit")=="0");
    s.edit();s.draft.width=1920;s.draft.height=1200;
    assert(s.apply(21000,setter));assert(s.cancel(setter));
    assert(s.draft.width==3440&&s.draft.height==1440&&s.current.width==3440);
    host_settings::Video remembered;remembered.width=1920;remembered.height=1080;
    remembered.fps=170;remembered.cursor=150;remembered.render_percent=125;
    const auto resized=host_settings::windowed_restore(remembered,false,1600,1000);
    assert(resized.width==1600&&resized.height==1000&&resized.fps==170&&resized.cursor==150&&resized.render_percent==125);
    const auto leave=host_settings::windowed_restore(resized,true,3840,2160);
    assert(leave.width==1600&&leave.height==1000); // don't remember desktop-fullscreen size
    assert(host_settings::windowed_restore(resized,false,0,1000).width==1600);
    assert(host_settings::windowed_restore(resized,false,1600,-1).height==1000);
    // Setter rollback baseline now observes manual resize, not startup dimensions.
    auto restore_baseline=resized;auto fullscreen_target=resized;fullscreen_target.fullscreen=true;
    auto rollback=host_settings::windowed_restore(restore_baseline,fullscreen_target.fullscreen,3840,2160);
    assert(!rollback.fullscreen&&rollback.width==1600&&rollback.height==1000);
    std::cout<<"refresh settings: detect/edit/preview/keep/persist/monitor move/rollback/failure/phase PASS\n";
}


