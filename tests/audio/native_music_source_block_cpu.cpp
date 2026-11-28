#include "native_music_source_block.hpp"
#include <cassert>
#include <iostream>
#include <stdexcept>
#include <vector>
using namespace ps2::iop::native_music;

struct Source final : PcmSource {
    std::uint64_t epoch=1;
    unsigned reads=0;
    bool fail=false,throwing=false,mutate=false;
    std::uint64_t revision() const noexcept override {return epoch;}
    std::optional<TrackDescription> describe(TrackKey) const override {return TrackDescription{48000,2,8192,{},16};}
    bool replace(TrackKey key,std::uint64_t at,std::span<std::int16_t> left,std::span<std::int16_t> right) override {
        ++reads;
        for(std::size_t i=0;i<left.size();++i) {
            left[i]=std::int16_t(key.member+at+i);right[i]=-left[i];
        }
        if(mutate)++epoch;
        if(throwing)throw std::runtime_error("partial decoder failure");
        return !fail;
    }
};

int main() {
    Source source;
    StereoSourceBlock block;
    assert(block.samples().empty());
    assert(block.prepare(source,1,{0,17},2048,256,256));
    const auto initial=std::vector<std::int16_t>(block.samples().begin(),block.samples().end());
    // No queue space yet: every retry must reuse exactly the staged PCM.
    for(unsigned i=0;i<1000;++i)assert(block.prepare(source,1,{0,17},2048,256,256));
    assert(source.reads==1);
    assert(std::equal(initial.begin(),initial.end(),block.samples().begin()));
    for(unsigned i=0;i<256;++i)assert(initial[2*i]==int(2065+i)&&initial[2*i+1]==-int(2065+i));
    block.discard();assert(block.samples().empty()); // accepted by the transport
    assert(block.prepare(source,1,{0,17},2304,13,256));
    assert(source.reads==2 && block.samples().size()==512);
    for(unsigned i=0;i<13;++i)assert(block.samples()[2*i]==int(2321+i)&&block.samples()[2*i+1]==-int(2321+i));
    for(unsigned i=26;i<512;++i)assert(block.samples()[i]==0); // one finite tail, no stale samples
    source.epoch=2;
    assert(!block.prepare(source,1,{0,17},2304,13,256));
    assert(block.samples().empty()&&source.reads==2); // revoked before queue retry
    assert(block.prepare(source,2,{0,17},0,2048,2048));assert(source.reads==3);
    Source other;
    assert(block.prepare(other,1,{0,17},0,2048,2048));assert(other.reads==1); // identity is not revision alone
    for(unsigned mode=0;mode<3;++mode) {
        source.fail=mode==0;source.throwing=mode==1;source.mutate=mode==2;
        assert(!block.prepare(source,source.epoch,{0,17},4096,256,256));
        assert(block.samples().empty()); // partial/throwing/stale decoder output is never publishable
    }
    source.fail=source.throwing=source.mutate=false;
    const auto reads=source.reads;
    for(const auto &[valid,padded]:{std::pair{0u,256u},std::pair{257u,256u},std::pair{2049u,2049u}}) {
        assert(!block.prepare(source,source.epoch,{0,17},0,valid,padded));assert(block.samples().empty());
    }
    assert(source.reads==reads);
    assert(block.prepare(source,source.epoch,{0,18},0,1,256));
    assert(block.samples()[0]==18&&block.samples()[1]==-18);
    std::cout<<"native PCM blocks: 1000 backpressure retries use one read; tail, failure and revocation PASS\n";
}
