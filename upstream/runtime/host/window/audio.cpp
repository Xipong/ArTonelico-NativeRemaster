#include "audio.hpp"
#include "audio_state.hpp"
#include "../window.hpp"
#include "at1_audio_trace.hpp"
#include "ps2/pcm_capture.hpp"
#include "ps2/crash.hpp"
#include "ps2/system.hpp"
#include "ps2/os.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ostream>
#include <string>
#include <vector>

namespace host_window {

const char *audio_name(const char *name) { return name ? name : "a controller"; }
ps2sound::OutputDeviceRecovery g_audio;
ps2sound::SoundPipe *g_pipe = nullptr;  // the game's sound: pushed by the emulation thread, played (and stretched) by the device thread, host/stretch.hpp
std::atomic<int> g_beep_request{0};
bool g_beep_on = true;
double audio_seconds() { return static_cast<double>(SDL_GetPerformanceCounter()) / static_cast<double>(SDL_GetPerformanceFrequency()); }

// Owner timestamps share the audio callback clock. Record lifecycle edges only.
void log_window_audio_event(const SDL_WindowEvent& event) {
    const char* name;
    switch (event.event) {
    case SDL_WINDOWEVENT_FOCUS_LOST: name = "focus-lost"; break;
    case SDL_WINDOWEVENT_FOCUS_GAINED: name = "focus-gained"; break;
    case SDL_WINDOWEVENT_MINIMIZED: name = "minimized"; break;
    case SDL_WINDOWEVENT_RESTORED: name = "restored"; break;
    default: return;
    }
    std::fprintf(stderr, "[window-event] event=%s owner_s=%.6f sdl_event_ms=%u frame=%llu\n",
                 name, audio_seconds(), event.timestamp, static_cast<unsigned long long>(ps2::frames_run()));
}

double queued_ms() { return g_pipe ? g_pipe->queued_ms() : 0.0; }  // the game's sound waiting for the device, in milliseconds of game time
// PS2_AUDIO_DUMP=<file.wav>: produced PCM before the final output trim and background mute, without underrun padding.
// PS2_AUDIO_HEARD=<file.wav>: callback PCM after both gains, including silence once playback starts; not a device loopback.
ps2::PcmCapture g_dump, g_heard;

// PS2_AUDIO_PUSHLOG=<file>: when the sound chip pushed its sound and when each video frame ended (time in seconds, kind and size, waiting
// ms, frame), written at the end. tests/stretch_test.cpp replay <file> runs the sound pipe on the real timing (docs/sound.md).
struct PushLog {
    struct Row {
        double time;
        int kind, frames;
        float waiting;
        unsigned frame;
    };
    std::vector<Row> rows;
    std::string path;
    void add(int kind, int frames, double now) {
        if (!path.empty()) rows.push_back({now, kind, frames, static_cast<float>(queued_ms()), static_cast<unsigned>(ps2::frames_run())});
    }
    void write() {
        if (path.empty()) return;
        if (std::FILE *f = ps2::os::open(path, "w")) {
            for (const Row &r : rows) std::fprintf(f, "%.6f %d %.1f %u\n", r.time, r.kind * 100000 + r.frames, static_cast<double>(r.waiting), r.frame);
            std::fclose(f);
        }
        path.clear();
    }
};
PushLog g_pushlog;

struct Tone {
    int hz, ms;
};
constexpr Tone kBeepSaved[] = {{1047, 90}};
constexpr Tone kBeepLoaded[] = {{784, 80}, {0, 40}, {1047, 80}};
constexpr Tone kBeepReport[] = {{1047, 70}, {0, 40}, {784, 70}, {0, 40}, {523, 110}};
constexpr Tone kBeepTrouble[] = {{196, 300}};

// Adds the tone that was asked for to the game's sound (48000 Hz stereo), in place. Runs on the sound device's thread.
void mix_beep(std::int16_t *samples, std::size_t frames) {
    static const Tone *seq = nullptr;
    static std::size_t count = 0, index = 0;
    static int left = 0, total = 0;
    static double phase = 0.0;
    const int kind = g_beep_request.exchange(0);
    // The callback's applied mode is stable for this whole block. Drop old host
    // notifications while direct; never modify original game sound effects.
    if(g_pipe&&!g_pipe->rendering_adaptive()) {
        seq=nullptr;count=index=0;left=total=0;phase=0.0;return;
    }
    if (kind < 0) { seq = nullptr; count = index = 0; left = total = 0; phase = 0.0; }
    else if (kind > 0) {
        seq = kind == 1 ? kBeepSaved : kind == 2 ? kBeepLoaded : kind == 3 ? kBeepReport : kBeepTrouble;
        count = kind == 1 ? std::size(kBeepSaved) : kind == 2 ? std::size(kBeepLoaded) : kind == 3 ? std::size(kBeepReport) : std::size(kBeepTrouble);
        index = 0;
        total = left = seq[0].ms * 48;
        phase = 0.0;
    }
    for (std::size_t i = 0; seq && i < frames; ++i) {
        while (left == 0) {
            if (++index >= count) {
                seq = nullptr;
                return;
            }
            total = left = seq[index].ms * 48;
            phase = 0.0;
        }
        const int position = total - left--;
        if (!seq[index].hz) continue;
        const double ramp = std::min({1.0, position / 240.0, left / 240.0});  // 5 ms in and out, so the tone does not click
        const int v = static_cast<int>(std::sin(phase) * ramp * 3500.0);
        phase += 2.0 * 3.14159265358979 * seq[index].hz / 48000.0;
        for (int ch = 0; ch < 2; ++ch) samples[i * 2 + ch] = static_cast<std::int16_t>(std::clamp(samples[i * 2 + ch] + v, -32768, 32767));
    }
}

// The sound chip's batches of 32 frames arrive here on the emulation thread.
void queue_audio(const std::int16_t *samples, std::size_t frames) {
    const double now = audio_seconds();
    g_pushlog.add(0, static_cast<int>(frames), now);
    g_pipe->push(samples, frames, now);
}

// The sound device asks for its next block (its own thread): the pipe hands over the game's sound, stretched when the game is slow,
// and the tone for F5, F8 and F9 is mixed on top.
void audio_callback(void *, Uint8 *stream, int length) {
    static thread_local bool named = false;  // the sound device's own thread
    if (!named) {
        named = true;
        ps2::crash::enter_thread(ps2::crash::Thread::Sound);
    }
    g_pipe->render(reinterpret_cast<std::int16_t *>(stream), static_cast<std::size_t>(length) / 4, audio_seconds(), mix_beep);
}

// Keep open/close and audio subsystem init/quit on their owner (SDL2 WASAPI
// balances COM initialization on the calling thread). Close joins the callback.
// The owner trace is not a probe of SDL's automatic WASAPI default rebind.
struct AudioOutputOps {
    bool missing_reported=false;
    std::string requested_name; // owned UTF-8; window owner only, never callback
    ps2sound::OutputOwnerTrace trace;
    auto trace_scope(ps2sound::OutputOwnerTrace::Entry entry) {
        if(trace.enabled()) {
            entry.frame=ps2::frames_run();
            return ps2sound::OutputOwnerTrace::Scope(&trace,entry);
        }
        return ps2sound::OutputOwnerTrace::Scope(nullptr,entry);
    }
    template<class Call> auto trace_call(const char* kind,Call call) {
        auto scope=trace_scope({kind});
        const auto r=call();
        // Return values are phase-specific (SDL device ID or success flag).
        scope.result(static_cast<std::uint32_t>(r));
        return r;
    }
    static bool enumerate(std::vector<std::string>& names) {
        names.clear();const int count=SDL_GetNumAudioDevices(0);
        if(count<0||count>4096)return false;
        for(int i=0;i<count;++i) {
            const char* value=SDL_GetAudioDeviceName(i,0);
            if(!value)return false; // incomplete inventory cannot prove uniqueness
            std::string copy(value); // SDL owns/invalidate its returned pointer
            // Unselectable names cannot match any valid configured identity.
            // Keep other endpoints usable without trimming/aliasing their names.
            if(copy.empty())continue;
            try{at1_player_settings::valid_audio_device(copy);}
            catch(const std::runtime_error&){continue;}
            names.push_back(std::move(copy));
        }
        return true;
    }
    std::uint16_t buffer_frames=1024; // frozen startup request; hotplug keeps it
    std::uint32_t open() {
        auto attempt=trace_scope({"open_attempt"});
        // Audio is optional for starting the player. A missing backend can
        // recover on a later poll without recreating the window or game state.
        if(!(SDL_WasInit(SDL_INIT_AUDIO)&SDL_INIT_AUDIO)&&
            !trace_call("sdl_init_audio",[]{return SDL_InitSubSystem(SDL_INIT_AUDIO)==0;})) {
            if(!missing_reported)std::fprintf(stderr,"[audio] backend unavailable, game stays clock-paced; retrying: %s\n",SDL_GetError());
            missing_reported=true;return 0;
        }
        SDL_AudioSpec want{},have{};want.freq=48000;want.format=AUDIO_S16SYS;
        want.channels=2;want.samples=buffer_frames;want.callback=audio_callback;
        if(!requested_name.empty()) {
            std::vector<std::string> names;
            bool valid=true;try{at1_player_settings::valid_audio_device(requested_name);}catch(...){valid=false;}
            const bool listed=valid&&trace_call("enumerate_before_open",[&]{return enumerate(names);});
            const auto matches=std::count(names.begin(),names.end(),requested_name);
            if(!listed||matches!=1) {
                if(!missing_reported)std::fprintf(stderr,"[audio] selected output is invalid, unavailable or ambiguous; staying silent, not switching to default\n");
                missing_reported=true;return 0;
            }
        }
        const auto id=trace_call("sdl_open",[&]{
            return SDL_OpenAudioDevice(requested_name.empty()?nullptr:requested_name.c_str(),0,&want,&have,0);
        });
        if(!id) {
            if(!missing_reported)std::fprintf(stderr,"[audio] output unavailable, game stays clock-paced; retrying configured output: %s\n",SDL_GetError());
            missing_reported=true;return 0;
        }
        if(!requested_name.empty()) {
            std::vector<std::string> names;
            if(!trace_call("enumerate_after_open",[&]{return enumerate(names);})||std::count(names.begin(),names.end(),requested_name)!=1) {
                close(id); // still paused: no callback/source consumed
                if(!missing_reported)std::fprintf(stderr,"[audio] selected output changed during open; staying silent and retrying\n");
                missing_reported=true;return 0;
            }
        }
        if(have.freq!=want.freq||have.format!=want.format||have.channels!=want.channels) {
            close(id);
            if(!missing_reported)std::fprintf(stderr,"[audio] refused incompatible callback format; original game continues silently\n");
            missing_reported=true;return 0;
        }
        missing_reported=false;
        SDL_AudioSpec device{};char *name=nullptr;
        if(!requested_name.empty())
            std::fprintf(stderr,"[audio] selected output %s (%s); callback PCM16 stereo 48000 Hz, %u requested frames\n",requested_name.c_str(),audio_name(SDL_GetCurrentAudioDriver()),unsigned(buffer_frames));
        else if(trace_call("sdl_default_info",[&]{return SDL_GetDefaultAudioInfo(&name,&device,0)==0;}))
            std::fprintf(stderr,"[audio] default output %s (%s): %d Hz, %d channels; callback PCM16 stereo 48000 Hz\n",audio_name(name),audio_name(SDL_GetCurrentAudioDriver()),device.freq,device.channels);
        else std::fprintf(stderr,"[audio] default output connected (%s); callback PCM16 stereo 48000 Hz\n",audio_name(SDL_GetCurrentAudioDriver()));
        SDL_free(name);
        attempt.result(id);
        return id; // SDL opens paused, so g_pipe is not being consumed yet
    }
    void close(std::uint32_t id) {
        auto scope=trace_scope({.kind="sdl_close",.which=id});
        SDL_CloseAudioDevice(id);
    }
    void flush() {
        auto scope=trace_scope({"fifo_discontinuity"});
        if(g_pipe)g_pipe->device_discontinuity();
        g_beep_request.store(-1);
    }
    void resume(std::uint32_t id) {
        auto scope=trace_scope({.kind="sdl_resume",.which=id});
        SDL_PauseAudioDevice(id,0);
        std::fprintf(stderr, "[audio-device] event=resumed device=%u owner_s=%.6f\n", id, audio_seconds());
    }
};
AudioOutputOps g_audio_ops;
ps2sound::OutputChoiceCache g_audio_choices;
bool start_audio_output() {
    g_audio_ops.trace.reset(ps2::os::env("AT1_AUDIO_OWNER_TRACE")=="1");
    auto scope=g_audio_ops.trace_scope({"startup"});
    const bool started=g_audio.start(SDL_GetTicks64(),g_audio_ops);
    scope.result(g_audio.id());
    return started;
}
void stop_audio_output() {
    {
        auto scope=g_audio_ops.trace_scope({"shutdown"});
        g_audio.stop(g_audio_ops); // callback finishes before dumps/statistics close
    }
    g_audio_ops.trace.dump(stderr,!g_audio_ops.requested_name.empty());
}
void recover_audio_device() {
    if(!g_pipe)return;
    const auto now=SDL_GetTicks64();
    if(!g_audio_ops.trace.enabled()) {g_audio.poll(now,g_audio_ops);return;}
    if(!g_audio.retry_due(now))return; // no trace rows for ordinary polls
    auto scope=g_audio_ops.trace_scope({"recovery_poll"});
    g_audio.poll(now,g_audio_ops);
    scope.result(g_audio.id());
}
void audio_device_event(const SDL_AudioDeviceEvent&e) {
    // ADDED.which is an enumeration index; REMOVED.which is an opened ID or 0.
    const bool removed=e.type==SDL_AUDIODEVICEREMOVED;
    const auto before=g_audio.id();
    if (removed && !e.iscapture && before && e.which == before)
        std::fprintf(stderr, "[audio-device] event=removed device=%u owner_s=%.6f sdl_event_ms=%u\n",
                     before, audio_seconds(), e.timestamp);
    auto scope=g_audio_ops.trace_scope({.kind=removed?"sdl_removed":"sdl_added",.which=e.which,.before=before,
                                     .event_ms=e.timestamp,.capture=e.iscapture!=0});
    if(!e.iscapture)g_audio_choices.invalidate();
    if(removed)g_audio.removed(e.which,e.iscapture!=0,SDL_GetTicks64(),g_audio_ops);
    else if(e.type==SDL_AUDIODEVICEADDED)g_audio.added(e.iscapture!=0,SDL_GetTicks64());
    if(g_audio_ops.trace.enabled())scope.result(g_audio.id());
}

void write_audio_dumps() {
    static std::vector<std::int16_t> chunk;
    if (g_pipe->device_tap.on) {
        chunk.clear();
        g_pipe->device_tap.take(chunk);
        g_dump.write(chunk.data(), chunk.size() / 2);
    }
    if (g_pipe->heard_tap.on) {
        chunk.clear();
        g_pipe->heard_tap.take(chunk);
        g_heard.write(chunk.data(), chunk.size() / 2);
    }
}

// SDL owner only, UI editing never opens/closes output or changes startup routing.
bool enumerate_audio_choices(std::vector<std::string>& names) {
    return g_audio_ops.trace_call("enumerate_audio_choices",[&]{return AudioOutputOps::enumerate(names);});
}
ps2::at1_system_menu::AudioOutputLabel audio_output_label(const std::string& exact) {
    g_audio_choices.refresh(SDL_GetTicks64(),enumerate_audio_choices);
    return ps2sound::output_choice_label(g_audio_choices.choices(),exact);
}

// Keep missing selected names until the user explicitly moves to another choice.
bool select_audio_output(host_settings::Video& video,int step,std::string& note) {
    g_audio_choices.refresh(SDL_GetTicks64(),enumerate_audio_choices,true);
    const bool listed=g_audio_choices.listed();
    const auto& choices=g_audio_choices.choices();
    auto found=std::find(choices.begin(),choices.end(),video.audio_device);
    std::size_t index=0;
    if(found!=choices.end()) {
        index=std::size_t(found-choices.begin());
        if(step<0)index=index?index-1:choices.size()-1;
        else index=(index+1)%choices.size();
    }
    video.audio_device=choices[index];video.audio_device_known=true;
    note=listed?"":"Names unavailable: default only";
    return true;
}

bool audio_active() { return g_audio.id() != 0; }
bool audio_full(double ceiling_ms) { return g_pipe && g_pipe->full(ceiling_ms); }
void begin_audio_frame(double started) { g_pipe->frame(started); }

void finish_audio_frame(double started, double finished) {
    g_pipe->note_wait(finished - started);
    static std::uint64_t seen = 0;
    static double last_report = 0.0;
    write_audio_dumps();
    g_pushlog.add(1, 0, finished);
    const auto stats = g_pipe->stats();
    const auto dry = stats.dry;
    if (dry > seen && (!last_report || finished - last_report > 5.0)) {
        const auto& block = stats.last_short;
        std::fprintf(stderr, "[audio-short] total=%llu report_frame=%llu callback_s=%.6f last_push_s=%.6f "
                     "callback_gap_ms=%.2f queued_ms=%.2f requested=%zu supplied=%zu muted=%u\n",
                     static_cast<unsigned long long>(dry), static_cast<unsigned long long>(ps2::frames_run()),
                     block.time, block.last_push, block.callback_gap * 1000, block.queued_ms,
                     block.requested, block.supplied, unsigned(block.muted));
        last_report = finished;
        seen = dry;
    }
}

// at the end of a window run: how much sound the game made, how it was played, and how much silence there was
void finish_audio() {
    stop_audio_output();
    if (g_pipe) {
        write_audio_dumps();
        const ps2sound::PipeStats s = g_pipe->stats();
        const double wall = s.first >= 0.0 ? s.last - s.first : 0.0;
        std::fprintf(stderr, "[audio] the device got %.2f s of sound in %.2f s; the queue ran dry %llu times (about %.2f s of silence in between), %llu samples dropped\n",
                     static_cast<double>(s.played) / 48000.0, wall, static_cast<unsigned long long>(s.dry), static_cast<double>(s.silence) / 48000.0,
                     static_cast<unsigned long long>(s.dropped));
        if (g_pipe->adaptive_requested())
            std::fprintf(stderr, "[audio] stretching: %.2f s of game sound played as %.2f s, %.2f s of that stretched (slowest tempo x%.2f; %.2f s at the limit of x%.1f, where it runs dry like without stretching)\n",
                         s.consumed / 48000.0, static_cast<double>(s.played) / 48000.0, static_cast<double>(s.stretched) / 48000.0, 1.0 / s.slowest,
                         static_cast<double>(s.at_cap) / 48000.0, g_pipe->config().max_ratio);
        else
            std::fprintf(stderr, "[audio] stretching is off (PS2_AUDIO_STRETCH=0)\n");
        g_pushlog.write();
        g_dump.close();
        g_heard.close();
    }
}

void configure_audio_notices() {
    const auto value=ps2::os::env("PS2_NO_BEEP");
    g_beep_on=value.empty() || value=="0";
}
void request_audio_notice(int kind) {
    if(g_beep_on && kind>0)g_beep_request=kind;
}
void initialize_audio(int buffer_frames, bool muted) {
    // The pipe/sink stay alive while a device is absent. A recovered callback
    // atomically flushes stale queued audio, never replaying an old scene.
    ps2sound::PipeConfig config;
    const std::string stretch = ps2::os::env("PS2_AUDIO_STRETCH"), stretch_max = ps2::os::env("PS2_AUDIO_STRETCH_MAX");
    config.stretch = stretch != "0";
    // Apply the final output trim for this launch only.
    // The game owns BGM/SE; the PC preview never reads or writes this trim.
    if (const auto volume = ps2::os::env("PS2_MASTER_VOLUME"); !volume.empty()) try {
        config.master_volume = at1_player_settings::master_volume(volume);
    } catch (const std::runtime_error &) {} // An invalid direct-run override retains unity.
    if (const double limit = std::atof(stretch_max.c_str()); limit >= 1.5 && limit <= 20.0) config.max_ratio = limit;
    static ps2sound::SoundPipe pipe(config);
    g_pipe = &pipe;
    const std::string dump = ps2::os::env("PS2_AUDIO_DUMP");
    if (!dump.empty() && g_dump.open(dump)) {
        g_pipe->device_tap.on = true;
        std::fprintf(stderr, "[audio] writing PCM before output trim and mute to %s\n", dump.c_str());
    }
    const std::string heard = ps2::os::env("PS2_AUDIO_HEARD");
    if (!heard.empty() && g_heard.open(heard)) {
        g_pipe->heard_tap.on = true;
        std::fprintf(stderr, "[audio] writing callback PCM after output trim and mute to %s\n", heard.c_str());
    }
    std::fprintf(stderr, "[audio] %s\n", config.stretch ? "when the game runs slower than real time its sound is played slower, with the same pitch (PS2_AUDIO_STRETCH=0 switches that off)"
                                                      : "stretching is off: the sound is played as it comes, with silence where the game was too slow");
    g_pushlog.path = ps2::os::env("PS2_AUDIO_PUSHLOG");
    ps2::set_audio_sink(queue_audio);
    ps2::set_audio_discontinuity_sink([] {
        if(g_pipe)g_pipe->flush();
        g_beep_request.store(-1);
    });
    g_audio_ops.buffer_frames=static_cast<std::uint16_t>(buffer_frames);
    g_audio_ops.requested_name=ps2::os::env("PS2_AUDIO_DEVICE");
    g_pipe->request_muted(muted);
    start_audio_output();
}

} // namespace host_window

