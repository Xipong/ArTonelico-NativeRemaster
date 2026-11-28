#include "native_lossless_music.cpp"
#include <cassert>
#include <iostream>
using namespace ps2::iop::native_music;
static void expected(const std::int16_t* pcm,std::uint64_t at,std::size_t n){
 for(std::size_t i=0;i<n;++i){assert(pcm[i*2]==int((at+i)*7919%65536)-32768);assert(pcm[i*2+1]==int((at+i)*10427%65536)-32768);}
}
int main(int argc,char**argv){assert(argc==2);Source s;s.frames=20033;s.source_begin=13;s.playback_frames=17000;s.is_flac=true;
 assert(s.remember(std::filesystem::path(argv[1])));assert(!s.pcm_cache);assert(s.reopen());
 std::array<drflac_int16,128> pcm{};
 assert(s.read_flac_cached(13,pcm.data(),32,17013));expected(pcm.data(),13,32);
 assert(s.flac->currentPCMFrame==4109);
 assert(s.read_flac_cached(5013,pcm.data(),32,17013));expected(pcm.data(),5013,32);
 const auto cursor=s.flac->currentPCMFrame;assert(cursor==8205);
 // Two cue cursors alternate 200 times without moving the native FLAC decoder.
 for(unsigned i=0;i<200;++i){const auto at=i%2?13u:5013u;
  assert(s.read_flac_cached(at,pcm.data(),32,17013));expected(pcm.data(),at,32);assert(s.flac->currentPCMFrame==cursor);}
 assert(s.read_flac_cached(11013,pcm.data(),64,17013));expected(pcm.data(),11013,64);
 assert(s.read_flac_cached(13,pcm.data(),64,17013));expected(pcm.data(),13,64);
 s.close();assert(!s.pcm_cache&&s.cache_next==0);assert(s.reopen());
 // A short source/loop range may not prefetch the rest of an album frame window.
 assert(s.read_flac_cached(13,pcm.data(),33,46));expected(pcm.data(),13,33);
 assert(s.flac->currentPCMFrame==46);
 pcm.fill(123);assert(!s.read_flac_cached(13,pcm.data(),34,46));for(auto v:pcm)assert(v==123);
 assert(!s.read_flac_cached(UINT64_MAX,pcm.data(),1,20033));
 s.close();assert(!s.pcm_cache);
 std::cout<<"native FLAC 2-page cache:200 alternating cursors, exact PCM, bounded range, eviction/release PASS\n";
}
