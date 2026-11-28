#include "../native_cri_real_cue_handoff.hpp"

int main() {
    using namespace cue_handoff;
    std::array<std::uint8_t,16384> ram{};
    const QueueOwner first{{1024,6144},1},reset{{1024,6144},2};
    const ReadyPair ready{{{1024,4096},{6144,4096}}};
    const auto put=[&](std::uint32_t address,std::int16_t value) {
        const auto raw=std::uint16_t(value);
        ram[address]=std::uint8_t(raw);
        ram[address+1]=std::uint8_t(raw>>8);
    };
    for(std::size_t f=0;f<cue_frames;++f){
        put(first.addresses[0]+f*2,std::int16_t(-1-int(f)));
        put(first.addresses[1]+f*2,std::int16_t(30000-int(f)));
    }
    const auto baseline=ram;
    unsigned accepted=0,retired=0;
    bool accept_source=false;
    const auto accept=[&](const StereoPcm &pcm) {
        ++accepted;
        assert(retired==0);
        for(std::size_t f=0;f<cue_frames;++f) {
            assert(pcm[2*f]==-1-int(f));
            assert(pcm[2*f+1]==30000-int(f));
        }
        return accept_source;
    };
    const auto retire=[&]{assert(accept_source && accepted==2);++retired;};
    assert(!transfer_ready_pair(ram,ready,first,reset,accept,retire)); // stale after reset
    assert(!transfer_ready_pair(ram,ready,first,{{4096,6144},1},accept,retire)); // replaced queue
    assert(!transfer_ready_pair(ram,{{{1024,4096},{6144,4094}}},first,first,accept,retire));
    assert(!transfer_ready_pair(ram,{{{1024,4096},{2048,4096}}},{{1024,2048},1},
                               {{1024,2048},1},accept,retire)); // overlapping stereo spans
    assert(!transfer_ready_pair(ram,{{{1024,4096},{12290,4096}}},{{1024,12290},1},
                               {{1024,12290},1},accept,retire)); // range overflow
    assert(accepted==0&&retired==0&&ram==baseline);
    assert(!transfer_ready_pair(ram,ready,first,first,accept,retire)); // source refused
    assert(accepted==1&&retired==0&&ram==baseline);
    accept_source=true;
    assert(transfer_ready_pair(ram,ready,reset,reset,accept,retire));
    assert(accepted==2&&retired==1&&ram==baseline);
}
