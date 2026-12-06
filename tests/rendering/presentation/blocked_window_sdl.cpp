#include "graphics_thread.hpp"
#include "stretch.hpp"
#include <SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <thread>

namespace {
std::atomic<unsigned> work_ticket{}, published{}, consumed{}, audible_blocks{};
void wake() {
    work_ticket.fetch_add(1,std::memory_order_release);
    work_ticket.notify_one();
}
double seconds() {
    return double(SDL_GetPerformanceCounter())/double(SDL_GetPerformanceFrequency());
}
void SDLCALL audio(void *state,Uint8 *out,int size) {
    auto *samples=reinterpret_cast<std::int16_t *>(out);
    static_cast<ps2sound::SoundPipe *>(state)->render(samples,size/4,seconds());
    if (std::all_of(samples,samples+size/2,[](auto s){return s==0x1234;})) {
        audible_blocks.fetch_add(1,std::memory_order_release);
        audible_blocks.notify_one();
    }
}
}

int main() {
    assert(SDL_Init(SDL_INIT_EVENTS|SDL_INIT_AUDIO)==0);
    const auto release_window=SDL_RegisterEvents(1);
    assert(release_window!=Uint32(-1));
    ps2sound::PipeConfig config;
    config.stretch=false;
    ps2sound::SoundPipe pipe(config);
    SDL_AudioSpec desired{}, granted{};
    desired.freq=48000;desired.format=AUDIO_S16SYS;desired.channels=2;desired.samples=256;
    desired.callback=audio;desired.userdata=&pipe;
    const auto device=SDL_OpenAudioDevice(nullptr,0,&desired,&granted,0);
    assert(device && granted.freq==desired.freq && granted.channels==2);

    host_presentation::GraphicsThread graphics;
    const auto window=std::this_thread::get_id();
    graphics.start(wake,[] {},[] {return work_ticket.load(std::memory_order_acquire);},[](auto seen) {
        const auto source=published.load(std::memory_order_acquire);
        if (source!=consumed.load(std::memory_order_relaxed)) {
            consumed.store(source,std::memory_order_release);
            consumed.notify_one();
        }
        work_ticket.wait(seen,std::memory_order_acquire);
    });
    bool ran=false;
    graphics.invoke([&] {assert(std::this_thread::get_id()!=window);ran=true;});
    assert(ran);
    bool propagated=false;
    try {graphics.invoke([] {throw std::logic_error("settings rejected");});}
    catch(const std::logic_error &) {propagated=true;}
    assert(propagated);

    // A full one-slot source handoff requires actual graphics progress.
    // Feed new PCM only after consumption. The event owner cannot service a
    // single source or release itself while waiting for these audio blocks.
    std::atomic<bool> entering_wait{};
    std::thread producer([&] {
        entering_wait.wait(false,std::memory_order_acquire);
        std::array<std::int16_t,512> pcm;
        pcm.fill(0x1234);
        for (unsigned i=1;i<=48;++i) {
            published.store(i,std::memory_order_release);
            wake();
            for (auto seen=consumed.load(std::memory_order_acquire);seen!=i;seen=consumed.load(std::memory_order_acquire))
                consumed.wait(seen,std::memory_order_acquire);
            pipe.push(pcm.data(),pcm.size()/2,seconds());
        }
        // Drain actual SDL callbacks after the handshake. No silent/padded
        // block and no pre-existing audio can satisfy this gate.
        for (auto seen=audible_blocks.load(std::memory_order_acquire);seen<3;seen=audible_blocks.load(std::memory_order_acquire))
            audible_blocks.wait(seen,std::memory_order_acquire);
        SDL_Event event{};
        event.type=release_window;
        assert(SDL_PushEvent(&event)==1);
    });
    SDL_PauseAudioDevice(device,0);
    entering_wait.store(true,std::memory_order_release);
    entering_wait.notify_one();
    SDL_Event event{};
    do {
        assert(SDL_WaitEventTimeout(&event,5000)>0);
    } while(event.type!=release_window);
    producer.join();
    assert(consumed==48 && audible_blocks>=3);
    graphics.stop();
    graphics.invoke([&] {assert(std::this_thread::get_id()==window);});
    SDL_CloseAudioDevice(device);
    assert(pipe.stats().played>=3*desired.samples);
    SDL_Quit();
}
