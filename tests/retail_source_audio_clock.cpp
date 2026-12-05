#include "source_audio_clock.hpp"

#include <atomic>
#include <cstdlib>
#include <string_view>
#include <thread>

namespace {
at1::workload_clock::SourceAudioClock recorder;
}

int main(int argc,char **argv) {
    const auto mode=argc>1 ? std::string_view(argv[1]) : "normal";
    if (mode=="empty")return 0;
    const bool replay=std::getenv("AT1_TEST_AUDIO_REPLAY")!=nullptr;
    unsigned waits=0;
    for (unsigned n=0;n<3;++n) {
        recorder.begin(10000+n,64);
        // In replay the fixture publishes each flag on a different block.
        // A required late block becomes readable only after the worker signals.
        const auto check=[&](char kind,unsigned slot,unsigned bank,unsigned member,bool seeded,bool observed) {
            std::atomic<bool> decoded{replay ? observed : seeded};
            const auto selected=recorder.available(kind,slot,bank,member,n*64,decoded.load(),[&] {
                ++waits;
                std::jthread worker([&]{decoded.store(true);decoded.notify_one();});
                decoded.wait(false);
                return decoded.load();
            });
            return selected==seeded;
        };
        if (!check('V',1,2,mode=="wrong-cue" ? 76:75,n==1,n==0))return 2;
        if (!check('M',0,0,26,n!=2,n==2))return 3;
    }
    const int result=waits==(replay ? 3u:0u) ? 0:4;
    if (mode=="threaded-player") {
        recorder.finish();
        recorder.finish();
        std::_Exit(result);
    }
    return result;
}
