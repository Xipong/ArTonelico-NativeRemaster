#pragma once
#include "at1_player_settings.hpp"
#include "at1_settings_types.hpp"
#include <functional>
#include <span>
#include <utility>
namespace host_settings {
using Video=at1_player_settings::Video;
using StatusMessage=at1::settings::StatusMessage;
using StatusCode=at1::settings::StatusCode;
// UI-thread transaction. The setter must apply only live host fields, verify
// actual dimensions/mode, and restore its previous state on failure.
class Session {
public:
    using Setter=std::function<bool(const Video &,std::string &)>;
    Video boot,current,draft; // boot stays immutable; current is the last kept candidate
    std::filesystem::path path;
    bool russian_available=false;
    at1_player_settings::Settings expected;
    StatusMessage note;
    bool preview=false,recovery=false;
    std::uint32_t deadline=0;
    void edit() { draft=current;note.clear();if(!path.empty())expected=at1_player_settings::read_player(path); }
    bool sync_present_mode(Video &live,int mode) {
        const auto previous=live.present_mode;
        if (previous==mode) return false;
        // A surface can lose the live mode during an edit or a preview.
        // Keep a different draft and a different rollback target intact.
        if (boot.present_mode<0) boot.present_mode=mode;
        if (current.present_mode==previous) current.present_mode=mode;
        if (draft.present_mode==previous) draft.present_mode=mode;
        live.present_mode=mode;
        return true;
    }
    bool cancel(const Setter &set) {
        if(preview){std::string error;if(!set(current,error)){recovery=true;note={StatusCode::diagnostic,"REVERT FAILED: "+error};return false;}}
        preview=false;recovery=false;draft=current;return true;
    }
    bool restart_only() const {
        if(preview || recovery || draft.width!=current.width || draft.height!=current.height ||
           draft.fullscreen!=current.fullscreen || draft.fps!=current.fps || draft.cursor!=current.cursor ||
           draft.render_percent!=current.render_percent || draft.present_mode!=current.present_mode ||
           draft.frame_latency!=current.frame_latency ||
           draft.audio_mode!=current.audio_mode || draft.audio_background!=current.audio_background) return false;
        return draft.widescreen!=current.widescreen || draft.audio_buffer!=current.audio_buffer ||
               draft.language!=current.language || draft.wall_textures!=current.wall_textures ||
               draft.soundtrack!=current.soundtrack || draft.texture_pack!=current.texture_pack || draft.music_pack!=current.music_pack ||
               (draft.audio_device_known && (!current.audio_device_known || draft.audio_device!=current.audio_device));
    }
    bool apply(std::uint32_t now,const Setter &set) {
        if(path.empty()){note={StatusCode::diagnostic,"Start with ArTonelico.exe to save settings."};return false;}
        if(preview)return keep(set);
        try{(void)at1_player_settings::video_patch(draft);}catch(const std::exception &e){note={StatusCode::diagnostic,e.what()};return false;}
        if(restart_only()) {
            // Nothing changes on screen or on the audio device. Persist the diff,
            // not unrelated command-line overrides; the boot snapshot stays live.
            try{expected=at1_player_settings::save_video(path,expected,draft,&current);}
            catch(const at1_player_settings::Conflict &) {note=StatusCode::save_conflict;return false;}
            catch(const std::exception &e) {note={StatusCode::diagnostic,"Not saved: "+std::string(e.what())};return false;}
            return mark_saved();
        }
        std::string error;if(!set(draft,error)){
            // A partially applied host transition can also fail its rollback.
            // Verify restoration explicitly before releasing this transaction.
            std::string restore_error;
            if(!set(current,restore_error)){
                preview=true;recovery=true;deadline=now;
                note={StatusCode::diagnostic,"REVERT FAILED: "+restore_error+"; Apply failed: "+error};
            } else {recovery=false;note={StatusCode::diagnostic,"Apply failed: "+error};}
            return false;
        }
        preview=true;deadline=now+15000;note=StatusCode::preview;return true;
    }
    bool keep(const Setter &set) {
        if(recovery){
            if(cancel(set))note=StatusCode::restored;
            return false; // Never persist an unverified target after failed Apply.
        }
        try{expected=at1_player_settings::save_video(path,expected,draft,&current);}
        catch(const at1_player_settings::Conflict &e){return failed_save(set,e.what(),StatusCode::save_conflict);}
        catch(const std::exception &e){return failed_save(set,e.what(),StatusCode::diagnostic);}
        return mark_saved();
    }
private:
    bool failed_save(const Setter &set,const std::string &error,StatusCode code) {
        // A failed rollback remains live and retryable. Its diagnostic precedes
        // the persistence failure even in a short display line.
        if(cancel(set))note={code,code==StatusCode::diagnostic?"Not saved: "+error:std::string{}};
        else note.detail+="; Not saved: "+error;
        return false;
    }
    bool mark_saved() {
        current=draft;preview=false;deadline=0;
        note=current.widescreen!=boot.widescreen||current.audio_buffer!=boot.audio_buffer||
             current.audio_device!=boot.audio_device||current.language!=boot.language||
             current.wall_textures!=boot.wall_textures||current.soundtrack!=boot.soundtrack||
             current.texture_pack!=boot.texture_pack||current.music_pack!=boot.music_pack
             ? StatusCode::saved_restart : StatusCode::saved;
        return true;
    }
public:
    bool tick(std::uint32_t now,bool focused,const Setter &set) {
        // A failed rollback already exposes Retry restore / Back. Retrying it
        // on every UI poll can continuously reset a refusing window/device and
        // replace the original error before the player can act. Keep recovery
        // latched until an explicit Apply/Cancel (or shutdown) retries it.
        if(!preview || recovery || (focused&&static_cast<std::int32_t>(now-deadline)<0))return false;
        if(cancel(set))note=focused?StatusCode::timeout_reverted:StatusCode::focus_reverted;
        return true;
    }
    int remaining(std::uint32_t now) const {return preview?std::max(0,int(static_cast<std::int32_t>(deadline-now)+999)/1000):0;}
};
inline int cycle(int current,int step,std::span<const int> options) {
    auto it=std::find(options.begin(),options.end(),current);
    if(it==options.end())return step<0?options.back():options.front();
    const auto index=int(it-options.begin()),n=int(options.size());return options[(index+(step<0?-1:1)+n)%n];
}
inline int cycle(int current,int step,const std::vector<int> &options) {
    return cycle(current,step,std::span<const int>(options));
}
// The native renderer has one resolution setting: percentage of the output.
inline void step_render(Video &draft,int step) {
    draft.render_percent=cycle(draft.render_percent,step,at1_player_settings::render_percentages);
}
inline bool step_language(Video &draft,bool russian_available) {
    using at1_player_settings::Language;
    if(draft.language==Language::russian_opening)draft.language=Language::japanese;
    else if(draft.language==Language::japanese && russian_available)draft.language=Language::russian_opening;
    else return false;
    return true;
}
// Window-size choices, not internal GS scale or a promise of wider scene coverage.
inline std::vector<std::pair<int,int>> sizes_for_display(std::pair<int,int> desktop, std::pair<int,int> selected,
                                                        const std::vector<std::pair<int,int>> &display_modes = {}) {
    std::vector<std::pair<int,int>> sizes{{960,720},{1280,720},{1280,800},{1600,900},{1920,1080},{2560,1440},{3840,2160}};
    const auto add_mode = [&](std::pair<int,int> size) {
        if (size.first >= 320 && size.second >= 240 && size.first <= 16384 && size.second <= 16384)
            sizes.push_back(size);
    };
    add_mode(desktop);
    for (const auto &mode : display_modes) add_mode(mode);
    if(selected.first>0&&selected.second>0)sizes.push_back(selected);
    std::sort(sizes.begin(),sizes.end(),[](auto a,auto b){
        const auto aa=std::uint64_t(a.first)*a.second,bb=std::uint64_t(b.first)*b.second;
        return aa!=bb?aa<bb:a<b;
    });
    sizes.erase(std::unique(sizes.begin(),sizes.end()),sizes.end());
    return sizes;
}

// Remember only observed windowed dimensions. Desktop-fullscreen size must
// never replace the window size that F11 is supposed to restore.
inline Video windowed_restore(Video saved,bool fullscreen,int width,int height) {
    if(!fullscreen&&width>0&&height>0){saved.width=width;saved.height=height;}
    return saved;
}

}



