// Source lifetime/performance witness through Consumer and actual native GS locate/CLUT.
// Synthetic texture bytes, no game/GPU/FPS assertion.
#define AT1_HD_HELPERS_ONLY
#include "native_hd_cpu.cpp"
#include <chrono>

namespace sourcecache {
using namespace hdtest;
void churn(const std::filesystem::path &root) {
    auto s=source(PSMT4HH,8,8,0,0,0,0,0x1300,4);
    feed_source(s);
    std::size_t reads=0;
    at1::hd::Consumer c([&](auto p,auto bp,auto bw,auto x,auto y){++reads;return hd_locate(p,bp,bw,x,y);});
    c.configure(root.string());
    const std::uint32_t tex[11]={0x1300,4,PSMT4HH,0,0,256,0,256*256,0,0,4};
    const std::uint32_t pal[11]={1024,1,PSMCT32,0,0,16,0,256,0,0,32};
    const std::uint32_t low[11]={0x1300,4,PSMCT24,0,0,64,0,64*32,0,0,24};
    std::uint32_t clut[10]={0,s.request.slot,1024,PSMCT32,0,0,0,0,0,0};
    c.upload(tex,s.bytes);c.upload(pal,bytes(1024,17));c.palette_load(clut);
    std::string key;c.lookup(s.request,&key);
    check(key==expected(s),"churn baseline differs from actual native key oracle");
    const auto original=s.request;const auto original_key=key;
    std::size_t churn_reads=0;std::int64_t elapsed=0;
    constexpr unsigned repeats=24;
    for(unsigned i=0;i<repeats;++i) {
        auto p=state(PSMCT32,1024,1,0,0,16,16);auto data=bytes(1024,118+i);
        const auto previous=g_clut_slot;
        feed(p,data);load_clut(s.request.tex0,0);finish();s.request.slot=g_clut_slot;
        check(previous!=s.request.slot,"fixture did not execute real CLUT-slot rotation");
        c.upload(pal,data);clut[0]=previous;clut[1]=s.request.slot;c.palette_load(clut);
        c.upload(low,bytes(64*32*3,500+i));
        c.invalidate(0x1300ull*256,0x1300ull*256+8192,0x00ffffffu);
        reads=0;const auto start=std::chrono::steady_clock::now();c.lookup(s.request,&key);
        elapsed+=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count();
        churn_reads+=reads;
        check(key==expected(s) && key!=original_key,"fresh/historical palette key conflated during churn");
        check(key.substr(0,key.find('-'))==original_key.substr(0,original_key.find('-')),"stable high-plane source digest changed");
    }
    c.lookup(original,&key);check(key==original_key,"churn overwrote historical CLUT slot");
    std::printf("SOURCE_HASH_CHURN repeats=%u source=256x256_T4HH expensive_locates=%zu lookup_elapsed_us=%lld DDS=negative_file_miss real_gpu=NOT_RUN\n",repeats,churn_reads,static_cast<long long>(elapsed));
    check(churn_reads==0,"stable coherent source rehashed under real palette-slot/revision + low24 churn");
}
std::string oracle(const Source &s) {
    if (((s.request.tex0>>20)&63)!=PSMCT32) return expected(s);
    namespace st=ps2::gs::gpu::replacement;
    const auto r=st::source_region(s.request.tex0,s.request.clamp);
    const auto w=r.width?r.width:1u<<((s.request.tex0>>26)&15),h=r.height?r.height:1u<<((s.request.tex0>>30)&15);
    const auto bp=unsigned(s.request.tex0&16383),bw=unsigned((s.request.tex0>>14)&63);
    Bytes b;
    if(w<8 || h<8 || r.width || r.y) {
        const auto left=r.x&~7u,offset=r.x-left;
        for(unsigned y=0;y<h;++y) for(unsigned i=0;i<w*4;++i) {
            const auto at=offset+i,v=read_pixel(PSMCT32,bp,bw,left+at/4,r.y+y);
            b.push_back(std::uint8_t(v>>((at&3u)*8)));
        }
    } else for(unsigned y=0;y<h;y+=8) for(unsigned x=0;x<w;x+=8) {
        const auto word=hd_locate(PSMCT32,bp,bw,x,y).word&~63u;
        b.insert(b.end(),memory()+word*4,memory()+word*4+256);
    }
    return artonelico::hd::ReplacementKey::from_compatible_hashes(XXH3_64bits(b.data(),b.size()),0,s.request.tex0,s.request.texa,r.width,r.height).lookup_name();
}
struct Fixture {
    Source s;
    std::size_t reads=0;
    at1::hd::Consumer c;
    unsigned psm,bp,bw,side;
    Fixture(const std::filesystem::path &root,unsigned format,unsigned base=0x1300,unsigned exp=5):
        s(source(format,exp,exp,0,0,0,0,base,2)),
        c([this](auto p,auto b,auto w,auto x,auto y){++reads;return hd_locate(p,b,w,x,y);}),
        psm(format),bp(base),bw(2),side(1u<<exp) { c.configure(root.string());restore(); }
    void restore() {
        const auto data=bytes(side*side*4,77);
        const std::uint32_t full[11]={bp,bw,PSMCT32,0,0,side,0,side*side,0,0,32};
        c.upload(full,data);feed(state(PSMCT32,bp,bw,0,0,side,side),data);
        feed_source(s);
        const std::uint32_t tex[11]={bp,bw,psm,0,0,side,0,side*side,0,0,ps2::gs::gpu::bits_per_pixel(psm)};
        const std::uint32_t pal[11]={1024,1,PSMCT32,0,0,16,0,256,0,0,32};
        c.upload(tex,s.bytes);c.upload(pal,bytes(1024,17));palette();
    }
    void palette() {
        const std::uint32_t clut[10]={s.request.slot,s.request.slot,1024,PSMCT32,0,0,psm==PSMT8 || psm==PSMT8H,0,0,0};
        c.palette_load(clut);
    }
    std::string key(const at1::hd::Request &r) { reads=0;std::string k;c.lookup(r,&k);return k; }
    std::string key() { return key(s.request); }
};
void lifetime(const std::filesystem::path &root,unsigned psm,unsigned bp=0x1300,unsigned exp=5) {
    Fixture f(root,psm,bp,exp);auto &s=f.s;auto &c=f.c;
    const auto original=f.key();check(original==oracle(s),"lifetime baseline differs from native bytes/CLUT");
    f.palette();check(f.key()==original && !f.reads,"unchanged palette revision rehashed coherent source");
    const std::uint32_t tex[11]={bp,2,psm,0,0,f.side,0,f.side*f.side,0,0,ps2::gs::gpu::bits_per_pixel(psm)};
    c.upload(tex,s.bytes);f.palette();
    check(f.key()==original && !f.reads,"identical known source upload changed source lifetime");
    auto changed_meta=s;changed_meta.request.tex0^=1ull<<34;changed_meta.request.texa^=1;
    check(f.key(changed_meta.request)==oracle(changed_meta) && !f.reads,"TCC/TEXA forced source reread or changed key contract");
    auto mip=s.request;mip.mipmapped=true;check(f.key(mip).empty() && !f.reads,"cached source bypassed mip refusal");
    if (psm!=PSMCT32) {
        auto unknown=s.request;unknown.slot=at1::hd::Consumer::slots-1;
        check(f.key(unknown).empty() && !f.reads,"cached source bypassed unknown historical CLUT refusal");
    }
    const std::uint32_t unrelated[11]={0x2400,2,PSMCT32,0,0,1,0,1,0,0,32};
    c.upload(unrelated,bytes(4,99));c.invalidate(0x2400ull*256,0x2400ull*256+4);
    check(f.key()==original && !f.reads,"unrelated physical page invalidated source digest");
    const auto first=hd_locate(psm,bp,2,0,0).word;
    const bool high=psm==PSMT4HH || psm==PSMT4HL || psm==PSMT8H;
    if (high) {
        const auto disjoint=psm==PSMT4HH?0x0fffffffu:psm==PSMT4HL?0xf0ffffffu:0x00ffffffu;
        c.invalidate(std::uint64_t(first)*4,std::uint64_t(first)*4+8192,disjoint);
        check(f.key()==original && !f.reads,"disjoint physical plane changed high source lifetime");
        // A CT32 upload rewrites all masks but only changes low24 DATA; its
        // unchanged known high bits must not retire the source digest either.
        Bytes color(4);put32(color,0,read_pixel(PSMCT32,bp,2,0,0)^1u);
        const std::uint32_t full[11]={bp,2,PSMCT32,0,0,1,0,1,0,0,32};
        c.upload(full,color);reference(state(PSMCT32,bp,2,0,0,1,1),color);
        check(f.key()==original && !f.reads,"unchanged high bits of full-word upload changed source lifetime");
    }
    // Different source-region descriptors must bind their actual read pages,
    // including CT32's byte-offset (not x*4) contract, then reuse independently.
    auto region=s;region.request.clamp=2ull|(3ull<<4)|(13ull<<14)|(2ull<<2)|(5ull<<24)|(17ull<<34);
    check(f.key(region.request)==oracle(region) && f.reads,"new current region reused full-level source digest");
    f.palette();check(f.key(region.request)==oracle(region) && !f.reads,"stable region re-enumerated source");
    check(f.key()==original && !f.reads,"region binding retired unchanged full-level digest");
    // Partial, non-byte-aligned packet updates the last texel. Value changes
    // must revoke the source digest even though validity was already complete.
    const auto x=f.side-1,y=f.side-1;const auto l=hd_locate(psm,bp,2,x,y);
    const auto value=(read_pixel(psm,bp,2,x,y)^1u)&l.mask,bpp=ps2::gs::gpu::bits_per_pixel(psm);
    Bytes packed(8),linear(4);
    for(unsigned k=0;k<bpp;++k) { packed[(k+3)/8]|=((value>>k)&1u)<<((k+3)%8);linear[k/8]|=((value>>k)&1u)<<(k%8); }
    std::uint32_t partial[11]={bp,2,psm,0,0,f.side,f.side*f.side-1,1,0,3,bpp};
    c.upload(partial,packed);reference(state(psm,bp,2,x,y,1,1),linear);
    const auto modified=f.key();check(modified==oracle(s) && modified!=original && f.reads,"partial source value change reused stale digest");
    f.palette();check(f.key()==modified && !f.reads,"fresh source digest was not reusable");
    c.invalidate(std::uint64_t(l.word)*4+1,std::uint64_t(l.word)*4+2,l.mask<<l.shift);
    check(f.key().empty() && f.reads,"partial relevant validity clear retained cached digest");
    check(f.key().empty() && !f.reads,"same-revision negative memo rescanned source");
    f.restore();check(f.key()==original && f.reads,"restore after relevant invalidation lost exact key");
    // Ordinary T4/T8 raw blocks and CT32 depend on ALL physical word bits,
    // including the last raw-block word, not only the selected index nibble.
    if (!high) for(const auto mask:{0x00000001u,0x01000000u,0x10000000u}) {
        const auto word=first|63u;
        c.invalidate(std::uint64_t(word)*4,std::uint64_t(word)*4+4,mask);
        check(f.key().empty() && f.reads,"raw/full-word source ignored a physical bitplane");
        f.restore();check(f.key()==original,"raw source restoration changed exact key");
    }
    // Coherent same-content copy must not retire a digest. Unknown source copy
    // into a relevant pixel must retire it, including known->unknown validity.
    const std::uint32_t same[8]={bp,2,psm,0,0,f.side,f.side,0};c.local_copy(same,same);f.palette();
    check(f.key()==original && !f.reads,"unchanged known local copy changed source lifetime");
    const auto last_value=read_pixel(psm,bp,2,x,y);
    unsigned sx=0,sy=0;
    while (sy<f.side && read_pixel(psm,bp,2,sx,sy)==last_value) { if (++sx==f.side) sx=0,++sy; }
    check(sy<f.side,"changed-copy fixture lacks a different known source pixel");
    const auto copied_value=read_pixel(psm,bp,2,sx,sy);Bytes copied(4);
    for(unsigned k=0;k<bpp;++k) copied[k/8]|=((copied_value>>k)&1u)<<(k%8);
    const std::uint32_t known_from[8]={bp,2,psm,sx,sy,1,1,0},known_to[8]={bp,2,psm,x,y,1,1,0};
    c.local_copy(known_from,known_to);reference(state(psm,bp,2,x,y,1,1),copied);
    const auto copied_key=f.key();
    check(copied_key==oracle(s) && copied_key!=original && f.reads,"changed known copy reused stale source digest");
    f.restore();check(f.key()==original,"changed copy restore changed exact key");
    const std::uint32_t from[8]={0x2800,2,psm,0,0,1,1,0},to[8]={bp,2,psm,x,y,1,1,0};
    c.local_copy(from,to);check(f.key().empty() && f.reads,"unknown local copy retained a coherent cached digest");
    f.restore();check(f.key()==original,"copy invalidation restore changed key");
    constexpr auto size=std::uint64_t(at1::hd::Consumer::memory_words)*4;
    c.invalidate(size-1,size+std::uint64_t(first)*4+8192);
    check(f.key().empty(),"wrapped full unknown write retained a source digest");
    f.restore();check(f.key()==original,"wrap invalidation restore changed key");
    c.reset();check(f.key().empty(),"reset retained source lifetime");
    f.restore();check(f.key()==original && f.reads,"reset/re-upload did not rebuild exact digest");
    c.configure("");check(!c.enabled(),"disable failed");c.configure(root.string());
    check(f.key().empty(),"disable/reconfigure retained stale source certification");
    f.restore();check(f.key()==original && f.reads,"reconfigure/re-upload did not rebuild exact digest");
    std::printf("SOURCE_HASH_LIFETIME psm=%u bp=%x checks=%d PASS\n",psm,bp,fake::checks);
}
void positive(const std::filesystem::path &root) {
    Fixture f(root,PSMT4HH);const auto original=f.key();
    save(root/(original+".dds"),dds(128,128));f.c.configure(root.string());f.restore();
    std::string key;auto image=f.c.lookup(f.s.request,&key);
    check(image && key==original,"exact coherent source DDS did not load");
    const auto historical=f.s.request;
    for(unsigned i=0;i<8;++i) {
        const auto next=(f.s.request.slot+1)%at1::hd::Consumer::slots;
        const std::uint32_t clut[10]={f.s.request.slot,next,1024,PSMCT32,0,0,0,0,0,0};
        f.c.palette_load(clut);f.s.request.slot=next;f.reads=0;
        check(f.c.lookup(f.s.request,&key)==image && key==original && !f.reads,"coherent cached DDS reread source under slot rotation");
    }
    f.reads=0;check(f.c.lookup(historical)==image && !f.reads,"cached DDS lost its historical CLUT");
    const auto word=hd_locate(PSMT4HH,f.bp,2,0,0).word;
    f.c.invalidate(std::uint64_t(word)*4,std::uint64_t(word)*4+4);
    check(!f.c.lookup(f.s.request,&key) && key.empty(),"DDS hit bypassed unknown-source coherence");
    std::printf("SOURCE_HASH_DDS_HIT rotations=8 source_rereads=0 stale_hit_refused=1 PASS\n");
}
void bounded(const std::filesystem::path &root) {
    std::size_t reads=0;
    at1::hd::Consumer c([&](auto p,auto bp,auto bw,auto x,auto y){++reads;return hd_locate(p,bp,bw,x,y);});
    c.configure(root.string());at1::hd::Request r{};r.tex0=1ull<<14;
    std::string first,key;
    for(unsigned bp=0;bp<2049;++bp) {
        const std::uint32_t rec[11]={bp,1,PSMCT32,0,0,1,0,1,0,0,32};c.upload(rec,bytes(4,79));
        r.tex0=(1ull<<14)|bp;c.lookup(r,&key);check(!key.empty(),"bounded tiny coherent source refused");
        if (!bp) first=key;
    }
    r.tex0=1ull<<14;reads=0;c.lookup(r,&key);
    check(key==first && reads==1,"2048-entry source bound failed to retire old descriptor");
    std::printf("SOURCE_HASH_BOUNDED descriptors=2049 old_source_rebuilt_locates=%zu PASS\n",reads);
}
}
int main(int argc,char **argv) {
    try {
        fake::check(argc==2,"owned fixture directory required");fake::init();
        std::filesystem::path root(argv[1]);std::filesystem::create_directories(root);
        hdtest::save(root/"1-2-00000893.dds",hdtest::dds(16,16));
        ps2::gs::gpu::g_decode=false;fake::palette_consumer=true;
        sourcecache::churn(root);
        for(unsigned psm:{ps2::gs::PSMT4HH,ps2::gs::PSMT4HL,ps2::gs::PSMT8H,ps2::gs::PSMT4,ps2::gs::PSMT8,ps2::gs::PSMCT32})
            sourcecache::lifetime(root,psm);
        sourcecache::lifetime(root,ps2::gs::PSMT4HH,0x3ff0,7);
        sourcecache::bounded(root);
        sourcecache::positive(root);
        std::printf("NATIVE_HD_SOURCE_CACHE PASS checks=%d CPU_ONLY\n",fake::checks);return 0;
    } catch(const std::exception &e){std::fprintf(stderr,"NATIVE_HD_SOURCE_CACHE FAIL %s\n",e.what());return 1;}
}
