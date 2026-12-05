#pragma once

#include <array>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace at1::workload_clock {

// The native SPU producer owns this clock. Only availability decisions cross
// the replay boundary. The real worker still reads the archive and decodes it.
class SourceAudioClock {
    struct Decision {
        unsigned long long block, tick, offset;
        unsigned frames, slot, bank, member;
        char kind;
        unsigned available;
    };
    struct Counts {
        unsigned long long ready{}, empty{}, waited{}, held{};
    };
    std::vector<Decision> events_;
    std::string path_;
    std::size_t cursor_{};
    unsigned long long block_{}, tick_{};
    unsigned frames_{};
    std::array<Counts,2> counts_{};
    bool record_{}, replay_{}, finished_{};

    [[noreturn]] void fail(const char *reason) const {
        std::fprintf(stderr,"[source-audio-clock] error=%s event=%zu block=%llu tick=%llu\n",
            reason,cursor_,block_,tick_);
        std::abort();
    }

public:
    SourceAudioClock() {
        const auto *record=std::getenv("AT1_TEST_AUDIO_RECORD");
        const auto *replay=std::getenv("AT1_TEST_AUDIO_REPLAY");
        record_=record && *record;
        replay_=replay && *replay;
        if (record_ && replay_) fail("two clock modes");
        if (!record_ && !replay_) return;
        path_=std::string(record_ ? record : replay)+".sources.tsv";
        if (!replay_) return;
        auto *file=std::fopen(path_.c_str(),"r");
        if (!file) fail("missing ADX decision tape");
        Decision event{};
        int fields;
        while ((fields=std::fscanf(file," %c %llu %llu %u %u %u %u %llu %u",
            &event.kind,&event.block,&event.tick,&event.frames,&event.slot,&event.bank,
            &event.member,&event.offset,&event.available))==9) {
            if ((event.kind!='M' && event.kind!='V') || event.available>1) fail("invalid ADX decision");
            events_.push_back(event);
        }
        if (fields!=EOF || std::ferror(file)) fail("invalid ADX decision tape");
        std::fclose(file);
    }

    ~SourceAudioClock() { finish(); }

    void finish() {
        if (finished_ || (!record_ && !replay_)) return;
        finished_=true;
        if (record_) {
            auto *file=std::fopen(path_.c_str(),"wx");
            if (!file) fail("cannot create ADX decision tape");
            for (const auto &e:events_)
                if (std::fprintf(file,"%c %llu %llu %u %u %u %u %llu %u\n",
                    e.kind,e.block,e.tick,e.frames,e.slot,e.bank,e.member,e.offset,e.available)<0)
                    fail("cannot write ADX decision tape");
            if (std::fclose(file)!=0) fail("cannot close ADX decision tape");
        } else if (cursor_!=events_.size()) fail("incomplete ADX decision replay");
        for (unsigned i=0;i<counts_.size();++i) {
            const auto &c=counts_[i];
            std::fprintf(stderr,"[source-audio-clock] lane=%s ready=%llu empty=%llu waited=%llu held=%llu events=%llu\n",
                i ? "voice" : "music",c.ready,c.empty,c.waited,c.held,c.ready+c.empty);
        }
    }

    void begin(unsigned long long tick,unsigned frames) {
        if (!record_ && !replay_) return;
        ++block_;
        tick_=tick;
        frames_=frames;
    }

    template<class Wait>
    bool available(char kind,unsigned slot,unsigned bank,unsigned member,unsigned long long offset,bool actual,Wait wait) {
        if (!record_ && !replay_) return actual;
        const Decision now{block_,tick_,offset,frames_,slot,bank,member,kind,unsigned(actual)};
        auto &counts=counts_[kind=='V'];
        bool visible=actual;
        if (record_) events_.push_back(now);
        else {
            if (cursor_>=events_.size()) fail("unexpected ADX decision");
            const auto &want=events_[cursor_];
            if (now.kind!=want.kind || now.block!=want.block || now.tick!=want.tick || now.offset!=want.offset ||
                now.frames!=want.frames || now.slot!=want.slot || now.bank!=want.bank || now.member!=want.member) {
                std::fprintf(stderr,"[source-audio-clock] expected=%c/%llu/%llu/%u/%u/%u/%u/%llu actual=%c/%llu/%llu/%u/%u/%u/%u/%llu\n",
                    want.kind,want.block,want.tick,want.frames,want.slot,want.bank,want.member,want.offset,
                    now.kind,now.block,now.tick,now.frames,now.slot,now.bank,now.member,now.offset);
                fail("ADX request or mixer cursor diverged");
            }
            visible=want.available;
            if (visible && !actual) {
                ++counts.waited;
                if (!wait()) fail("missing decoded ADX data at original mixer boundary");
            } else if (!visible && actual) ++counts.held;
        }
        ++cursor_;
        if (visible) ++counts.ready;
        else ++counts.empty;
        return visible;
    }
};

void finish_native_adx_clock();

}