using namespace host_window;

// Standalone startup-only inventory. No game, device open, microphone or provider
// configuration; preserve an already-initialized audio subsystem for test callers.
int list_audio_outputs(std::ostream& out) {
    const auto json=[&](const char* value) {
        out<<'"';
        for(const unsigned char ch:std::string(value?value:"")) {
            if(ch=='"'||ch=='\\')out<<'\\'<<char(ch);
            else if(ch<32) {constexpr char hex[]="0123456789abcdef";out<<"\\u00"<<hex[ch>>4]<<hex[ch&15];}
            else out<<char(ch);
        }
        out<<'"';
    };
    const bool initialized=SDL_WasInit(SDL_INIT_AUDIO)!=0;
    if(!initialized&&SDL_InitSubSystem(SDL_INIT_AUDIO)!=0) {
        out<<"{\"format\":\"at1-audio-outputs-v1\",\"error\":";json(SDL_GetError());out<<"}\n";return 1;
    }
    std::vector<std::string> names;const bool listed=AudioOutputOps::enumerate(names);
    out<<"{\"format\":\"at1-audio-outputs-v1\",\"default_request\":\"\",\"enumeration_available\":"<<(listed?"true":"false")<<",\"devices\":[";
    bool comma=false;if(listed)for(const auto& name:names) {
        if(comma)out<<',';comma=true;out<<"{\"name\":";json(name.c_str());
        out<<",\"unique\":"<<(std::count(names.begin(),names.end(),name)==1?"true":"false")<<'}';
    }
    out<<"]}\n";
    if(!initialized)SDL_QuitSubSystem(SDL_INIT_AUDIO);
    return 0;
}
ps2::at1_native_music::ClockSnapshot music_trace_pipe_clock() noexcept {
    ps2::at1_native_music::ClockSnapshot result{};
    if (!g_pipe) return result;
    const auto pipe = g_pipe->stats();
    // Keep JSON integer-only, finite and bounded. The diagnostic position can
    // jump on flush/WSOLA; it must not be treated as a cue's consumed samples.
    if (!std::isfinite(pipe.consumed) || pipe.consumed < 0.0 ||
        pipe.consumed >= 18446744073709551616.0) return result;
    result.pipe_valid = true;
    result.accepted_frames = pipe.pushed;
    result.dropped_frames = pipe.dropped;
    result.played_frames = pipe.played;
    result.silence_frames = pipe.silence;
    result.dry_events = pipe.dry;
    result.source_position_frames = static_cast<std::uint64_t>(pipe.consumed);
    return result;
}
