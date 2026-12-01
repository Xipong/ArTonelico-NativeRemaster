#include "at1_fmv_subtitles.hpp"

#include <cassert>
#include <cstdio>
#include <vector>

namespace subtitles = ps2::renderer::at1_fmv::subtitles;

int main() {
    // The movie draw counter can repeat while the decoded stream clock moves.
    // A subtitle cue is selected only by an exact supported CRI picture time.
    for (unsigned rate : {24000u,30000u}) {
        assert(subtitles::source_picture(90000,rate)==90);
        assert(subtitles::source_picture(0,rate)==0);
        assert(subtitles::source_picture(90001,rate)==subtitles::no_picture);
        assert(subtitles::source_picture(0xffffffffu,rate)==subtitles::no_picture);
    }
    assert(subtitles::source_picture(90000,60000)==subtitles::no_picture);
    std::vector<std::uint8_t> wire{'A','T','1','F','M','V','0','1'};
    wire.insert(wire.end(),subtitles::retail_elf.begin(),subtitles::retail_elf.end());
    const auto append = [&](std::initializer_list<unsigned> words) {
        for (unsigned word : words) for (unsigned char lane=0; lane<4; ++lane)
            wire.push_back(static_cast<std::uint8_t>(word>>(lane*8)));
    };
    append({1,97,30000,1800,1000,640,448});
    wire.resize(wire.size()+32,0x73); // SFD source binding is checked by the disc consumer
    append({1,29,107,12,13,2,1});
    wire.insert(wire.end(),{110,255,255,0});
    auto tracks=subtitles::parse(wire);
    assert(tracks && tracks->size()==1);
    const auto &track=tracks->front();
    std::vector<std::uint32_t> written(640*448,0x82102030u);
    for (unsigned n : {28u,107u,subtitles::no_picture})
        assert(!subtitles::apply(track,97,n,30000,640,448,written));
    assert(!subtitles::apply(track,92,29,30000,640,448,written));
    assert(!subtitles::apply(track,97,29,24000,640,448,written));
    assert(subtitles::apply(track,97,29,30000,640,448,written));
    for (unsigned i=0; i<written.size(); ++i)
        assert(written[i]==(i==13*640+12 ? 0x826e6e6eu : 0x82102030u));
    assert(!subtitles::parse(std::span(wire).first(wire.size()-1)));
    { auto bad=wire; bad[8]^=1; assert(!subtitles::parse(bad)); }
    { auto bad=wire; bad[44]=92; assert(!subtitles::parse(bad)); }
    { auto bad=wire; bad.push_back(0); assert(!subtitles::parse(bad)); }
    std::puts("PASS movie subtitle pack, cue timing, pixel coverage and alpha preservation");
}
