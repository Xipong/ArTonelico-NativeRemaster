#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

namespace ps2sound {
// Names are exact SDL identities, never the bounded ASCII presentation below.
// Enumeration already validates UTF-8; duplicate names cannot be opened safely.
inline std::vector<std::string> output_choices(const std::vector<std::string>& names) {
    std::vector<std::string> result{std::string()};
    for(const auto& name:names)
        if(!name.empty() && std::count(names.begin(),names.end(),name)==1)result.push_back(name);
    std::sort(result.begin()+1,result.end());
    return result;
}
inline std::string output_choice_label(const std::vector<std::string>& choices,const std::string& exact) {
    if(exact.empty())return "System default";
    const auto found=std::find(choices.begin()+1,choices.end(),exact);
    std::string label=found==choices.end() ? "Missing: " :
        "#"+std::to_string(found-choices.begin())+"/"+std::to_string(choices.size()-1)+": ";
    // Source widget is ASCII-only. Transliterate Cyrillic; retain numbered
    // identity for other scripts and collisions. Never truncate exact settings.
    constexpr const char* upper[]={"A","B","V","G","D","E","Zh","Z","I","Y","K","L","M","N","O","P","R","S","T","U","F","Kh","Ts","Ch","Sh","Shch","'","Y","'","E","Yu","Ya"};
    constexpr const char* lower[]={"a","b","v","g","d","e","zh","z","i","y","k","l","m","n","o","p","r","s","t","u","f","kh","ts","ch","sh","shch","'","y","'","e","yu","ya"};
    for(std::size_t i=0;i<exact.size() && label.size()<30;) {
        const auto ch=static_cast<unsigned char>(exact[i++]);
        std::string token;
        if(ch>=32 && ch<127)token+=char(ch);
        else if((ch==0xd0||ch==0xd1) && i<exact.size() &&
                (static_cast<unsigned char>(exact[i])&0xc0)==0x80) {
            const auto cp=((ch&0x1fu)<<6)|(static_cast<unsigned char>(exact[i++])&0x3fu);
            if(cp>=0x410&&cp<=0x42f)token=upper[cp-0x410];
            else if(cp>=0x430&&cp<=0x44f)token=lower[cp-0x430];
            else if(cp==0x401)token="Yo";
            else if(cp==0x451)token="yo";
            else token="?";
        } else {
            token="?";
            while(i<exact.size()&&(static_cast<unsigned char>(exact[i])&0xc0)==0x80)++i;
        }
        if(label.size()+token.size()>30)break;
        label+=token;
    }
    return label;
}
// Window-owner cache, never touched by the audio callback. Polling retries
// failed enumeration after one second; hotplug/explicit selection refresh sooner.
class OutputChoiceCache {
public:
    void invalidate(){valid_=false;}
    template<class Enumerate> void refresh(std::uint64_t now,Enumerate enumerate,bool force=false) {
        if(!force&&valid_&&now>=updated_&&now-updated_<1000)return;
        std::vector<std::string> names;
        listed_=enumerate(names);
        choices_=output_choices(listed_?names:std::vector<std::string>{});
        updated_=now;valid_=true;
    }
    const std::vector<std::string>& choices()const{return choices_;}
    bool listed()const{return listed_;}
private:
    std::vector<std::string> choices_{std::string()};
    std::uint64_t updated_{};
    bool valid_{},listed_{};
};

// AT1_AUDIO_OWNER_TRACE=1: log completed window-owner spans at shutdown only,
// so the trace's file I/O cannot become part of the hotplug stall we measure.
class OutputOwnerTrace {
    using Clock = std::chrono::steady_clock;
public:
    struct Entry {
        const char* kind{};
        std::uint64_t frame{};
        std::uint32_t which{},before{},after{},event_ms{};
        bool capture{};
        Clock::time_point begin{},end{};
    };
    class Scope {
    public:
        Scope(OutputOwnerTrace* trace,Entry entry):trace_(trace),entry_(entry) {
            if(trace_)entry_.begin=Clock::now();
        }
        Scope(const Scope&)=delete;
        Scope& operator=(const Scope&)=delete;
        ~Scope() {
            if(!trace_)return;
            entry_.end=Clock::now();
            if(trace_->count_<trace_->entries_.size())trace_->entries_[trace_->count_++]=entry_;
            else ++trace_->dropped_;
        }
        void result(std::uint32_t value){entry_.after=value;}
    private:
        OutputOwnerTrace* trace_;
        Entry entry_;
    };
    void reset(bool enabled){enabled_=enabled;count_=0;dropped_=0;}
    bool enabled()const{return enabled_;}
    void dump(std::FILE* stream,bool named) const {
        if(!enabled_)return;
        const auto ns=[](Clock::time_point time){
            return static_cast<long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(time.time_since_epoch()).count());
        };
        std::fprintf(stream,"[audio-owner] route=%s wasapi_internal_rebind=unobserved recorded=%zu dropped=%llu\n",
            named?"named":"default",count_,static_cast<unsigned long long>(dropped_));
        for(std::size_t i=0;i<count_;++i){
            const auto& e=entries_[i];
            std::fprintf(stream,"[audio-owner] kind=%s frame=%llu begin_ns=%lld end_ns=%lld which=%u capture=%u sdl_event_ms=%u before=%u after=%u\n",
                e.kind,static_cast<unsigned long long>(e.frame),ns(e.begin),ns(e.end),
                unsigned(e.which),unsigned(e.capture),unsigned(e.event_ms),unsigned(e.before),unsigned(e.after));
        }
    }
private:
    std::array<Entry,512> entries_{};
    std::size_t count_{};
    std::uint64_t dropped_{};
    bool enabled_{};
};

