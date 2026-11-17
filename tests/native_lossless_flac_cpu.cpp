#include "native_lossless_music.hpp"
#include <array>
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <limits>
using namespace ps2::iop::native_music;
int main(int argc,char** argv) {
    assert(argc==2);std::filesystem::path root=argv[1];LosslessMusicCatalog c;
    assert(c.add({1,1},root/"source.wav"));assert(c.add({1,2},root/"source.flac"));
    auto d=c.describe({1,2});assert(d&&d->frame_count==10000&&d->sample_rate==48000&&d->channels==2);
    std::array<std::int16_t,1024> wl{},wr{},fl{},fr{};
    for(auto offset: {0u,1024u,4095u,8191u,8976u,1u,0u}) {
        assert(c.replace({1,1},offset,wl,wr)&&c.replace({1,2},offset,fl,fr));assert(wl==fl&&wr==fr);
    }
    assert(!c.replace({1,2},9999,fl,fr));assert(wl==fl&&wr==fr);
    assert(c.add({2,1},root/"source.wav",FrameLoop{51,317}));
    assert(c.add({2,2},root/"source.flac",FrameLoop{51,317}));
    for(auto offset: {std::uint64_t(0),std::uint64_t(310),std::uint64_t(999999),std::numeric_limits<std::uint64_t>::max()}) {
        assert(c.replace({2,1},offset,wl,wr)&&c.replace({2,2},offset,fl,fr));assert(wl==fl&&wr==fr);
    }
    const auto revision=c.revision();
    for(const auto& entry:std::filesystem::directory_iterator(root/"rejected")) {
        assert(!c.add({3,1},entry.path()));assert(c.revision()==revision);
    }
    for(const auto& entry:std::filesystem::directory_iterator(root/"late")) {
        LosslessMusicCatalog damaged;if(!damaged.add({1,1},entry.path()))continue;
        bool failed=false;
        for(unsigned offset=0;offset<10000;offset+=1024) {
            const auto n=std::min<unsigned>(1024,10000-offset);
            fl.fill(123);fr.fill(-456);const auto before_l=fl,before_r=fr;
            if(!damaged.replace({1,1},offset,std::span(fl).first(n),std::span(fr).first(n))) {
                assert(fl==before_l&&fr==before_r);failed=true;break;
            }
            assert(c.replace({1,1},offset,std::span(wl).first(n),std::span(wr).first(n)));
            for(unsigned i=0;i<n;++i)assert(fl[i]==wl[i]&&fr[i]==wr[i]); // never a shifted later frame
        }
        assert(failed);
    }
    LosslessMusicCatalog many;
    for(unsigned i=0;i<64;++i){assert(many.add({9,i},root/(i%2?"source.flac":"source.wav")));assert(many.active_reader_count()==0);}
    for(unsigned lap=0;lap<2;++lap)for(unsigned i=0;i<64;++i){
        const unsigned at=(i*117+lap*31)%8000;
        assert(many.replace({9,i},at,fl,fr)&&c.replace({1,1},at,wl,wr));assert(fl==wl&&fr==wr);assert(many.active_reader_count()<=4);
    }
    assert(many.active_reader_count()==4);many.clear();assert(many.active_reader_count()==0);
    assert(c.load_manifest(root/"music.txt"));assert(c.replace({1,2},17,fl,fr));
}
