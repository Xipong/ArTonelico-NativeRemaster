#include "at1_source_media.hpp"
#include <cassert>
#include <iostream>
#include <vector>

namespace media=at1::source_ui;
int main() {
    constexpr std::uint32_t object=0x200000;
    std::vector<std::uint8_t> ram(16*1024*1024);
    auto w16=[&](std::uint32_t p,std::uint16_t v){ram[p]=v;ram[p+1]=v>>8;};
    auto w32=[&](std::uint32_t p,std::uint32_t v){for(unsigned b=0;b<4;++b)ram[p+b]=v>>(8*b);};
    auto fixture=[&] {
        std::fill(ram.begin(),ram.end(),0);
        w32(object+4740,3);
        unsigned row=0;
        for(unsigned i:{2u,48u,98u}) {
            ram[0xc3f8a8+i]=1;
            w16(object+4540+2*row,i);w16(object+3330+8*row,3);
            w32(object+3332+8*row,0x10000+i);w32(0x8963d0+16*i,0x10000+i);w32(0x8963d4+16*i,200+i);
            ++row;
        }
    };
    fixture();const auto original=media::observe_music_rows(ram,object);assert(original);
    assert(original->count==3);
    assert((original->entries[0]==media::MusicRow{2,0x10002,202}));
    assert((original->entries[1]==media::MusicRow{48,0x10030,248}));
    assert((original->entries[2]==media::MusicRow{98,0x10062,298}));
    assert(original==media::observe_music_rows(ram,object));
    // The native snapshot captures media identity, not merely row count. An
    // accepted owner detects a changed track even when its label is unchanged.
    w32(0x8963d4+16*48,1234);auto changed=media::observe_music_rows(ram,object);
    assert(changed&&changed!=original&&changed->entries[1].track==1234);
    fixture();ram[0xc3f8a8+1]=1;assert(!media::observe_music_rows(ram,object));
    fixture();ram[0xc3f8a8+48]=0;assert(!media::observe_music_rows(ram,object));
    fixture();w16(object+4540,48);assert(!media::observe_music_rows(ram,object));
    fixture();w16(object+3330,2);assert(!media::observe_music_rows(ram,object));
    fixture();w32(object+3332,0x10003);assert(!media::observe_music_rows(ram,object));
    fixture();w32(object+4740,100);assert(!media::observe_music_rows(ram,object));
    fixture();w32(0x8963d0+32,0);assert(!media::observe_music_rows(ram,object));
    fixture();assert(!media::observe_music_rows({},object));
    assert(!media::observe_music_rows(ram,0));assert(!media::observe_music_rows(ram,UINT32_MAX-8));
    assert(!media::observe_music_rows(std::span<const std::uint8_t>(ram.data(),0xc3f8a8+98),object));
    // Fully unlocked and empty-list boundaries retain source ordering.
    fixture();unsigned row=0;
    for(unsigned i=0;i<99;++i) {
        ram[0xc3f8a8+i]=1;w16(object+4540+2*row,i);w16(object+3330+8*row,3);
        w32(object+3332+8*row,0x10000+i);w32(0x8963d0+16*i,0x10000+i);w32(0x8963d4+16*i,200+i);++row;
    }
    w32(object+4740,99);auto full=media::observe_music_rows(ram,object);
    assert(full&&full->count==99&&full->entries[98].ordinal==98);
    w32(object+4740,0);assert(!media::observe_music_rows(ram,object));
    auto movie_fixture=[&] {
        std::fill(ram.begin(),ram.end(),0);
        w32(object+3976,2);ram[0xc3f887+22]=1;
        unsigned row=0;
        for(unsigned i:{0u,22u}) {
            w16(object+3928+2*row,i);w16(object+3330+8*row,3);
            w32(object+3332+8*row,0x20000+i);w32(0x896a00+16*i,0x20000+i);
            w32(0x896a04+16*i,500+i);w32(0x896a08+16*i,600+i);w32(0x896a0c+16*i,700+i);++row;
        }
    };
    movie_fixture();const auto movies=media::observe_movie_rows(ram,object);assert(movies&&movies->count==2);
    assert((movies->entries[0]==media::MovieRow{0,0x20000,500,600,700})); // first movie is always present
    assert((movies->entries[1]==media::MovieRow{22,0x20016,522,622,722}));
    for(auto address:{0x896a04u,0x896a08u,0x896a0cu}) {
        movie_fixture();w32(address+16*22,1234);auto changed_movie=media::observe_movie_rows(ram,object);
        assert(changed_movie&&changed_movie!=movies); // video, music and sound identities all matter
    }
    movie_fixture();w16(object+3928,1);assert(!media::observe_movie_rows(ram,object));
    movie_fixture();ram[0xc3f887+21]=1;assert(!media::observe_movie_rows(ram,object));
    movie_fixture();ram[0xc3f887+22]=0;assert(!media::observe_movie_rows(ram,object));
    movie_fixture();w16(object+3328,1);assert(!media::observe_movie_rows(ram,object));
    movie_fixture();w32(0x896a00,0);assert(!media::observe_movie_rows(ram,object));
    movie_fixture();w32(object+3976,24);assert(!media::observe_movie_rows(ram,object));
    movie_fixture();assert(!media::observe_movie_rows({},object));
    assert(!media::observe_movie_rows(ram,0));assert(!media::observe_movie_rows(ram,UINT32_MAX-8));
    assert(!media::observe_movie_rows(std::span<const std::uint8_t>(ram.data(),0xc3f887+22),object));
    auto gallery_fixture=[&] {
        std::fill(ram.begin(),ram.end(),0);
        w32(object+4140,2);ram[0xc3f823+59]=1;w16(0x896b76,1);
        unsigned row=0;
        for(unsigned i:{0u,59u}) {
            w16(object+4020+2*row,i);w16(object+3330+8*row,3);
            w32(object+3332+8*row,0x30000+i);w32(0x896b70+12*i,0x30000+i);
            w16(0x896b74+12*i,800+i);w32(0x896b78+12*i,900+i);++row;
        }
    };
    gallery_fixture();const auto gallery=media::observe_gallery_rows(ram,object);assert(gallery&&gallery->count==2);
    assert((gallery->entries[0]==media::GalleryRow{0,0x30000,800,1,900})); // type 1 is always available
    assert((gallery->entries[1]==media::GalleryRow{59,0x3003b,859,0,959}));
    gallery_fixture();w16(0x896b74+12*59,1234);auto resources=media::observe_gallery_rows(ram,object);
    assert(resources&&resources!=gallery&&resources->entries[1].resource==1234);
    gallery_fixture();w16(0x896b76+12*59,2);auto types=media::observe_gallery_rows(ram,object);
    assert(types&&types!=gallery&&types->entries[1].type==2);
    gallery_fixture();w32(0x896b78+12*59,1234);auto tails=media::observe_gallery_rows(ram,object);
    assert(tails&&tails!=gallery&&tails->entries[1].tail==1234);
    gallery_fixture();w16(0x896b74+12*59,32768);assert(!media::observe_gallery_rows(ram,object));
    gallery_fixture();w16(0x896b76,0);assert(!media::observe_gallery_rows(ram,object));
    gallery_fixture();ram[0xc3f823+59]=0;assert(!media::observe_gallery_rows(ram,object));
    gallery_fixture();w16(object+4020,1);assert(!media::observe_gallery_rows(ram,object));
    gallery_fixture();w16(object+3330,2);assert(!media::observe_gallery_rows(ram,object));
    gallery_fixture();w32(0x896b70,0);assert(!media::observe_gallery_rows(ram,object));
    gallery_fixture();w32(object+4140,61);assert(!media::observe_gallery_rows(ram,object));
    gallery_fixture();assert(!media::observe_gallery_rows({},object));
    assert(!media::observe_gallery_rows(ram,0));assert(!media::observe_gallery_rows(ram,UINT32_MAX-8));
    assert(!media::observe_gallery_rows(std::span<const std::uint8_t>(ram.data(),0xc3f823+59),object));
    std::cout << "native media rows PASS: Music/Movie/Gallery ordering, identities, compact maps and malformed sources\n";
}
