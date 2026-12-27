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
        refuses([&]{(void)prefs::parse(source);});
        refuses([&]{(void)prefs::parse(source+"render_percent=150\n");});
        refuses([&]{(void)prefs::serialize({{"renderer",renderer},{"scale",scale}});});
        write(path,source);
        refuses([&]{(void)prefs::read_player(path);});
        assert(bytes(path)==source);
    }
    for(const auto *bad:{"renderer=\n","renderer=gpu\n","renderer=PCSX2\n","scale=\n",
                         "scale=0\n","scale=7\n","scale=100\n","scale=-1\n","scale=1.0\n",
                         "scale=4294967297\n","scales=4\n","renderer=native\nRENDERER=pcsx2\n",
                         "scale=1\nscale=1\n","fps_limit=60\nfps_limit=60\n"})
        refuses([&]{(void)prefs::parse(std::string("[launcher]\n")+bad);});

    const std::string baseline="[launcher]\r\n; retain these bytes until explicit Keep\r\n"
        "render_percent=75\r\nprofile=desktop-fhd\r\n"
        "fps_limit=60\r\nlanguage=japanese\r\naudio_device=USB DAC\r\n";
    write(path,baseline);
    host_settings::Session session;session.path=path;
    session.current.render_percent=75;session.boot=session.current;
    int live_fps=60;
    const auto setter=[&](const host_settings::Video &video,std::string&){live_fps=video.fps;return true;};
    session.edit();const auto raw=session.expected;
    assert(raw.at("render_percent")=="75");
    session.draft.fps=120;
    assert(session.cancel(setter)&&bytes(path)==baseline);
    session.edit();session.draft.fps=120;
    assert(session.apply(100,setter)&&session.preview&&live_fps==120);
    assert(bytes(path)==baseline); // a live preview does not rewrite the INI
    assert(session.cancel(setter)&&live_fps==60&&bytes(path)==baseline);
    session.edit();session.draft.fps=120;
    assert(session.apply(100,setter)&&session.tick(15100,true,setter));
    assert(live_fps==60&&bytes(path)==baseline);

    // Keep can arrive between the last poll and the next timeout check,
    // including across SDL's 32-bit tick wrap.
    for (const auto start : {100u,0xfffffff0u}) for (bool finish : {false,true}) {
        session.edit();session.draft.fps=120;
        assert(session.apply(start,setter));
        assert(!session.tick(start+14999,true,setter) && session.remaining(start+14999)==1);
        assert(!session.apply(start+15000,setter,finish));
        assert(!session.preview && live_fps==60 && bytes(path)==baseline);
        assert(session.note.code==at1::settings::StatusCode::timeout_reverted);
    }

    // A restart-only value that cannot be persisted must not start a mixed
    // display preview, even if the requested live mode itself is valid.
    for (const auto *bad : {"trailing ", "two\nlines", "\xc0\x80"}) {
        session.edit();session.draft.fps=120;session.draft.music_pack=bad;
        assert(!session.apply(100,setter));
        assert(!session.preview && live_fps==60 && bytes(path)==baseline);
    }

    // An external edit invalidates the original snapshot before any save.
    session.edit();session.draft.fps=120;assert(session.apply(100,setter));
    const std::string external="[launcher]\nrender_percent=75\n"
        "profile=desktop-fhd\nfps_limit=90\nlanguage=japanese\naudio_device=USB DAC\n";
    write(path,external);
    assert(!session.apply(101,setter)&&!session.preview&&live_fps==60);
    assert(session.expected==raw&&bytes(path)==external);
    assert(session.note.code==at1::settings::StatusCode::save_conflict);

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
    write(path,baseline);session.edit();session.draft.language=prefs::Language::russian_opening;
    assert(session.restart_only()&&session.apply(400,setter)&&!session.preview);
    assert(!prefs::read_player(path).contains("scale"));
    assert(prefs::read_player(path).at("language")=="ru-opening");
    // Finish accepts a fresh live edit immediately, but the same conflict
    // rollback applies if another process edited the file in the meantime.
    session.edit();session.draft.fps=90;
    assert(session.apply(500,setter,true) && !session.preview && live_fps==90);
    assert(prefs::read_player(path).at("fps_limit")=="90");
    session.edit();session.draft.fps=165;
    write(path,external);
    assert(!session.apply(600,setter,true) && !session.preview && live_fps==90);
    assert(session.note.code==at1::settings::StatusCode::save_conflict && bytes(path)==external);
    for(const auto &entry:fs::directory_iterator(path.parent_path()))
        assert(entry.path().filename().string().find(".new-")==std::string::npos);
    std::cout<<"PASS native settings: obsolete input refusal, explicit saves and stale edit refusal\n";
}
