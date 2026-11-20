#include "settings.hpp"
#include <cassert>
#include <fstream>
#include <iostream>

namespace prefs=at1_player_settings;
namespace fs=std::filesystem;

static std::string bytes(const fs::path &path) {
    std::ifstream in(path,std::ios::binary);
    return {std::istreambuf_iterator<char>(in),{}};
}
static void write(const fs::path &path,const std::string &value) {
    std::ofstream out(path,std::ios::binary);out<<value;assert(out.good());
}
template<class F> static void refuses(const F &f) {
    bool refused=false;try{f();}catch(const std::exception&){refused=true;}assert(refused);
}

int main(int argc,char **argv) {
    assert(argc==2);
    const fs::path path=fs::path(argv[1])/"player-settings.ini";
    for(const auto *renderer:{"native","pcsx2"})for(const auto *scale:{"1","2","3","4","5","6","0004"}) {
        const std::string source="\xef\xbb\xbf[LaUnChEr]\r\nRenderer="+std::string(renderer)+
            "\r\nscale="+scale+"\r\nfps_limit=144\r\n";
        const auto raw=prefs::parse(source);
        assert(raw.at("renderer")==renderer&&raw.at("scale")==scale);
        const auto native=prefs::native_video_settings(raw);
        assert((native==prefs::Settings{{"fps_limit","144"}}));
        assert(!native.contains("render_percent")); // no fabricated conversion
        refuses([&]{(void)prefs::serialize(raw);}); // never persist retired choices
        auto explicit_percent=raw;explicit_percent["render_percent"]="150";
        assert(prefs::native_video_settings(explicit_percent).at("render_percent")=="150");
        write(path,source);
        assert(prefs::read_player(path)==raw&&bytes(path)==source);
    }
    for(const auto *bad:{"renderer=\n","renderer=gpu\n","renderer=PCSX2\n","scale=\n",
                         "scale=0\n","scale=7\n","scale=100\n","scale=-1\n","scale=1.0\n",
                         "scale=4294967297\n","scales=4\n","renderer=native\nRENDERER=pcsx2\n",
                         "scale=1\nscale=1\n","fps_limit=60\nfps_limit=60\n"})
        refuses([&]{(void)prefs::parse(std::string("[launcher]\n")+bad);});

    const std::string legacy="[launcher]\r\n; retain these bytes until explicit Keep\r\n"
        "renderer=pcsx2\r\nscale=6\r\nrender_percent=75\r\nprofile=desktop-fhd\r\n"
        "fps_limit=60\r\nlanguage=japanese\r\naudio_device=USB DAC\r\n";
    write(path,legacy);
    host_settings::Session session;session.path=path;
    session.current.render_percent=75;session.boot=session.current;
    int live_fps=60;
    const auto setter=[&](const host_settings::Video &video,std::string&){live_fps=video.fps;return true;};
    session.edit();const auto raw=session.expected;
    assert(raw.at("renderer")=="pcsx2"&&raw.at("scale")=="6");
    session.draft.fps=120;
    assert(session.cancel(setter)&&bytes(path)==legacy);
    session.edit();session.draft.fps=120;
    assert(session.apply(100,setter)&&session.preview&&live_fps==120);
    assert(bytes(path)==legacy); // a live preview is not consent to rewrite the INI
    assert(session.cancel(setter)&&live_fps==60&&bytes(path)==legacy);
    session.edit();session.draft.fps=120;
    assert(session.apply(100,setter)&&session.tick(15100,true,setter));
    assert(live_fps==60&&bytes(path)==legacy);

    // Even an edit solely to an obsolete key invalidates the original snapshot.
    session.edit();session.draft.fps=120;assert(session.apply(100,setter));
    const std::string external="[launcher]\nrenderer=native\nscale=6\nrender_percent=75\n"
        "profile=desktop-fhd\nfps_limit=60\nlanguage=japanese\naudio_device=USB DAC\n";
    write(path,external);
    assert(!session.apply(101,setter)&&!session.preview&&live_fps==60);
    assert(session.expected==raw&&bytes(path)==external);
    assert(session.note.starts_with("Not saved: player settings changed externally"));

    session.edit();session.draft.fps=120;
    assert(session.apply(200,setter)&&session.apply(201,setter));
    const auto canonical=prefs::read_player(path);
    assert(canonical==session.expected&&canonical.at("fps_limit")=="120");
    assert(!canonical.contains("renderer")&&!canonical.contains("scale"));
    assert(canonical.at("render_percent")=="75"&&canonical.at("profile")=="desktop-fhd");
    assert(canonical.at("audio_device")=="USB DAC"&&canonical.at("language")=="japanese");
    assert(bytes(path)==prefs::serialize(canonical));
    session.edit();session.draft.fps=144;
    assert(session.apply(300,setter)&&session.apply(301,setter));
    assert(prefs::read_player(path).at("fps_limit")=="144");

    // The no-live-preview branch uses the same explicit save and canonical form.
    write(path,legacy);session.edit();session.draft.language=prefs::Language::russian_opening;
    assert(session.restart_only()&&session.apply(400,setter)&&!session.preview);
    assert(!prefs::read_player(path).contains("scale"));
    assert(prefs::read_player(path).at("language")=="ru-opening");
    for(const auto &entry:fs::directory_iterator(path.parent_path()))
        assert(entry.path().filename().string().find(".new-")==std::string::npos);
    std::cout<<"PASS retired video settings: read-only upgrade, native selection, explicit saves and stale edit refusal\n";
}
