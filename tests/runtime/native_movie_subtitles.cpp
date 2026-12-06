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
    std::vector<std::uint8_t> wire{'A','T','1','F','M','V','0','9'};
    wire.insert(wire.end(),subtitles::retail_elf.begin(),subtitles::retail_elf.end());
    const auto append = [&](std::initializer_list<unsigned> words) {
        for (unsigned word : words) for (unsigned char lane=0; lane<4; ++lane)
            wire.push_back(static_cast<std::uint8_t>(word>>(lane*8)));
    };
    append({1,97,30000,1800,1000,640,448});
    wire.resize(wire.size()+32,0x73); // SFD identity is verified against the installed file
    append({1,29,107,12,13,2,1});
    wire.insert(wire.end(),{0,255,0,0});
    wire.insert(wire.end(),107-29,255);
    const auto parse=[](std::span<const std::uint8_t> input) {
        auto owner=std::make_shared_for_overwrite<std::uint8_t[]>(input.size());
        std::copy(input.begin(),input.end(),owner.get());
        return subtitles::parse(std::move(owner),input.size());
    };
    auto tracks=parse(wire);
    assert(tracks && tracks->size()==1);
    const auto &track=tracks->front();
    assert(track.patches.front().la.data()==track.wire.get()+wire.size()-82);
    std::vector<std::uint32_t> written(640*448,0x82102030u);
    for (unsigned n : {28u,107u,subtitles::no_picture})
        assert(!subtitles::apply(track,97,n,30000,640,448,written));
    assert(!subtitles::apply(track,92,29,30000,640,448,written));
    assert(!subtitles::apply(track,97,29,24000,640,448,written));
    assert(subtitles::apply(track,97,29,30000,640,448,written));
    for (unsigned i=0; i<written.size(); ++i)
        assert(written[i]==(i==13*640+12 ? 0x82ffffffu : 0x82102030u));
    assert(!parse(std::span(wire).first(wire.size()-1)));
    { auto bad=wire; bad[8]^=1; assert(!parse(bad)); }
    { auto bad=wire; bad[44]=92; assert(!parse(bad)); }
    { auto bad=wire; bad.push_back(0); assert(!parse(bad)); }
    // Zero runs skip bytes across a row and a literal can straddle two rows.
    // Only the indicated color channels belong to the authored matte.
    namespace credits = subtitles::ending94;
    credits::Matte matte{17,{}};
    constexpr std::array<std::uint8_t,6> packet{0x81,2,0x80,0x01,0,0x80};
    assert(credits::read_matte(matte,6,packet));
    auto erased=written;
    credits::erase_matte(matte,12,3,erased);
    auto expected=written;
    expected[17*640+12+16+7] &= 0xff000000u;
    expected[18*640+12] &= 0xff000000u;
    assert(erased==expected);
    assert(!credits::read_matte(matte,7,packet)); // underfilled output
    assert(!credits::read_matte(matte,5,packet)); // long final run
    assert(!credits::read_matte(matte,6,std::span(packet).first(3))); // truncated literal
    constexpr std::array<std::uint8_t,1> blank{0x85};
    assert(!credits::read_matte(matte,6,blank));
    // A one-pixel source glyph follows the decoded picture clock in both
    // adjacent output rows. Nearby original pixels and GS alpha are untouched.
    subtitles::Movie roll{};
    roll.record=99;
    roll.rate=30000;
    roll.frames=2698;
    roll.width=640;
    roll.height=448;
    auto &authored=roll.shurelia.emplace();
    authored.edge_fade.fill(255);
    constexpr unsigned x=550,y=35;
    for(auto *atlas:{&authored.matte,&authored.ink,&authored.keyline})
        atlas->lines.resize(subtitles::ending99::y1-subtitles::ending99::y0);
    for(auto *atlas:{&authored.matte,&authored.ink}) {
        atlas->lines[y-subtitles::ending99::y0]={x-subtitles::ending99::x0,0,1};
        static constexpr std::array<std::uint8_t,1> coverage{255};
        atlas->ink=coverage;
    }
    const auto pixel=[](unsigned x,unsigned y){return y*640+x;};
    std::fill(written.begin(),written.end(),0x8065791bu);
    auto picture=written;
    picture[pixel(x,y)]=0x80161616u;
    assert(subtitles::apply(roll,99,460,30000,640,448,written));
    assert(written==picture);
    std::fill(written.begin(),written.end(),0x8065791bu);
    picture=written;
    picture[pixel(x,y-1)]=0x80343434u;
    picture[pixel(x,y)]=0x80e0e0e0u;
    assert(subtitles::apply(roll,99,461,30000,640,448,written));
    assert(written==picture);
    assert(!subtitles::apply(roll,99,900,30000,640,448,written));
    assert(written==picture);
    std::puts("PASS movie subtitle pack, cue timing, pixel coverage and alpha preservation");
}
