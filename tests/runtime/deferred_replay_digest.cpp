#include "async_replay_record.hpp"

#include <cassert>
#include <semaphore>

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
Cpu g_cpu{};
static std::uint64_t clock;
std::uint64_t now() { return clock; }
}

namespace {
using namespace ps2;
struct HeldPixels final : DeviceRamBytes {
    bool available{}, allow_wait{};
    mutable unsigned copies{};
    bool readable() const override { return available; }
    void copy(std::size_t extent, std::size_t offset, std::span<std::uint8_t> out) const override {
        ++copies;
        assert((available || allow_wait) && extent == 4 && offset == 0 && out.size() == 4);
        std::fill(out.begin(), out.end(), 0xab);
    }
};
}

int main() {
    using namespace ps2;
    constexpr unsigned slices = 64, first = 801;
    constexpr unsigned base = (first % slices) * (kRamSize / slices) + 97;
    std::vector<std::uint64_t> reference, recorded;
    auto pixels = std::make_shared<HeldPixels>();
    for (const bool deferred : {false, true}) {
        quick::DigestSequence sequence;
        fill_ram(base, deferred ? 0 : 0xab, 4);
        if (deferred) publish_device_ram(base,4,pixels);
        auto &output = deferred ? recorded : reference;
        const auto emit = [&](std::uint64_t frame, std::uint64_t hash) {
            assert(frame == first + output.size());
            output.push_back(hash);
        };
        for (unsigned i = 0; i < 17; ++i) {
            const auto frame = first + i;
            g_cpu.pc = frame * 4;
            g_cpu.r[4].d[0] = frame;
            g_spr[0] = static_cast<std::uint8_t>(i);
            ps2::clock = frame * 17;
            sequence.sample(frame,emit);
            if (deferred && i < 5) assert(output.empty() && pixels->copies == 0);
            if (deferred && i == 5) pixels->available = true;
        }
        sequence.drain(true, emit);
    }
    assert(recorded == reference && recorded.size() == 17 && pixels->copies == 1);
    assert(ld8(base) == 0xab && pixels->copies == 2);
    auto stalled = std::make_shared<HeldPixels>();
    publish_device_ram(base,4,stalled);
    quick::DigestSequence bounded(128);
    std::vector<std::uint64_t> actual;
    const auto check=[&](std::uint64_t frame,std::uint64_t hash) {
        assert(frame==first+actual.size());actual.push_back(hash);
    };
    // Several complete ready runs and multiple revisions of the same
    // device source lie beyond the resident budget. The producer must never
    // resolve the unavailable receipt to admit another VBlank.
    for(unsigned i=0;i<800;++i) {
        if(i==193)fill_ram(base,0xab,4);
        bounded.sample(first+i,check);
    }
    assert(actual.empty() && !stalled->copies);
    stalled->available=true;
    bounded.drain(false,check);
    assert(actual.size()==800 && stalled->copies==4);
    ram_observe_all();
    quick::DigestSequence eager;
    for(unsigned i=0;i<actual.size();++i)
        eager.sample(first+i,[&](auto frame,auto hash){assert(actual[frame-first]==hash);});

    // Stall the file/digest owner at its first readiness probe. EE continues
    // publishing immutable observations, including a flush every 60 frames.
    // Compare the entire recording against the old synchronous journal path.
    struct BlockingPixels final : DeviceRamBytes {
        mutable std::atomic<bool> first_probe{true};
        std::atomic<bool> available{};
        mutable std::binary_semaphore entered{0}, resume{0};
        bool readable() const override {
            if(first_probe.exchange(false)) {
                entered.release();
                resume.acquire();
            }
            return available.load(std::memory_order_acquire);
        }
        void copy(std::size_t extent,std::size_t offset,std::span<std::uint8_t> out) const override {
            assert(available.load(std::memory_order_acquire));
            assert(extent==4 && offset==0 && out.size()==4);
            std::fill(out.begin(),out.end(),0xab);
        }
    };
    constexpr unsigned frames=128,check_every=15;
    const std::string header="ps2-inputs 2\ncheck-every 15 slices 64\nstart state test.state frame 800\n";
    const std::string trailer="e "+std::to_string(first+frames-1)+"\n";
    const auto set_frame=[](unsigned i) {
        const auto frame=first+i;
        g_cpu.pc=frame*4;
        g_cpu.r[4].d[0]=frame;
        g_spr[0]=static_cast<std::uint8_t>(i);
        ps2::clock=frame*17;
        return frame;
    };
    const auto pad=[](unsigned frame) {
        return "p1 "+std::to_string(frame)+" ffff 127 127 127 127 0 0 1 255 255\n";
    };
    const auto read_file=[](std::FILE *file) {
        assert(!std::fflush(file) && !std::fseek(file,0,SEEK_SET));
        std::string out;
        std::array<char,4096> chunk;
        while(const auto n=std::fread(chunk.data(),1,chunk.size(),file))
            out.append(chunk.data(),n);
        assert(!std::ferror(file));
        return out;
    };
    fill_ram(base,0xab,4);
    auto *oracle=std::tmpfile();
    assert(oracle);
    quick::ReplayJournal journal;
    quick::DigestSequence oracle_digest;
    const auto complete=[&](auto frame,auto chain) {
        if(frame%check_every==0)
            assert(journal.complete(oracle,frame,static_cast<std::uint32_t>(chain^(chain>>32))));
    };
    journal.buffer=header;
    assert(journal.flush(oracle));
    for(unsigned i=0;i<frames;++i) {
        const auto frame=set_frame(i);
        journal.buffer+=pad(frame);
        if(frame%check_every==0)journal.checkpoint(frame);
        oracle_digest.sample(frame,complete);
        if((i+1)%60==0)assert(journal.flush(oracle));
    }
    oracle_digest.drain(true,complete);
    journal.buffer+=trailer;
    assert(journal.flush(oracle));
    const auto expected=read_file(oracle);
    assert(!std::fclose(oracle));
    for(bool seekable : {true,false}) {
        auto receipt=std::make_shared<BlockingPixels>();
        publish_device_ram(base,4,receipt);
        auto *file=std::tmpfile();
        assert(file);
        quick::AsyncReplayRecord sink(file,seekable);
        assert(sink.flush(header,quick::ReplayDrain::available));
        for(unsigned i=0;i<frames;++i) {
            const auto frame=set_frame(i);
            assert(sink.post(quick::capture_frame_digest(frame),pad(frame),(i+1)%60==0));
            if(i==0)receipt->entered.acquire();
        }
        assert(sink.pending_bytes()>0);
        receipt->resume.release();
        // Drain the inbox but leave unavailable checkpoint slices outstanding.
        assert(sink.flush({},quick::ReplayDrain::available));
        receipt->available.store(true,std::memory_order_release);
        assert(sink.flush(trailer,quick::ReplayDrain::required));
        // Test-only borrow after the explicit flush receipt: the worker is
        // quiescent and its next operation is close, never another write.
        assert(read_file(file)==expected);
        sink.close();
        // A closed inbox has no worker left to acknowledge a flush.
        assert(!sink.flush());
        assert(!sink.post(quick::capture_frame_digest(first),{},false));
        assert(!sink.failed() && !sink.pending_bytes());
        ram_observe_all();
    }
}
