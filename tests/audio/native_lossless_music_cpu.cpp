#include "native_lossless_music.hpp"
#include <array>
#include <chrono>
#include <cassert>
#include <fstream>
#include <limits>
#include <vector>
using namespace ps2::iop::native_music;
using Bytes=std::vector<unsigned char>;
void u16(Bytes& b,unsigned n) { b.push_back(n);b.push_back(n>>8); }
void u32(Bytes& b,unsigned n) { u16(b,n);u16(b,n>>16); }
void tag(Bytes& b,const char* s) { for(int i=0;i<4;i++) b.push_back(s[i]); }
Bytes wav() {
    Bytes b;tag(b,"RIFF");u32(b,0);tag(b,"WAVE");
    tag(b,"JUNK");u32(b,1);b.push_back(99);b.push_back(0);
    tag(b,"fmt ");u32(b,16);u16(b,1);u16(b,2);u32(b,48000);u32(b,192000);u16(b,4);u16(b,16);
    tag(b,"data");u32(b,32);
    for(int i=0;i<8;i++) {u16(b,i==0?32768:i*100);u16(b,i==0?32767:-i*100);}
    unsigned n=b.size()-8;for(int i=0;i<4;i++)b[4+i]=n>>(8*i);return b;
}
void save(const std::filesystem::path& p,const Bytes& b) { std::ofstream f(p,std::ios::binary);f.write(reinterpret_cast<const char*>(b.data()),b.size()); }
int main(int argc,char** argv) {
    assert(argc==2);std::filesystem::path p=argv[1];auto b=wav();save(p,b);
    LosslessMusicCatalog c;assert(c.revision()==0);TrackKey key{7,17};
    assert(c.add(key,p));assert(c.revision()==1);
    assert(!c.add(key,p));assert(c.revision()==1);
    const auto& view=c;
    assert(view.tracks().size()==1&&view.tracks()[0].key.member==17);
    assert(!view.describe({7,18}));
    const auto meta=view.describe(key);assert(meta);
    assert(meta->sample_rate==48000&&meta->channels==2&&meta->frame_count==8&&!meta->loop);
    std::array<std::int16_t,8> l{},r{};assert(c.replace(key,0,l,r));
    assert(l[0]==-32768&&r[0]==32767);
    for(int i=1;i<8;i++)assert(l[i]==i*100&&r[i]==-i*100); // phase identity
    const auto oldl=l,oldr=r;
    assert(!c.replace(key,0,{},{}));
    std::vector<std::int16_t> big(8193),big2(8193);
    assert(!c.replace(key,0,big,big2));
    assert(!c.replace(key,0,std::span(big).first(8),std::span(big).subspan(1,8)));
    assert(!c.replace(key,1,l,r));assert(l==oldl&&r==oldr);
    assert(!c.replace({7,18},0,l,r));assert(l==oldl&&r==oldr);
    assert(!c.replace(key,0,l,l));assert(l==oldl);
    assert(!c.replace(key,0,std::span(l).first(7),r));
    assert(!c.replace(key,std::numeric_limits<std::uint64_t>::max(),l,r));
    assert(c.add({7,18},p,FrameLoop{2,5}));assert(c.revision()==2);
    const auto loopmeta=view.describe({7,18});assert(loopmeta&&loopmeta->frame_count==8);
    assert(loopmeta->loop&&loopmeta->loop->begin==2&&loopmeta->loop->end==5);
    assert(c.replace({7,18},3,l,r));
    const int want[]={3,4,2,3,4,2,3,4};for(int i=0;i<8;i++)assert(l[i]==want[i]*100&&r[i]==-want[i]*100);
    auto off=std::numeric_limits<std::uint64_t>::max();assert(c.replace({7,18},off,l,r));
    auto f=2+(off-2)%3;for(int i=0;i<8;i++){assert(l[i]==static_cast<int>(f*100));f=2+(f-1)%3;}
    assert(!c.add({7,19},p,FrameLoop{5,5}));assert(!c.add({7,19},p,FrameLoop{0,9}));
    // Parser rejects truncation, incompatible formats, bad sizes, malformed chunks.
    for(std::size_t n=0;n<b.size();n++) { auto truncated=Bytes(b.begin(),b.begin()+n);save(p,truncated);assert(!c.add({8,1},p)); }
    for(auto field: {30,32,34,38,42,44}) {auto bad=b;bad[field]^=1;save(p,bad);assert(!c.add({8,1},p));}
    auto bad=b;bad[50]=255;save(p,bad);assert(!c.add({8,1},p));
    save(p,b);assert(c.revision()==2);c.clear();assert(c.revision()==3);
    c.clear();assert(c.revision()==4);assert(!view.describe(key)&&!view.describe({7,18}));
    assert(meta->frame_count==8&&!meta->loop&&loopmeta->loop->end==5); // snapshots survive clear
    assert(c.add(key,p));assert(!c.replace({7,18},0,l,r));
    const auto manifest=p.parent_path()/"music.txt";
    auto config=[&](const std::string& text) {std::ofstream f(manifest);f<<text;};
    config("AT1_LOSSLESS_MUSIC_V3\r\n7 17 \"synthetic.wav\" 2 5 - -\r\n");
    const auto before_load=c.revision();assert(c.load_manifest(manifest));assert(c.revision()==before_load+1);
    assert(view.describe(key)->loop&&view.describe(key)->loop->end==5);
    assert(c.replace(key,3,l,r));assert(l[0]==300);
    for(const auto& row: {"7 17 \"../synthetic.wav\" - - - -", "7 17 \"/etc/passwd\" - - - -",
        "4294967296 17 \"synthetic.wav\" - - - -", "-1 17 \"synthetic.wav\" - - - -",
        "7 17 \"synthetic.wav\" - 5 - -", "7 17 \"synthetic.wav\" 2 99 - -", "7 17 \"missing.wav\" - - - -",
        "7 17 \"synthetic.wav\" - - - - extra", "7 17 \"synthetic.wav\" - - - -\n7 17 \"synthetic.wav\" - - - -"}) {
        config(std::string("AT1_LOSSLESS_MUSIC_V3\n")+row+"\n");const auto before_failed=c.revision();assert(!c.load_manifest(manifest));assert(c.revision()==before_failed);
        assert(c.replace(key,3,l,r)&&l[0]==300); // failed loads preserve active catalog
    }
    for (const auto* version : {"AT1_LOSSLESS_MUSIC_V1", "AT1_LOSSLESS_MUSIC_V2"}) {
        config(std::string(version)+"\n7 17 \"synthetic.wav\" - - - -\n");
        const auto revision=c.revision();assert(!c.load_manifest(manifest));assert(c.revision()==revision);
        assert(c.replace(key,3,l,r)&&l[0]==300);
    }
    config("AT1_LOSSLESS_MUSIC_V3\n");assert(!c.load_manifest(manifest));
    // Source windows preserve logical sample positions without rewriting files.
    LosslessMusicCatalog sliced;
    assert(sliced.add(key,p,{},SourceWindow{2,7}));
    assert(sliced.describe(key)->frame_count==5);
    std::array<std::int16_t,5> sl{},sr{};
    assert(sliced.replace(key,0,sl,sr));
    for(int i=0;i<5;++i)assert(sl[i]==(i+2)*100&&sr[i]==-(i+2)*100);
    sl.fill(111);sr.fill(-111);assert(!sliced.replace(key,1,sl,sr));
    for(int i=0;i<5;++i)assert(sl[i]==111&&sr[i]==-111);
    assert(!sliced.add({0,1},p,{},SourceWindow{7,9}));
    assert(!sliced.add({0,1},p,{},SourceWindow{7,7}));
    assert(!sliced.add({0,1},p,{},SourceWindow{0,UINT64_MAX}));
    config("AT1_LOSSLESS_MUSIC_V3\n7 17 \"synthetic.wav\" - - 2 7\n");
    assert(sliced.load_manifest(manifest)&&sliced.replace(key,0,sl,sr)&&sl[0]==200);
    for(const auto& tail:{"- - 2 -","- - 2 9","- - 2 2","- - -1 8","- - 0 18446744073709551616","- - 2 7 extra","- -","0 6 2 7"}) {
        config(std::string("AT1_LOSSLESS_MUSIC_V3\n7 17 \"synthetic.wav\" ")+tail+"\n");
        assert(!sliced.load_manifest(manifest));assert(sliced.replace(key,0,sl,sr)&&sl[0]==200);
    }
    config("AT1_LOSSLESS_MUSIC_V3\n7 17 \"synthetic.wav\" 1 4 2 7\n");
    assert(sliced.load_manifest(manifest));assert(sliced.replace(key,3,sl,sr));
    const int sw[]={500,300,400,500,300};for(int i=0;i<5;++i)assert(sl[i]==sw[i]&&sr[i]==-sw[i]);
    const auto nested=p.parent_path()/"pack";std::filesystem::create_directory(nested);
    std::error_code symlink_error;
    std::filesystem::create_symlink(p,nested/"escape.wav",symlink_error);
    if(!symlink_error) {
        { std::ofstream f(nested/"music.txt");f<<"AT1_LOSSLESS_MUSIC_V3\n7 17 \"escape.wav\" - - - -\n"; }
        assert(!c.load_manifest(nested/"music.txt"));
    }
    LosslessMusicCatalog many;
    for(unsigned i=0;i<128;++i){assert(many.add({9,i},p));assert(many.active_reader_count()==0);}
    for(unsigned lap=0;lap<2;++lap)for(unsigned i=0;i<128;++i){assert(many.replace({9,i},0,l,r));assert(l[0]==-32768&&r[0]==32767);assert(many.active_reader_count()<=4);}
    assert(many.active_reader_count()==4);
    // An evicted source replaced on disk must not silently rebind to new bytes.
    std::filesystem::last_write_time(p,std::filesystem::last_write_time(p)+std::chrono::seconds(2));
    l.fill(123);r.fill(-123);assert(!many.replace({9,0},0,l,r));assert(l[0]==123&&r[0]==-123);
    many.clear();assert(many.active_reader_count()==0);
    // Late I/O failure must leave caller's already decoded fallback intact.
    std::filesystem::resize_file(p,0);l.fill(123);r.fill(-123);
    assert(!c.replace(key,0,l,r));for(int i=0;i<8;i++)assert(l[i]==123&&r[i]==-123);
}
