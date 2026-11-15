// Focused regression through the actual native Consumer, plan_hd and flush_batch.
// Synthetic bytes, actual MENU_MOJI3 T4HH / CT24 page topology; not pixel/game proof.
#define AT1_HD_HELPERS_ONLY
#include "native_hd_cpu.cpp"
#include <chrono>

namespace bitplanes {
using namespace hdtest;
void queue(const at1::hd::Request &r,unsigned fpsm=PSMCT24,unsigned fbp=0x1180,
           bool zwrite=false,unsigned zpsm=PSMZ24,unsigned zbp=0x1300) {
    reset_batch();
    State st{};st.ctx[0].tex0=r.tex0;st.texa=r.texa;st.ctx[0].clamp=r.clamp;
    st.ctx[0].frame=(std::uint64_t(fbp/32))|(10ull<<16)|(std::uint64_t(fpsm)<<24);
    st.ctx[0].zbuf=std::uint64_t(zbp/32)|(std::uint64_t(zpsm&15u)<<24)|(!zwrite?1ull<<32:0);
    std::uint32_t setup[kSetupWords];make_setup(st,0x110,setup);
    g_batch.setups.assign(setup,setup+kSetupWords);g_batch.hd={r};
    g_batch.fbp=fbp;g_batch.fbw=10;g_batch.fpsm=fpsm;
    g_batch.zbp=zbp;g_batch.zpsm=zpsm;g_batch.zwrite=zwrite;
    g_batch.minx=96;g_batch.miny=19;g_batch.maxx=164;g_batch.maxy=44;
    std::uint32_t prim[kPrimWords]={};prim[1]=3;g_batch.prims.append(prim,kPrimWords);
}
Source prepared(const std::filesystem::path &root,unsigned psm) {
    auto s=source(psm,7,7,0,0,0,0,0x1300,2);
    g_hd.configure("",root.string());feed_source(s);
    std::string key;g_hd.lookup(s.request,&key);
    check(!key.empty() && (psm==PSMCT32 || key==expected(s)),"initial source key not coherent/exact");
    save(root/(key+".dds"),dds(512,512));
    g_hd.configure("",root.string());feed_source(s);
    check(bool(g_hd.lookup(s.request)),"initial exact-key locale DDS missing");
    return s;
}
void run(const std::filesystem::path &root,bool writes) {
    save(root/"1-2-00000893.dds",dds(16,16));
    g_decode=false;palette_consumer=true;
    for(unsigned psm:{PSMT4HH,PSMT8H,PSMT4HL}) {
        auto s=prepared(root,psm);const auto original=expected(s);
        queue(s.request);
        const auto used=pages(0x1300,2,psm,0,0,127,127);
        const auto fb=pages(0x1180,10,PSMCT24,96,19,164,44);
        check(used.overlaps(fb.lo,fb.hi),"fixture lost actual physical page overlap");
        if (writes) {
            flush_batch();finish();
            std::string key;g_hd.lookup(s.request,&key);
            check(key==original,"CT24 flush discarded coherent high-plane source key");
            queue(s.request);
        }
        const auto at=plan_hd(1);
        check(at!=~0u,"CT24 planner refused disjoint high-plane DDS");
        check(g_arena.data()[at+1]==512 && g_arena.data()[at+2]==512 &&
              g_arena.data()[g_arena.data()[at]]==0x68880080,"HD table/payload differs from exact-key DDS");
        // A depth-only Z24 alias has the same low24 preservation contract.
        queue(s.request,PSMCT24,0,true,PSMZ24);
        check(plan_hd(1)!=~0u,"Z24 planner refused disjoint high-plane source");
        if (writes) {
            flush_batch();finish();std::string key;g_hd.lookup(s.request,&key);
            check(key==original,"Z24 caller discarded coherent high-plane key");
        }
        // Real CT32 and Z32 feedback must still refuse even with a cached DDS.
        queue(s.request,PSMCT32);
        check(plan_hd(1)==~0u,"CT32 feedback selected a high-plane DDS");
        if (writes) {
            flush_batch();finish();std::string key;g_hd.lookup(s.request,&key);
            check(key.empty(),"CT32 caller retained stale high-plane validity");feed_source(s);
        }
        queue(s.request,PSMCT24,0,true,PSMZ32);
        check(plan_hd(1)==~0u,"Z32 feedback selected a high-plane DDS");
        if (writes) {
            flush_batch();finish();std::string key;g_hd.lookup(s.request,&key);
            check(key.empty(),"Z32 caller retained stale high-plane validity");feed_source(s);
        }
        queue(s.request,0x3f);check(plan_hd(1)==~0u,"unknown writer was treated as low24");
        queue(s.request,PSMCT24,0x3ff0);check(plan_hd(1)==~0u,"wrapped framebuffer was admitted");
        queue(s.request,PSMCT24,0,true,PSMZ24,0x3ff0);check(plan_hd(1)==~0u,"wrapped depth write was admitted");
        auto mip=s.request;mip.mipmapped=true;queue(mip);check(plan_hd(1)==~0u,"mip guard bypassed");
        auto unknown=s.request;unknown.slot=2047;queue(unknown);check(plan_hd(1)==~0u,"unknown historical CLUT admitted");
        reset_batch();
    }
    // Ordinary indexed keys consume whole raw blocks, including unused index bits.
    for(unsigned psm:{PSMT8,PSMT4,PSMCT32}) {
        auto s=prepared(root,psm);queue(s.request);
        check(plan_hd(1)==~0u,"raw T4/T8 or CT32 key lost full-word feedback guard");
        if (writes) {
            flush_batch();finish();std::string key;g_hd.lookup(s.request,&key);
            check(key.empty(),"CT24 write left full-word key hashable");
        }
        reset_batch();
    }
    auto wrapped=source(PSMT4HH,7,7,0,0,0,0,0x3ff0,2);
    feed_source(wrapped);queue(wrapped.request);
    check(plan_hd(1)==~0u,"wrapped source bypassed bounds guard");reset_batch();
    g_hd.configure("");queue(wrapped.request);
    check(plan_hd(1)==~0u && !g_hd.enabled(),"no-HD path selected a payload");reset_batch();
    std::printf("NATIVE_HD_BITPLANES PASS phase=%s checks=%d actual_layout=1300/1180 real_gpu=NOT_RUN\n",writes?"writes":"planner",fake::checks);
}
void masks(const std::filesystem::path &root) {
    save(root/"1-2-00000893.dds",dds(16,16));
    std::size_t reads=0;
    at1::hd::Consumer c([&](auto p,auto bp,auto bw,auto x,auto y){++reads;return hd_locate(p,bp,bw,x,y);});
    c.configure(root.string());
    const auto data=bytes(64*64*4,77),pal=bytes(1024,17);
    auto request=source(PSMT4HH,5,4).request;
    auto key=[&](const at1::hd::Request &r){std::string k;c.lookup(r,&k);return k;};
    const std::uint32_t palette[11]={1024,1,PSMCT32,0,0,16,0,256,0,0,32};
    const std::uint32_t clut[10]={0,0,1024,PSMCT32,0,0,1,0,0,0};
    c.upload(palette,pal);c.palette_load(clut);
    constexpr std::uint64_t size=std::uint64_t(at1::hd::Consumer::memory_words)*4;
    for(unsigned bp:{0x1300u,0x3ff0u}) {
        const std::uint32_t upload[11]={bp,1,PSMCT32,0,0,64,0,64*64,0,0,32};
        c.upload(upload,data);
        request.tex0=(request.tex0&~16383ull)|bp;
        const auto hh=key(request);check(!hh.empty(),"full-word upload did not certify high source");
        auto hl=request;hl.tex0=(hl.tex0&~(63ull<<20))|(std::uint64_t(PSMT4HL)<<20);
        const auto low=key(hl);check(!low.empty(),"sibling nibble source not coherent");
        auto color=request;color.tex0&=~(63ull<<20);
        check(!key(color).empty(),"full-word upload did not certify CT32 source");
        // Full page partial clear must retain known_words until the LAST bits go.
        c.invalidate(0,~std::uint64_t(0),0x00ffffffu);
        check(key(request)==hh && key(hl)==low,"low24 clear damaged high-nibble keys");
        check(key(color).empty(),"CT32 key certified partial words");
        // Bounded hot-path witness only, no machine-dependent timing assertion.
        const auto start=std::chrono::steady_clock::now();
        for(unsigned i=0;i<20000;++i) c.invalidate(std::uint64_t(bp)*256,std::uint64_t(bp)*256+16384,0x00ffffffu);
        const auto us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count();
        std::printf("masked-skip bp=%x repeats=20000 elapsed_us=%lld\n",bp,static_cast<long long>(us));
        reads=0;c.invalidate(0,size,0x00ffffffu);c.invalidate(0,size,0);
        check(key(request)==hh && !reads,"unchanged/zero-mask clear bumped memo revision");
        c.invalidate(0,size,0x0f000000u);
        check(key(request)==hh && key(hl).empty(),"partial clear confused high sibling nibbles");
        reads=0;c.invalidate(0,size,0x0f000000u);
        check(key(request)==hh && !reads,"repeated partial clear bumped revision");
        // Wrapped, unaligned range covers both physical ends without clearing HH.
        c.invalidate(size-8191,size+8191,0x0f000000u);
        check(key(request)==hh,"wrapped disjoint mask damaged source");
        c.invalidate(0,size,0xf0000000u);
        check(key(request).empty(),"partial clear lost nonempty-page count before last bits");
        c.upload(upload,data);check(key(request)==hh,"re-upload after zero validity changed key");
        c.invalidate(0,size);check(key(request).empty(),"default full clear skipped revived words");
        c.upload(upload,data);check(key(request)==hh,"second restore failed");
        c.invalidate(size-8191,size+8191,0xf0000000u);
        check((bp==0x3ff0 ? key(request).empty() : key(request)==hh),"wrapped high-plane range invalidated wrong words");
        c.invalidate(0,size);
    }
    // Copy into unknown pages must also publish the conservative bit summary.
    const std::uint32_t upload[11]={0x1300,1,PSMCT32,0,0,64,0,64*64,0,0,32};
    const std::uint32_t from[8]={0x1300,1,PSMCT32,0,0,64,64,0};
    const std::uint32_t to[8]={0x2000,1,PSMCT32,0,0,64,64,0};
    c.upload(upload,data);request.tex0=(request.tex0&~16383ull)|0x1300;const auto original=key(request);
    c.local_copy(from,to);auto moved=request;moved.tex0=(moved.tex0&~16383ull)|0x2000;
    check(!original.empty() && key(moved)==original,"copy failed to certify exact source");
    c.invalidate(0x2000ull*256,0x2000ull*256+16384,0x00ffffffu);
    check(key(moved)==original,"low24 copy clear damaged high source");
    c.invalidate(0x2000ull*256,0x2000ull*256+16384,0xf0000000u);
    check(key(moved).empty(),"copy omitted page mask or lost remaining known-word count");
    c.configure("");c.invalidate(0,~std::uint64_t(0),0x00ffffffu);
    std::printf("NATIVE_HD_BITPLANES PASS phase=masks checks=%d (partial/full counts, nibble overlap, revision, wrap, overflow, CT32 full-read)\n",fake::checks);
}
}
int main(int argc,char **argv) {
    try {
        fake::check(argc==3,"phase and owned fixture directory required");
        const std::string phase(argv[1]);fake::check(phase=="planner" || phase=="writes" || phase=="masks","unknown phase");
        fake::init();std::filesystem::path root(argv[2]);std::filesystem::create_directories(root);
        if (phase=="masks") bitplanes::masks(root);
        else bitplanes::run(root,phase=="writes");
        return 0;
    } catch(const std::exception &e){std::fprintf(stderr,"NATIVE_HD_BITPLANES FAIL %s\n",e.what());return 1;}
}
