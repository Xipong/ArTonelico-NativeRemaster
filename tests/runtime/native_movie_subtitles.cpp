#include "at1_fmv_subtitles.hpp"

#include <cassert>
#include <cstdio>
#include <vector>

namespace subtitles = ps2::renderer::at1_fmv::subtitles;

static void compare_pitched(const subtitles::Movie &track,unsigned frame,bool card=false) {
    const auto width=track.width,height=track.height,pitch=width+37;
    constexpr auto padding=0xdeadbeefu;
    std::vector<std::uint32_t> compact(width*height),pitched(pitch*height,padding);
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        // The retail credit compositor first verifies a neutral background.
        auto rgb=(x*611u+y*377779u)&0x00ffffffu;
        if (track.cast || track.ending31) rgb=0;
        pitched[y*pitch+x]=compact[y*width+x]=0x7f000000u|rgb;
    }
    assert(subtitles::apply(track,track.record,frame,track.rate,width,height,compact,card));
    assert(subtitles::apply(track,track.record,frame,track.rate,width,height,pitched,card,pitch));
    for (unsigned y=0;y<height;++y) {
        const auto row=std::span(pitched).subspan(y*pitch,pitch);
        assert(std::ranges::equal(row.first(width),std::span(compact).subspan(y*width,width)));
        assert(std::ranges::all_of(row.subspan(width),[](auto p){return p==padding;}));
    }
}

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
    // Recovery reads horizontal, vertical and diagonal endpoints in this same
    // image. Its compact coverage mask has an independent row pitch.
    auto masked=track;
    constexpr std::array<std::uint8_t,4> mask{255,0,192,160};
    masked.patches.front().la=mask;
    compare_pitched(masked,29,true);
    masked.patches.front().outline=std::span(mask).first(2);
    compare_pitched(masked,29);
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
    subtitles::Movie cast_roll{};
    cast_roll.record=94;cast_roll.rate=30000;cast_roll.frames=2000;
    cast_roll.width=640;cast_roll.height=448;
    auto &cast=cast_roll.cast.emplace();
    std::vector<std::uint8_t> cast_ink(credits::w*credits::h,255);
    cast.ink=cast_ink;cast.fade.fill(255);cast.mattes.resize(credits::end);
    compare_pitched(cast_roll,192);
    auto &vocal=cast_roll.vocal.emplace();
    std::vector<std::uint8_t> vocal_ink(credits::vocal::w*credits::vocal::h,255);
    vocal.ink=vocal_ink;vocal.mattes.resize(credits::vocal::stop-credits::vocal::begin);
    compare_pitched(cast_roll,493);
    constexpr std::array<std::uint8_t,1> bright{255};
    auto &staff=cast_roll.staff.emplace();
    staff.lines.resize(credits::staff::y1-credits::staff::y0);
    staff.lines[4]={7,0,1};staff.ink=bright;
    compare_pitched(cast_roll,credits::staff::reference);
    subtitles::Movie band_roll{};
    band_roll.record=95;band_roll.rate=30000;band_roll.frames=subtitles::ending95::frames;
    band_roll.width=640;band_roll.height=448;
    auto &bands=band_roll.ending31.emplace();
    bands.fade.fill(255);
    bands.atlas.lines.resize(subtitles::ending95::y1-subtitles::ending95::y0);
    bands.atlas.lines.front()={7,0,1};bands.atlas.ink=bright;
    compare_pitched(band_roll,subtitles::ending95::reference);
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
    compare_pitched(roll,461);
    assert(!subtitles::apply(roll,99,900,30000,640,448,written));
    assert(written==picture);
    std::puts("PASS movie subtitle pack, cue timing, pixel coverage and alpha preservation");
}
