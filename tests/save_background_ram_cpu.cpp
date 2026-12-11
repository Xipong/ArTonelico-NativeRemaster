#include "at1_save_phase_art.hpp"
#include <cassert>
#include <fstream>
#include <iostream>

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{};
}
namespace art=ps2::at1_save_phase_art;
using namespace ps2;

int main(int argc,char **argv) {
    assert(argc==2 || argc==3);
    // The input is a valid localization package; no proprietary pixels.
    std::vector<std::uint8_t> data{'A','T','1','S','A','V','B','1'};
    const auto append=[&](std::uint64_t value,unsigned n) {
        while(n--) {data.push_back(std::uint8_t(value));value>>=8;}
    };
    for(auto field:{art::width,art::height,art::x0,art::y0,art::x1,art::y1})append(field,2);
    for(unsigned i=0;i<3;++i) {
        append(6+i,4);append(1,4);append(5,4);append(art::guard[i],8);
        append(0x4433220000,5);
    }
    append(ps2::crc32(data),4);
    std::ofstream out(argv[1],std::ios::binary);
    out.write(reinterpret_cast<const char *>(data.data()),data.size());
    out.close();
    assert(out && os::set_env("PS2_AT1_SAVE_BG_LOCALE",argv[1]));
    auto pack=art::parse(data);
    assert(pack.valid);

    namespace revisions=source_memory_revision;
    constexpr auto proof=revisions::Proof::battle_stats_font;
    constexpr auto other=revisions::Proof::battle_burst_font;
    constexpr unsigned watched=0x49da60,watched_bytes=220;
    static_assert(revisions::covers_data(proof,watched,watched_bytes));
    revisions::replace_ram(g_ram);
    for(const unsigned pixel:{watched-1,watched+watched_bytes-1}) {
        // The canonical admitted writer must notify even a first/last-byte
        // overlap. This tests its RAM commit without inventing stock pixels.
        const auto image=pixel-art::offset(art::x0,art::y0);
        const std::array<std::uint8_t,4> original{0,0,0,0xa5};
        copy_to_ram(pixel,original.data(),original.size());
        const auto watched_byte=pixel<watched?watched:pixel;
        revisions::CachedCheck retained;
        unsigned scans=0;
        const auto matches=[&] {
            return retained.matches(revisions::revision(g_ram,proof),[&] {
                ++scans;return *ram_access_range(watched_byte,1)==0;
            });
        };
        assert(matches() && matches() && scans==1);
        const auto before=revisions::revision(g_ram,proof),unrelated_revision=revisions::revision(g_ram,other);
        const std::array<art::Pixel,1> unchanged{{{0,{0,0,0}}}};
        art::detail::commit_pixels(image,{});
        art::detail::commit_pixels(image,unchanged);
        assert(revisions::revision(g_ram,proof)==before && matches() && scans==1);
        art::detail::commit_pixels(image,pack.phases[0]);
        assert(revisions::revision(g_ram,proof)==before+1 && !matches() && scans==2);
        assert(revisions::revision(g_ram,other)==unrelated_revision);
        assert(g_ram[pixel]==0x22 && g_ram[pixel+1]==0x33 && g_ram[pixel+2]==0x44 && g_ram[pixel+3]==0xa5);
        art::detail::commit_pixels(image,pack.phases[0]);
        assert(revisions::revision(g_ram,proof)==before+1 && !matches() && scans==2);
    }

    constexpr unsigned stack=0x100000,rgb=watched-art::offset(art::x0,art::y0),backing=rgb-0x6b640;
    constexpr unsigned unrelated=0x1e00000;
    fill_ram(rgb,0,art::bytes);
    Cpu c{};
    c.r[31].w[0]=0x134248;
    c.r[29].w[0]=stack;
    c.r[23].w[0]=rgb;
    const auto store=[](unsigned address,unsigned value) {
        for(unsigned i=0;i<4;++i)g_ram[address+i]=std::uint8_t(value>>(8*i));
    };
    bool late=false;
    const auto later=[&] {
        late=false;
        return defer_ram_write(unrelated,1,[&](std::uint8_t *p){late=true;*p=31;});
    };
    const auto rejected=later();
    const auto rejected_revision=revisions::revision(g_ram,proof);
    art::before_pack(c); // mismatched return chain
    assert(!late && revisions::revision(g_ram,proof)==rejected_revision);
    ram_observe_through(rejected);
    assert(late);

    store(stack+80,0x134b98);
    store(stack+104,0x134c94);
    store(stack+128,0x30bfcc);
    store(0xc3ee20,6);
    store(0xc3ee24,6);
    store(0xa7d628,art::width);
    store(0xa7d62c,art::height);
    store(0xa7d630,1);
    store(0x58e058,backing);

    bool pixel=false;
    const auto far_end=rgb+art::bytes-4;
    defer_ram_write(far_end,1,[&](std::uint8_t *p){pixel=true;*p=109;});
    const auto matched=later();
    const auto stock_revision=revisions::revision(g_ram,proof);
    art::before_pack(c);
    // Even the last macroblock is needed for the full-frame guard, but
    // unrelated later writes are not. Wrong stock pixels cannot be edited.
    assert(pixel && g_ram[far_end]==109 && !late && revisions::revision(g_ram,proof)==stock_revision);
    assert(g_ram[rgb+art::offset(art::x0,art::y0)]==0);
    ram_observe_through(matched);
    assert(late);

    if(argc==3) {
        // Optional privately supplied SAVE_BG1 macroblock RGBA. The unchanged
        // production hashes authenticate it; no fixture guard override exists.
        std::ifstream input(argv[2],std::ios::binary);
        const std::vector<std::uint8_t> frame{std::istreambuf_iterator<char>(input),{}};
        assert(input.is_open() && frame.size()==art::bytes);
        const auto image=watched-art::offset(art::x0,art::y0);
        copy_to_ram(image,frame.data(),frame.size());
        store(0x58e058,image-0x6b640);
        const std::array<std::uint8_t,3> original{g_ram[watched],g_ram[watched+1],g_ram[watched+2]};
        const auto alpha=g_ram[watched+3];
        pack.phases[0][0].rgb=original;
        pack.phases[0][0].rgb[0]^=1;
        revisions::CachedCheck retained;
        const auto matches=[&] {
            return retained.matches(revisions::revision(g_ram,proof),[&] {
                return std::equal(original.begin(),original.end(),ram_access_range(watched,original.size()));
            });
        };
        assert(matches());
        const auto before=revisions::revision(g_ram,proof);
        const auto stock=later();
        assert(art::draw_source(stack,image,pack));
        assert(!late && !matches() && revisions::revision(g_ram,proof)==before+1 && g_ram[watched+3]==alpha);
        ram_observe_through(stock);
        assert(late);
    }
    std::cout<<"save RGB writer: exact subscribed overlaps, no-op/rejection, alpha and deferred isolation; stock_draw_source="
        <<(argc==3?"passed":"not supplied")<<'\n';
}
