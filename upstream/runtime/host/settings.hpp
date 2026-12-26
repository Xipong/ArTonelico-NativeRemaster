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
        return restart_changed(current,draft);
    }
    bool apply(std::uint32_t now,const Setter &set,bool finish=false) {
        if(path.empty()){note={StatusCode::diagnostic,"Start with ArTonelico.exe to save settings."};return false;}
        if(recovery){
            if(cancel(set))note=StatusCode::restored;
            return false; // Never persist an unverified target after failed Apply.
        }
        // The last poll can precede Keep by a tick. Enforce the deadline
        // here too, before any write, even if Finish closes the menu.
        if(preview)return !tick(now,true,set) && commit(set);
        if(restart_only())return commit(set);
        try{at1_player_settings::validate_video(draft);}catch(const std::exception &e){note={StatusCode::diagnostic,e.what()};return false;}
        std::string error;if(!set(draft,error)){
            // A partially applied host transition can also fail its rollback.
            // Verify restoration explicitly before releasing this transaction.
            std::string restore_error;
            if(!set(current,restore_error)){
                preview=true;recovery=true;
                note={StatusCode::diagnostic,"REVERT FAILED: "+restore_error+"; Apply failed: "+error};
            } else {recovery=false;note={StatusCode::diagnostic,"Apply failed: "+error};}
            return false;
        }
        preview=true;preview_start_=now;note=StatusCode::preview;
        return !finish || commit(set);
    }
private:
    static bool restart_changed(const Video &before,const Video &after) {
        return after.widescreen!=before.widescreen || after.audio_buffer!=before.audio_buffer ||
               after.language!=before.language || after.wall_textures!=before.wall_textures ||
               after.soundtrack!=before.soundtrack || after.texture_pack!=before.texture_pack || after.music_pack!=before.music_pack ||
               (after.audio_device_known && (!before.audio_device_known || after.audio_device!=before.audio_device));
    }
    bool commit(const Setter &set) {
        try{expected=at1_player_settings::save_video(path,expected,draft,&current);}
        catch(const at1_player_settings::Conflict &e){return failed_save(set,e.what(),StatusCode::save_conflict);}
        catch(const std::exception &e){return failed_save(set,e.what(),StatusCode::diagnostic);}
        current=draft;preview=false;
        note=restart_changed(boot,current)?StatusCode::saved_restart:StatusCode::saved;
        return true;
    }
    bool failed_save(const Setter &set,const std::string &error,StatusCode code) {
        // A failed rollback remains live and retryable. Its diagnostic precedes
        // the persistence failure even in a short display line.
        if(!preview || cancel(set))note={code,code==StatusCode::diagnostic?"Not saved: "+error:std::string{}};
        else note.detail+="; Not saved: "+error;
        return false;
    }
    std::uint32_t preview_start_{};
    std::uint32_t remaining_ms(std::uint32_t now) const {
        constexpr std::uint32_t duration=15000;
        const auto elapsed=now-preview_start_; // SDL ticks wrap modulo 2^32
        return preview && !recovery && elapsed<duration ? duration-elapsed : 0;
    }
public:
    bool tick(std::uint32_t now,bool focused,const Setter &set) {
        // A failed rollback already exposes Retry restore / Back. Retrying it
        // on every UI poll can continuously reset a refusing window/device and
        // replace the original error before the player can act. Keep recovery
        // latched until an explicit Apply/Cancel (or shutdown) retries it.
        if(!preview || recovery || (focused && remaining_ms(now)))return false;
        if(cancel(set))note=focused?StatusCode::timeout_reverted:StatusCode::focus_reverted;
        return true;
    }
    int remaining(std::uint32_t now) const {return int((remaining_ms(now)+999)/1000);}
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