// Lifecycle is window-owner only; id() is also read by emulation pacing.
// Ops::open returns a PAUSED output; close must wait for its
// callback to finish. Never invoke this lifecycle from the audio callback.
class OutputDeviceRecovery {
public:
    std::uint32_t id() const { return id_.load(std::memory_order_acquire); }
    bool retry_due(std::uint64_t now)const{return enabled_&&!id()&&now>=retry_at_;}
    template<class Ops> bool start(std::uint64_t now,Ops& ops) {
        stop(ops);enabled_=true;retry_at_=now;return poll(now,ops);
    }
    template<class Ops> bool poll(std::uint64_t now,Ops& ops) {
        if(!retry_due(now))return false;
        earliest_retry_=later(now,250);retry_at_=later(now,2000);
        const auto opened=ops.open();if(!opened)return false;
        id_=opened;
        // Discard sound accumulated while output was absent before its first
        // callback. The producer and original game transport never restart.
        ops.flush();ops.resume(id_);return true;
    }
    template<class Ops> void removed(std::uint32_t which,bool capture,std::uint64_t now,Ops& ops) {
        if(capture||!id_||which!=id_)return;
        const auto old=id();id_=0;ops.close(old);ops.flush();
        // ADDED can shorten a failed-open backoff, not this drain before ID reuse.
        retry_at_=earliest_retry_=later(now,250);
    }
    void added(bool capture,std::uint64_t now) {
        if(capture||!enabled_||id_)return;
        retry_at_=std::min(retry_at_,std::max(now,earliest_retry_));
    }
    template<class Ops> void stop(Ops& ops) {
        enabled_=false;const auto old=id();id_=0;if(old)ops.close(old);
    }
private:
    static std::uint64_t later(std::uint64_t now,std::uint64_t ms) {
        return now>std::numeric_limits<std::uint64_t>::max()-ms?std::numeric_limits<std::uint64_t>::max():now+ms;
    }
    std::atomic<std::uint32_t> id_{};
    std::uint64_t retry_at_{},earliest_retry_{};
    bool enabled_{};
};
}
