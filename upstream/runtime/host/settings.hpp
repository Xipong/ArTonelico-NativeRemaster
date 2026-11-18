#pragma once
#include "at1_player_settings.hpp"
#include <functional>
#include <utility>
namespace host_settings {
using Video=at1_player_settings::Video;
// UI-thread transaction. The setter must apply only live host fields, verify
// actual dimensions/mode, and restore its previous state on failure.
class Session {
public:
    using Setter=std::function<bool(const Video &,std::string &)>;
    Video boot,current,draft; // boot stays immutable; current is the last kept candidate
    std::filesystem::path path;
    at1_player_settings::Settings expected;
    std::string note;
    bool preview=false,recovery=false;
    std::uint32_t deadline=0;
    void edit() { draft=current;note.clear();if(!path.empty())expected=at1_player_settings::read_player(path); }
    bool cancel(const Setter &set) {
        if(preview){std::string error;if(!set(current,error)){recovery=true;note="REVERT FAILED: "+error;return false;}}
        preview=false;recovery=false;draft=current;return true;
    }
    bool apply(std::uint32_t now,const Setter &set) {
        if(path.empty()){note="Start with ArTonelicoLauncher to save settings.";return false;}
        if(preview)return keep(set);
        try{(void)at1_player_settings::video_patch(draft);}catch(const std::exception &e){note=e.what();return false;}
        std::string error;if(!set(draft,error)){
            // A partially applied host transition can also fail its rollback.
            // Verify restoration explicitly before releasing this transaction.
            std::string restore_error;
            if(!set(current,restore_error)){
                preview=true;recovery=true;deadline=now;
                note="REVERT FAILED: "+restore_error+"; Apply failed: "+error;
            } else {recovery=false;note="Apply failed: "+error;}
            return false;
        }
        preview=true;deadline=now+15000;note="Preview: keep changes or cancel within 15 seconds.";return true;
    }
    bool keep(const Setter &set) {
        if(recovery){
            if(cancel(set))note="Previous settings restored; edit again.";
            return false; // Never persist an unverified target after failed Apply.
        }
        try{expected=at1_player_settings::save_video(path,expected,draft,&current);}
        catch(const std::exception &e){
            const std::string error=e.what();
            // Failed rollback leaves the preview live and retryable. Put that
            // failure first, including in the guest's truncated status line.
            if(cancel(set))note="Not saved: "+error;
            else note+="; Not saved: "+error;
            return false;
        }
        current=draft;preview=false;
        note=render_pending(current)||current.widescreen!=boot.widescreen||current.present_mode!=boot.present_mode||
             current.frame_latency!=boot.frame_latency||current.audio_buffer!=boot.audio_buffer||current.audio_device!=boot.audio_device
             ? "Saved. Restart to apply." : "Settings saved.";
        return true;
    }
    bool render_pending(const Video &v) const {
        return v.render_percent!=boot.render_percent||v.scale!=boot.scale||
            (v.render_percent&&(v.fullscreen!=boot.fullscreen||(!v.fullscreen&&(v.width!=boot.width||v.height!=boot.height))));
    }
    bool tick(std::uint32_t now,bool focused,const Setter &set) {
        if(!preview || (focused&&static_cast<std::int32_t>(now-deadline)<0))return false;
        if(cancel(set))note=focused?"Preview timed out; previous settings restored.":"Focus lost; previous settings restored.";
        return true;
    }
    int remaining(std::uint32_t now) const {return preview?std::max(0,int(static_cast<std::int32_t>(deadline-now)+999)/1000):0;}
};
inline int cycle(int current,int step,const std::vector<int> &options) {
    auto it=std::find(options.begin(),options.end(),current);
    if(it==options.end())return step<0?options.back():options.front();
    const auto index=int(it-options.begin()),n=int(options.size());return options[(index+(step<0?-1:1)+n)%n];
}
// Offer the committed legacy choice until a percentage is explicitly kept.
// Cancel, timeout, and unrelated changes never migrate it.
inline void step_render(Video &draft,const Video &current,int step) {
    auto choices=at1_player_settings::render_percentages;
    if(!current.render_percent)choices.insert(choices.begin(),0);
    draft.render_percent=cycle(draft.render_percent,step,choices);
    draft.scale=draft.render_percent?0:current.scale;
}
// Window-size choices, not internal GS scale or a promise of wider scene coverage.
inline std::vector<std::pair<int,int>> sizes_for_display(std::pair<int,int> desktop,std::pair<int,int> selected) {
    std::vector<std::pair<int,int>> sizes{{960,720},{1280,720},{1280,800},{1600,900},{1920,1080},{2560,1440},{3840,2160}};
    if(desktop.first>=320&&desktop.second>=240&&desktop.first<=16384&&desktop.second<=16384)sizes.push_back(desktop);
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



