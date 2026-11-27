// Whole production gpu.cpp/gs.cpp and its existing fake C API, not another renderer.
#define main upload_fixture_main
#include "gpu_upload_batch_cpu.cpp"
#undef main
#include "at1_hd_textures.hpp"
#include "pcsx2_replacement_key.hpp"
#define XXH_INLINE_ALL
#include "at1_hd_xxhash.h"
#include <fstream>
#include <bit>
#include <chrono>
#include <thread>

// gpu::flush also links diagnostic branches. This fixture only exercises the
// normal frame boundary, so any profiling/replay operation is a failure.
void ps2::gs::gpu::stat::frame_end() { fake::forbidden(); }

extern "C" WGPUBufferUsage wgpuBufferGetUsage(WGPUBuffer) { fake::forbidden(); return WGPUBufferUsage_None; }

namespace hdtest {
using namespace ps2::gs;
using namespace ps2::gs::gpu;
using namespace fake;
using Bytes=std::vector<std::uint8_t>;
void put32(Bytes &b,std::size_t p,std::uint32_t v) { for(unsigned i=0;i<4;++i)b[p+i]=std::uint8_t(v>>(i*8)); }
Bytes dds(unsigned w,unsigned h,unsigned fmt=3) {
    const auto words=fmt==1?2u:4u;
    Bytes b(128+((w+3)/4)*((h+3)/4)*words*4);
    put32(b,0,0x20534444); put32(b,4,124); put32(b,8,0x81007); put32(b,12,h); put32(b,16,w); put32(b,20,unsigned(b.size()-128));
    put32(b,76,32);put32(b,80,4);put32(b,84,fmt==1?0x31545844:fmt==2?0x33545844:0x35545844);put32(b,108,0x1000);
    for (std::size_t p=128;p<b.size();p+=words*4) {
        unsigned c=unsigned(p)+(fmt==1?0u:8u);
        put32(b,c,0x07e0f800);put32(b,c+4,0xe4e4e4e4);
        if(fmt==3) {put32(b,p,0x68880080);put32(b,p+4,0xfac688fa);}
        if(fmt==2) {put32(b,p,0x76543210);put32(b,p+4,0xfedcba98);}
    }
    return b;
}
void save(const std::filesystem::path &p,const Bytes &b) { std::ofstream f(p,std::ios::binary);f.write(reinterpret_cast<const char *>(b.data()),std::streamsize(b.size())); check(bool(f),"fixture write"); }
struct Source {
    State upload;
    Bytes bytes;
    at1::hd::Request request;
    std::uint32_t cpsm=0,csa=0,csm=0;
};
Source source(unsigned psm,unsigned tw,unsigned th,std::uint64_t clamp=0,unsigned cpsm=0,unsigned csa=0,unsigned csm=0,unsigned bp=256,unsigned bw=2) {
    Source s; s.cpsm=cpsm; s.csa=csa;s.csm=csm;
    s.upload=state(psm,bp,bw,0,0,1u<<tw,1u<<th); s.bytes=bytes(((1u<<(tw+th))*ps2::gs::gpu::bits_per_pixel(psm)+7)/8,psm+tw*10+th);
    s.request.tex0=bp | (std::uint64_t(bw)<<14) | (std::uint64_t(psm)<<20) | (std::uint64_t(tw)<<26) | (std::uint64_t(th)<<30) |
                     (1024ull<<37) | (std::uint64_t(cpsm)<<51) | (std::uint64_t(csm)<<55) | (std::uint64_t(csa)<<56);
    s.request.texa=cpsm==2 || cpsm==10 ? (0x33ull<<32)|0x8055ull : 0x8000000080ull; s.request.clamp=clamp;
    return s;
}
void feed_source(Source &s) {
    feed(s.upload,s.bytes,true);
    const auto eight=((s.request.tex0>>20)&63u)==PSMT8 || ((s.request.tex0>>20)&63u)==PSMT8H;
    const unsigned count=eight?256:16;
    auto p=state(s.cpsm,1024,s.csm?8:1,0,0,s.csm?count:16,s.csm?1:16);
    auto pal=bytes(std::size_t(s.csm?count:256)*ps2::gs::gpu::bits_per_pixel(s.cpsm)/8,17+s.cpsm);
    if(s.cpsm==2 || s.cpsm==10) pal[0]=pal[1]=0; // AEM zero-entry witness
    feed(p,pal,true);
    load_clut(s.request.tex0,s.csm?8u:0u);
    s.request.slot=g_clut_slot;
    finish();
}
Bytes expected_bytes(const Source &s) {
    namespace st=ps2::gs::gpu::replacement;
    const auto psm=unsigned((s.request.tex0>>20)&63),tw=unsigned((s.request.tex0>>26)&15),th=unsigned((s.request.tex0>>30)&15);
    const auto sr=st::source_region(s.request.tex0,s.request.clamp); const auto w=sr.width?sr.width:1u<<tw,h=sr.height?sr.height:1u<<th;
    const auto bp=unsigned(s.request.tex0&16383),bw=unsigned((s.request.tex0>>14)&63); Bytes bytes;
    const bool expanded=(psm!=PSMT8 && psm!=PSMT4) || w<(psm==PSMT4?32u:16u) || h<16 || sr.width || sr.y;
    if(expanded) for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x)bytes.push_back(std::uint8_t(read_pixel(psm,bp,bw,sr.x+x,sr.y+y)));
    else for(unsigned y=0;y<h;y+=16)for(unsigned x=0;x<w;x+=(psm==PSMT4?32:16)) {
        const auto a=hd_locate(psm,bp,bw,x,y).word&~63u;
        const auto *p=memory()+a*4; bytes.insert(bytes.end(),p,p+256);
    }
    return bytes;
}
std::string expected(const Source &s) {
    namespace st=ps2::gs::gpu::replacement;
    const auto psm=unsigned((s.request.tex0>>20)&63);
    const auto sr=st::source_region(s.request.tex0,s.request.clamp);
    const auto bytes=expected_bytes(s);
    // Expanded palette is read independently from the fake GPU's executed CLUT.
    const auto count=st::palette_entries(psm); std::vector<std::uint32_t> pal(count);
    for(unsigned i=0;i<count;++i) {
        auto v=word(g_clut,s.request.slot*512+(count==256?i:(s.csa&15)*16+i));
        if(s.cpsm==2 || s.cpsm==10) {
            const auto a=(v&0x8000)?unsigned((s.request.texa>>32)&255):((s.request.texa&0x8000) && !(v&0x7fff))?0u:unsigned(s.request.texa&255);
            v=((v&31)<<3)|(((v>>5)&31)<<11)|(((v>>10)&31)<<19)|(a<<24);
        }
        pal[i]=v;
    }
    return artonelico::hd::ReplacementKey::from_compatible_hashes(XXH3_64bits(bytes.data(),bytes.size()),XXH3_64bits(pal.data(),pal.size()*4),s.request.tex0,s.request.texa,sr.width,sr.height).lookup_name();
}
void consumer(const std::filesystem::path &root) {
    save(root/"1-2-00000893.dds",dds(16,16));
    unsigned cases=0;
    for(unsigned psm:{PSMT8,PSMT4,PSMT8H,PSMT4HL,PSMT4HH}) for(unsigned variant=0;variant<5;++variant) {
        const auto clamp=variant==2?(2ull|(3ull<<4)|(11ull<<14)):variant==3?((2ull<<2)|(5ull<<24)|(11ull<<34)):variant==4?((2ull<<2)|(15ull<<34)):0ull;
        auto s=source(psm,variant==1?2:5,variant==1?2:4,clamp);
        g_hd.configure(root.string());feed_source(s);
        std::string got;g_hd.lookup(s.request,&got);check(got==expected(s),"coherent key differs from native independent bytes/CLUT oracle");
        const auto sr=ps2::gs::gpu::replacement::source_region(s.request.tex0,clamp);
        const auto w=(sr.width?sr.width:1u<<((s.request.tex0>>26)&15))*4,h=(sr.height?sr.height:1u<<((s.request.tex0>>30)&15))*4;
        save(root/(got+".dds"),dds(w,h));g_hd.configure(root.string());feed_source(s);
        auto im=g_hd.lookup(s.request);check(bool(im) && im->width==w && im->height==h,"matching DDS not loaded on demand");
        check(g_hd.stats().load==1 && g_hd.stats().hit==1 && !g_hd.stats().draw,"lookup/load conflated with actual draw");
        check(g_hd.lookup(s.request)==im && g_hd.stats().load==1,"unchanged replacement reloaded");
        const auto oldkey=got;
        g_hd.invalidate(256ull*256,256ull*256+8192);
        check(!g_hd.lookup(s.request),"GPU-written/feedback bytes still hashable");
        feed_source(s);check(bool(g_hd.lookup(s.request)),"full upload failed to restore coherence");
        auto mip=s.request;mip.mipmapped=true;check(!g_hd.lookup(mip),"unsupported mip chain silently used base key");
        ++cases;
    }
    // Historical slot, CSM1 CSA, CSM2 and 16-bit TEXA expansion.
    for(unsigned cpsm:{0u,1u,2u,10u})for(unsigned csm:{0u,1u}) {
        auto s=source(PSMT4,5,4,0,cpsm,3,csm);g_hd.configure(root.string());feed_source(s);
        std::string k;g_hd.lookup(s.request,&k);check(k==expected(s),"CSA/CSM/TEXA palette mismatch");save(root/(k+".dds"),dds(128,64));
        g_hd.configure(root.string());feed_source(s);const auto saved=s.request;check(bool(g_hd.lookup(saved)),"historical palette fixture miss");
        auto p=state(cpsm,1024,csm?8:1,0,0,csm?16:16,csm?1:16);auto changed=bytes(std::size_t(csm?16:256)*ps2::gs::gpu::bits_per_pixel(cpsm)/8,118);
        feed(p,changed);load_clut(s.request.tex0,csm?8:0);finish();
        auto later=saved;later.slot=g_clut_slot;
        std::string k2;g_hd.lookup(later,&k2);check(k2!=k,"new palette reused old key");check(bool(g_hd.lookup(saved)),"latest CLUT replaced historical slot");
    }
    // Full and partial source validity: high bits alone never certify a raw 8-bit block.
    auto s=source(PSMT8,5,4);g_hd.configure(root.string());
    auto partial=state(PSMCT24,256,2,0,0,8,8);feed(partial,bytes(8*8*3,1));finish();
    std::string k;g_hd.lookup(s.request,&k);check(k.empty(),"partially known native block admitted");
    feed_source(s);g_hd.reset();check(!g_hd.lookup(s.request),"state reset kept uploaded-source certification");
    // Physical 4 MiB wrapping uses native addr and exact upload bits, never stale memory().
    auto wrapped=source(PSMT8,5,4,0,0,0,0,0x3ffc);g_hd.configure(root.string());feed_source(wrapped);
    g_hd.lookup(wrapped.request,&k);check(k==expected(wrapped),"wrapped source hash mismatch");
    // Coherent local copy keeps the same content key at a new TBP; GPU-unknown source refuses.
    g_hd.configure(root.string());feed_source(s);
    State copy{};copy.bitbltbuf=256u|(2ull<<16)|(std::uint64_t(PSMT8)<<24)|(512ull<<32)|(2ull<<48)|(std::uint64_t(PSMT8)<<56);
    copy.trxreg=32u|(16ull<<32);local_copy(copy);finish();
    auto moved=s.request;moved.tex0=(moved.tex0&~16383ull)|512u;
    std::string copied;g_hd.lookup(moved,&copied);check(copied==expected(s),"coherent local copy did not preserve content key");
    g_hd.invalidate(256ull*256,256ull*256+8192);local_copy(copy);finish();
    g_hd.lookup(moved,&copied);check(copied.empty(),"GPU-unknown local-copy source became coherent");
    g_hd.configure("");check(!g_hd.enabled() && !g_hd.lookup(s.request),"empty config does not disable HD");
    bool error=false;try{g_hd.configure("relative/path");}catch(const std::exception&){error=true;}check(error,"invalid explicit root silently disabled");
    std::printf("native HD consumer: PASS (%u level fixtures + palettes/history/validity/refusals)\n",cases);
}
void invalidation(const std::filesystem::path &root) {
    save(root/"1-2-00000893.dds",dds(16,16));
    constexpr std::uint64_t memory_bytes=std::uint64_t(at1::hd::Consumer::memory_words)*4;
    unsigned fixtures=0;
    for(unsigned psm:{PSMT8,PSMT4,PSMT8H,PSMT4HL,PSMT4HH}) {
        auto s=source(psm,5,4,0,0,0,0,2048,2);feed_source(s);
        std::size_t reads=0;
        at1::hd::Consumer c([&](auto p,auto bp,auto bw,auto x,auto y){++reads;return hd_locate(p,bp,bw,x,y);});
        c.configure(root.string());
        const std::uint32_t tex[11]={2048,2,psm,0,0,32,0,512,0,0,ps2::gs::gpu::bits_per_pixel(psm)};
        const std::uint32_t pal[11]={1024,1,PSMCT32,0,0,16,0,256,0,0,32};
        const std::uint32_t clut[10]={0,s.request.slot,1024,PSMCT32,0,0,psm==PSMT8 || psm==PSMT8H,0,0,0};
        auto restore=[&]{c.upload(tex,s.bytes);c.upload(pal,bytes(1024,17));c.palette_load(clut);};
        auto key=[&]{std::string k;c.lookup(s.request,&k);return k;};
        const auto coherent=expected(s);
        const auto first=std::uint64_t(hd_locate(psm,2048,2,0,0).word)*4;
        restore();check(key()==coherent,"invalidation baseline differs from independent native key");
        reads=0;c.invalidate(4,4);c.invalidate(8,4);c.invalidate(0,8192);
        check(key()==coherent && !reads,"empty/reversed/already-unknown write changed positive memo");
        c.invalidate(first+1,first+2);
        check(key().empty(),"unaligned byte write kept source word coherent");
        const auto incoherent=c.stats().incoherent;reads=0;c.invalidate(first,first+4);
        check(key().empty() && !reads && c.stats().incoherent==incoherent,"repeated unknown write changed negative memo revision");
        restore();check(key()==coherent,"restore after partial invalidation changed key");
        c.invalidate(first+memory_bytes-1,first+memory_bytes+1);
        check(key().empty(),"wrapped unaligned write failed to invalidate source word");
        restore();c.invalidate(first,first+2*memory_bytes);
        check(key().empty(),"multi-wrap range failed to invalidate whole physical shadow");
        restore();c.invalidate(0,~std::uint64_t(0));
        check(key().empty(),"uint64 range endpoint overflow preserved stale source certification");
        restore();
        // A coherent local copy creates live words on a previously unknown page.
        // A later GPU write must revoke those copied bits, not skip that page.
        const std::uint32_t live_from[8]={2048,2,psm,0,0,32,16,0};
        const std::uint32_t live_to[8]={4096,2,psm,0,0,32,16,0};
        c.local_copy(live_from,live_to);
        auto moved=s.request;moved.tex0=(moved.tex0&~16383ull)|4096u;
        std::string moved_key;c.lookup(moved,&moved_key);
        check(moved_key==coherent,"known local copy changed exact source key");
        c.invalidate(4096ull*256,4096ull*256+8192);c.lookup(moved,&moved_key);
        check(moved_key.empty(),"GPU write skipped newly coherent local-copy page");
        const std::uint32_t from[8]={0,2,psm,0,0,32,16,0};
        const std::uint32_t to[8]={2048,2,psm,0,0,32,16,0};
        c.local_copy(from,to);check(key().empty(),"unknown local copy kept uploaded-source certification");
        c.upload(tex,s.bytes);check(key()==coherent,"copy invalidation/re-upload did not recover historical CLUT key");
        // Re-uploading the same partial masks must not double-count a word.
        c.upload(tex,s.bytes);c.invalidate(0,memory_bytes);
        check(key().empty(),"full write after repeated upload left a live source word");
        restore();c.reset();check(key().empty(),"reset retained source certification");
        const auto reset_incoherent=c.stats().incoherent;reads=0;c.invalidate(first,first+8192);
        check(key().empty() && !reads && c.stats().incoherent==reset_incoherent,"reset retained nonempty-page metadata or changed negative memo");
        restore();check(key()==coherent,"reset/re-upload failed to recover key");
        c.configure("");c.invalidate(0,~std::uint64_t(0));c.configure(root.string());
        check(key().empty(),"disable/reconfigure retained source certification");
        ++fixtures;
    }
    std::printf("native HD invalidation: PASS (%u formats, exact keys, partial masks, unknown/repeated writes, wrap, overflow, copy, reset, historical CLUT)\n",fixtures);
}
void hash_abort(const std::filesystem::path &root) {
    namespace st=ps2::gs::gpu::replacement;
    unsigned fixtures=0;
    for(unsigned psm:{PSMT8,PSMT4,PSMT8H,PSMT4HL,PSMT4HH}) for(unsigned variant=0;variant<7;++variant) {
        // Full 32/64/256, tiny, X region, zero-origin Y region (raw), nonzero Y region.
        const unsigned exp=variant<3?std::array<unsigned,3>{5,6,8}[variant]:variant==3?2:5;
        const auto clamp=variant==4?(2ull|(3ull<<4)|(11ull<<14)):
                         variant==5?((2ull<<2)|(15ull<<34)):
                         variant==6?((2ull<<2)|(5ull<<24)|(11ull<<34)):0ull;
        const auto side=1u<<exp,bw=std::max(2u,side/64),bp=2048u; // do not overlap the CLUT at 1024
        auto s=source(psm,exp,exp,clamp,0,0,0,bp,bw);
        feed_source(s); // independent native memory + executed CLUT oracle
        const auto sr=st::source_region(s.request.tex0,clamp);
        const auto w=sr.width?sr.width:side,h=sr.height?sr.height:side;
        const bool raw=(psm==PSMT8 || psm==PSMT4) && w>=(psm==PSMT4?32u:16u) && h>=16 && !sr.width && !sr.y;
        const auto operations=raw?(w/(psm==PSMT4?32u:16u))*((h+15)/16):w*h;
        std::vector<at1::hd::Location> trace;
        bool throw_locator=false;
        at1::hd::Consumer c([&](auto p,auto bp,auto b,auto x,auto y){
            if(throw_locator) throw std::runtime_error("locator failure witness");
            auto l=hd_locate(p,bp,b,x,y);trace.push_back(l);return l;
        });
        c.configure(root.string());
        const std::uint32_t tex[11]={bp,bw,psm,0,0,side,0,side*side,0,0,ps2::gs::gpu::bits_per_pixel(psm)};
        const std::uint32_t pal[11]={1024,1,PSMCT32,0,0,16,0,256,0,0,32};
        const std::uint32_t clut[10]={0,s.request.slot,1024,PSMCT32,0,0,st::palette_entries(psm)==256,0,0,0};
        c.upload(tex,s.bytes);c.upload(pal,bytes(1024,17));c.palette_load(clut);
        trace.clear();std::string key;c.lookup(s.request,&key);
        const auto valid_key=expected(s);check(key==valid_key,"failfast valid key changed exact independent source/palette hash");
        check(trace.size()==operations,"valid hash skipped or duplicated source operations");
        const auto coherent_trace=trace;
        const auto oracle=expected_bytes(s);Bytes streamed;
        const auto result=st::stream_indexed_level(psm,exp,exp,sr,
            [&](auto x,auto y){return read_pixel(psm,bp,bw,x,y);},
            [&](auto x,auto y){const auto a=hd_locate(psm,bp,bw,x,y).word&~63u;return std::span<const std::uint8_t,256>(memory()+a*4,256);},
            [&](auto b){streamed.insert(streamed.end(),b.begin(),b.end());});
        check(result==st::Result::ok && streamed==oracle,"valid indexed stream changed exact raw/expanded byte sequence");
        trace.clear();c.lookup(s.request,&key);check(trace.empty() && key==valid_key,"positive memo rehashed source");
        for(bool last:{false,true}) {
            const auto l=last?coherent_trace.back():coherent_trace.front();
            // Raw blocks require ALL 64 words, even when the only unknown is word 63.
            const auto word=raw?((l.word&~63u)+63):l.word;
            const auto first=std::find_if(coherent_trace.begin(),coherent_trace.end(),[&](auto p){return raw?(p.word&~63u)==(word&~63u):p.word==word;});
            const auto bound=std::size_t(first-coherent_trace.begin())+1;
            c.invalidate(std::uint64_t(word)*4,std::uint64_t(word)*4+4);
            const auto before=c.stats();trace.clear();key="must clear";
            const auto image=c.lookup(s.request,&key);
            check(!image && key.empty(),"unknown first/last source admitted or leaked partial key");
            check(c.stats().incoherent==before.incoherent+1 && c.stats().reject==before.reject+1 &&
                  c.stats().unsupported==before.unsupported && c.stats().load==before.load && c.stats().hit==before.hit,
                  "early refusal changed incoherent/reject/unsupported/load accounting");
            std::printf("HD_HASH_ABORT psm=%u variant=%u raw=%u last=%u operations=%zu bound=%zu total=%u bytes=%zu key=%s\n",
                        psm,variant,raw,last,trace.size(),bound,operations,oracle.size(),valid_key.c_str());
            check(trace.size()==bound,"hash continued after first incoherent pixel/raw block");
            trace.clear();c.lookup(s.request,&key);
            check(trace.empty() && key.empty() && c.stats().incoherent==before.incoherent+1 && c.stats().reject==before.reject+2,
                  "negative memo rescanned source or recounted incoherence");
            // Preserve conservative global revision and historical request slot behavior.
            auto other=std::to_array(clut);other[0]=s.request.slot;other[1]=(s.request.slot+1)%at1::hd::Consumer::slots;
            c.palette_load(other.data());trace.clear();c.lookup(s.request,&key);
            check(trace.size()==bound && key.empty() && c.stats().incoherent==before.incoherent+2,
                  "unrelated historical CLUT revision bypassed refusal/early abort");
            c.upload(tex,s.bytes);trace.clear();c.lookup(s.request,&key);
            check(trace.size()==operations && key==valid_key,"source restoration did not recover exact original key");
        }
        // A coherent texture still needs its requested historical CLUT; no promotion of unknown entries.
        auto unknown=s.request;unknown.slot=at1::hd::Consumer::slots-1;
        const auto incoherent=c.stats().incoherent;trace.clear();c.lookup(unknown,&key);
        check(trace.empty() && key.empty() && c.stats().incoherent==incoherent+1,"unknown palette slot admitted or stable source rehashed");
        auto mip=s.request;mip.mipmapped=true;trace.clear();const auto unsupported=c.stats().unsupported;
        c.lookup(mip,&key);check(trace.empty() && key.empty() && c.stats().unsupported==unsupported+1 && c.stats().incoherent==incoherent+1,
                                "mip refusal invoked source reader or changed classification");
        // Catch only our local abort sentinel, never exceptions raised by a real locator.
        auto fresh=s.request;fresh.tex0^=1;throw_locator=true;bool propagated=false;
        try{c.lookup(fresh,&key);}catch(const std::runtime_error &e){propagated=std::string(e.what())=="locator failure witness";}
        check(propagated && c.stats().incoherent==incoherent+1,"hash swallowed unrelated locator exception");
        ++fixtures;
    }
    std::printf("native HD early abort: PASS (%u fixtures, first/last unknown, exact bytes/keys, operation bounds, memo, CLUT, restore, exception isolation)\n",fixtures);
}
void planner(const std::filesystem::path &root, bool background = false) {
    using namespace std::chrono_literals;
    using Loading = at1::hd::Consumer::UserHdLoading;
    auto s=source(PSMT8,5,4);g_hd.configure(root.string());feed_source(s);
    std::string k;g_hd.lookup(s.request,&k);save(root/(k+".dds"),dds(128,64));
    g_hd.configure(root.string(),{},{},background ? Loading::background : Loading::immediate);
    feed_source(s);
    State st{};st.ctx[0].tex0=s.request.tex0;st.texa=s.request.texa;
    std::uint32_t w[kSetupWords];make_setup(st,0x110,w);
    std::uint32_t prim[kPrimWords]={};
    const auto queue=[&] {
        g_batch.setups.assign(w,w+kSetupWords);g_batch.hd={s.request};
        g_batch.fbp=0;g_batch.fbw=1;g_batch.fpsm=0;g_batch.minx=g_batch.miny=0;g_batch.maxx=g_batch.maxy=7;
        g_batch.prims.append(prim,kPrimWords);
    };
    queue();
    if (background) {
        check(plan_hd(1)==~0u && !g_hd.stats().draw,"cold plan must leave the original draw active");
        reset_batch();
        const auto previous=g_mode;
        g_mode=Mode::primary; // fake::init supplies buffers without opening a window
        const auto deadline=std::chrono::steady_clock::now()+3s;
        while (!g_hd.stats().streamed && std::chrono::steady_clock::now()<deadline) {
            ps2::gs::gpu::flush();
            std::this_thread::sleep_for(1ms);
        }
        g_mode=previous;
        check(g_hd.stats().streamed==1,"render frame boundary did not publish DDS");
        queue();
    }
    auto at=plan_hd(1);check(at!=~0u,"real batch planner never selected DDS");
    const auto data=g_arena.data();const auto payload=data[at];
    check(data[at+1]==128 && data[at+2]==64 && data[at+5]==32 && data[at+6]==16,"wrong arena source/HD dimensions");
    check(data[payload]==0x68880080 && g_hd.stats().draw==1,"DDS payload/draw witness missing");
    const auto before=g_hd_submit_bytes;auto twice=plan_hd(1);check(g_arena.data()[twice]==payload && before==g_hd_submit_bytes,"same-submit payload duplicated");
    std::array<std::uint32_t,8> reference_row;
    std::copy_n(g_arena.data()+twice,reference_row.size(),reference_row.begin());
    for (const unsigned setups:{8u,9u}) {
        reset_batch();queue();
        for (unsigned i=1;i<setups;++i) {
            auto request=s.request;
            request.mipmapped=i+1!=setups;
            g_batch.hd.push_back(request);
            g_batch.setups.insert(g_batch.setups.end(),w,w+kSetupWords);
            prim[0]=i;g_batch.prims.append(prim,kPrimWords);
        }
        prim[0]=0;
        const auto draws=g_hd.stats().draw, unresolved=g_source_draws[0];
        const auto offset=plan_hd(setups);
        check(offset!=~0u && g_hd_submit_bytes==before,"mixed batch lost or duplicated replacement");
        const auto *rows=g_arena.data()+offset;
        for (unsigned i=0;i<setups;++i) {
            const auto row=std::span(rows+i*8,8);
            if (!i || i+1==setups)
                check(std::equal(row.begin(),row.end(),reference_row.begin()),"mixed batch changed descriptor bytes");
            else
                check(row[0]==~0u && std::all_of(row.begin()+1,row.end(),[](auto v){return v==0;}),
                      "mipmapped setup did not keep its exact fallback descriptor");
        }
        check(g_hd.stats().draw==draws+2 && g_source_draws[0]==unresolved+setups,"mixed batch draw statistics differ");
    }
    // Immutable arena lifetime: source/cache invalidation cannot rewrite a queued payload.
    g_hd.reset();check(g_arena.data()[payload]==0x68880080,"cache retirement changed in-flight payload");
    reset_batch();feed_source(s);
    g_batch.setups.assign(w,w+kSetupWords);g_batch.hd={s.request};g_batch.prims.append(prim,kPrimWords);g_batch.fbp=256;
    g_batch.minx=g_batch.miny=0;g_batch.maxx=g_batch.maxy=7;
    check(plan_hd(1)==~0u,"same-batch framebuffer feedback replacement selected");
    reset_batch();
    std::printf("native HD planner: PASS (background=%u, actual plan_hd, arena payload, dedup, draw count, feedback refusal)\n",
                unsigned(background));
}
void resident(const std::filesystem::path &root) {
    save(root/"1-2-00000893.dds",dds(16,16));
    auto s=source(PSMT8,5,4);g_hd.configure(root.string());feed_source(s);
    std::string key;g_hd.lookup(s.request,&key);
    const auto path=root/(key+".dds");
    auto data=dds(128,64);
    save(path,data);g_hd.configure(root.string());feed_source(s);
    State st{};st.ctx[0].tex0=s.request.tex0;st.texa=s.request.texa;
    std::uint32_t w[kSetupWords];make_setup(st,0x110,w);
    std::uint32_t prim[kPrimWords]={};
    const auto plan=[&]() {
        g_batch.setups.assign(w,w+kSetupWords);g_batch.hd={s.request};
        g_batch.fbp=0;g_batch.fbw=1;g_batch.fpsm=0;g_batch.minx=g_batch.miny=0;g_batch.maxx=g_batch.maxy=7;
        g_batch.prims.append(prim,kPrimWords);
        const auto at=plan_hd(1);reset_batch();return at;
    };
    g_mode=Mode::primary;
    const auto gpu_resident=fake::buffer(2*(data.size()-128));
    g_texture_resident.buffer=gpu_resident;
    g_texture_resident.capacity=gpu_resident->bytes.size();
    const auto verify=[&](std::uint32_t expected,bool warm,std::size_t offset) {
        const auto descriptor=plan();
        check(descriptor!=~0u,"replacement not admitted");
        const auto word_offset=g_arena.data()[descriptor];
        const auto span=data.size()-128;
        const auto arena_size=g_arena.size()*4;
        const auto copies=fake::copy_records.size(), bytes0=fake::arena_upload_bytes;
        check(g_arena.data()[word_offset]==expected,"CPU capture payload changed");
        fake::put(g_data,word_offset,0xdeadc0de); // stale arena storage is not evidence of a hit
        g_commands.push_back({kDisplay,1,1,push_params({0})});
        submit();post::drain();
        check(fake::arena_upload_bytes-bytes0==arena_size-(warm?span:0),"host upload did not omit only the resident payload");
        check(fake::copy_records.size()==copies+1,"resident transfer missing or duplicated");
        const auto &copy=fake::copy_records.back();
        check(copy.from==(warm?gpu_resident:g_data) && copy.to==(warm?g_data:gpu_resident) &&
              copy.offset==(warm?offset:word_offset*4) && copy.destination==(warm?word_offset*4:offset) &&
              copy.bytes==span,"resident transfer direction/range differs");
        check(fake::word(g_data,word_offset)==expected && fake::word(gpu_resident,offset/4)==expected &&
              fake::word(g_data,descriptor+1)==128,"warm/cold transfer produced wrong shader arena");
    };
    verify(0x68880080,false,0);verify(0x68880080,true,0);verify(0x68880080,true,0);

    // Incoherent original source must fail before selected-resident lookup.
    g_hd.reset();
    check(plan()==~0u && g_texture_resident.transfers.empty(),"unproved source hit the resident pool");

    // Same key, different selected bytes/revision, even when the old range is
    // still allocated. The old contents must not be reused or overwritten.
    put32(data,128,0x88888888);
    save(path,data);g_hd.configure(root.string());feed_source(s);
    verify(0x88888888,false,data.size()-128);
    verify(0x88888888,true,data.size()-128);
    check(fake::word(gpu_resident,0)==0x68880080,"new generation overwrote independent resident bytes");

    // Another generation at full capacity uses exact CPU bytes this submit;
    // the next frame can warm a new pool because preceding copies are ordered.
    put32(data,128,0xfedcba98);
    save(path,data);g_hd.configure(root.string());feed_source(s);
    const auto descriptor=plan();
    check(descriptor!=~0u && g_texture_resident.transfers.empty() && g_texture_resident.rollover,
          "full resident pool must keep the ordinary material");
    const auto byte0=fake::arena_upload_bytes;
    const auto size=g_arena.size()*4;
    const auto word_offset=g_arena.data()[descriptor];
    g_commands.push_back({kDisplay,1,1,push_params({0})});
    submit();post::drain();
    check(fake::word(g_data,word_offset)==0xfedcba98 && fake::arena_upload_bytes-byte0==size &&
          !g_texture_resident.used && g_texture_resident.entries.empty(),"rollover was not bounded by the submit");
    verify(0xfedcba98,false,0);verify(0xfedcba98,true,0);

    // Real startup localization aliases can have different DDS geometry while
    // sharing the same immutable BC payload. Keep both descriptors, but fit
    // their bytes into a resident pool that holds only one image.
    const auto aliases=root.parent_path()/(root.filename().string()+"-aliases");
    std::filesystem::create_directory(aliases);
    auto first=s, second=source(PSMT8,5,4,0,0,0,0,512), third=source(PSMT8,5,4,0,0,0,0,768);
    second.bytes[0]^=7;third.bytes[0]^=11;
    feed_source(first);const auto first_key=expected(first);
    feed_source(second);const auto second_key=expected(second);
    feed_source(third);const auto third_key=expected(third);
    check(first_key!=second_key && first_key!=third_key && second_key!=third_key,"alias source identities collapsed");
    save(aliases/(first_key+".dds"),dds(128,64));
    save(aliases/(second_key+".dds"),dds(64,128));
    save(aliases/(third_key+".dds"),dds(256,32));
    g_hd.configure({},aliases.string());g_hd.prepare_localization();
    feed_source(first);const auto first_image=g_hd.lookup(first.request);
    feed_source(second);const auto second_image=g_hd.lookup(second.request);
    feed_source(third);const auto third_image=g_hd.lookup(third.request);
    check(first_image && second_image && third_image && first_image!=second_image &&
          first_image->blocks.data()==second_image->blocks.data() &&
          first_image->blocks.data()==third_image->blocks.data(),"locale aliases did not share immutable blocks");
    g_texture_resident.clear_entries();
    g_texture_resident.capacity=data.size()-128;
    const auto alias_plan=[&](Source source,unsigned width,unsigned height) {
        // Both original uploads were completed above. Do not insert a submit
        // between these two material plans: their cold alias is same-frame.
        s=std::move(source);st.ctx[0].tex0=s.request.tex0;st.texa=s.request.texa;
        make_setup(st,0x110,w);
        const auto descriptor=plan();
        check(descriptor!=~0u && g_arena[descriptor+1]==width && g_arena[descriptor+2]==height,
              "shared resident payload changed the selected descriptor geometry");
        return g_arena[descriptor];
    };
    const auto a=alias_plan(first,128,64),b=alias_plan(second,64,128);
    check(g_texture_resident.used==g_texture_resident.capacity && !g_texture_resident.rollover &&
          g_texture_resident.transfers.size()==2 && g_texture_resident.transfers[0].warming &&
          !g_texture_resident.transfers[1].warming && g_texture_resident.transfers[1].arena==b*4 &&
          g_texture_resident.transfers[1].resident==g_texture_resident.transfers[0].resident,
          "same-submit locale aliases duplicated residency or consumed an uninitialized range");
    auto upload0=fake::arena_upload_bytes, arena_bytes=g_arena.size()*4;
    g_commands.push_back({kDisplay,1,1,push_params({0})});submit();post::drain();
    check(fake::arena_upload_bytes-upload0==arena_bytes-g_texture_resident.capacity &&
          fake::word(g_data,a)==0x68880080 && fake::word(g_data,b)==0x68880080,
          "cold alias failed to follow its warm copy or uploaded its payload twice");
    // This key has never entered the GPU cache: exercise warm payload sharing,
    // rather than the ordinary key hit for the already planned second image.
    const auto next=alias_plan(third,256,32);
    check(g_texture_resident.transfers.size()==1 && !g_texture_resident.transfers[0].warming &&
          g_texture_resident.transfers[0].resident==0 && !g_texture_resident.rollover,
          "warm locale alias failed to reuse the original resident range");
    upload0=fake::arena_upload_bytes;arena_bytes=g_arena.size()*4;
    fake::put(g_data,next,0xdeadc0de);
    g_commands.push_back({kDisplay,1,1,push_params({0})});submit();post::drain();
    check(fake::word(g_data,next)==0x68880080 &&
          fake::arena_upload_bytes-upload0==arena_bytes-g_texture_resident.capacity,
          "warm locale alias did not restore exact bytes through its resident copy");

    // Replacing a canonical key must not let its old pointer hint name the
    // new bytes when another alias first asks for the previous payload.
    g_texture_resident.clear_entries();g_texture_resident.capacity=gpu_resident->bytes.size();
    auto changed=std::make_shared<at1::hd::Image>(*first_image);
    std::vector<std::uint32_t> words(changed->blocks.begin(),changed->blocks.end());words[0]^=1;
    changed->blocks=std::move(words);
    const auto generation=g_hd.generation(),serial=g_serial;
    g_texture_resident.admit(0,first_image,generation,serial);
    g_texture_resident.admit(2048,changed,generation,serial);
    auto late_alias=std::make_shared<at1::hd::Image>(*second_image);late_alias->key="late-alias";
    const auto transfers=g_texture_resident.transfers.size();
    g_texture_resident.admit(4096,late_alias,generation,serial+1);
    check(g_texture_resident.rollover && g_texture_resident.transfers.size()==transfers,
          "stale payload index restored the replacement of its canonical key");
    // The original indexed Image can expire even when an alias keeps its
    // SharedWords alive. A stale weak hint must fall back to cold admission.
    // Discard the preceding diagnostic-only plan too: these independent
    // offsets start over, and no encoder executed its pending copies.
    g_texture_resident.transfers.clear();g_texture_resident.clear_entries();
    auto anchor=std::make_shared<at1::hd::Image>(*first_image);anchor->key="weak-anchor";
    auto successor=std::make_shared<at1::hd::Image>(*anchor);successor->key="weak-successor";
    g_texture_resident.admit(0,anchor,generation,serial);
    std::weak_ptr<const at1::hd::Image> retired=anchor;
    anchor.reset();
    check(retired.expired(),"resident payload index pinned its CPU image");
    g_texture_resident.finish_submit();
    g_texture_resident.admit(2048,successor,generation,serial+1);
    check(g_texture_resident.transfers.size()==1 && g_texture_resident.transfers[0].warming &&
          g_texture_resident.transfers[0].resident==successor->blocks.size()*4 &&
          !g_texture_resident.rollover,"expired alias hint failed to schedule a fresh cold copy");
    // These last direct admissions only inspect ownership; no commands use
    // their diagnostic offsets or execute their pending copies.
    g_texture_resident.transfers.clear();g_texture_resident.clear_entries();
    std::printf("NATIVE_HD_RESIDENT PASS: next-submit hits save %zu host bytes/copy; capture data intact\n",data.size()-128);
    std::puts("NATIVE_HD_RESIDENT_ALIASES PASS: one cold upload, independent geometry, same-submit/warm order, stale-key refusal");
}
void lru(const std::filesystem::path &root) {
    auto first=source(PSMT8,5,4);g_hd.configure(root.string());feed_source(first);const auto k1=expected(first);
    auto second=first;second.bytes[0]^=7;feed_source(second);const auto k2=expected(second);
    // Distinct source keys can select identical DDS bytes and now share one
    // resident payload. LRU pressure needs two genuinely different payloads.
    auto other=dds(128,64);other.back()^=1;
    save(root/(k1+".dds"),dds(128,64));save(root/(k2+".dds"),other);
    at1::hd::Consumer c(hd_locate,8192);c.configure(root.string());
    const auto publish=[&](Source &s){
        const std::uint32_t rec[11]={256,2,PSMT8,0,0,32,0,512,0,0,8};c.upload(rec,s.bytes);
        auto bytes=fake::bytes(256*4,17);const std::uint32_t pal[11]={1024,1,PSMCT32,0,0,16,0,256,0,0,32};c.upload(pal,bytes);
        const std::uint32_t clut[10]={0,1,1024,PSMCT32,0,0,1,0,0,0};c.palette_load(clut);s.request.slot=1;
    };
    publish(first);auto im=c.lookup(first.request);check(bool(im),"LRU first miss");im.reset();
    publish(second);im=c.lookup(second.request);check(bool(im) && c.stats().evict==1 && c.stats().cachebytes==8192,"LRU budget/retirement failure");
    im.reset();publish(first);im=c.lookup(first.request);check(bool(im) && c.stats().load==3 && c.stats().evict==2,"LRU evicted image was not reloaded");
    std::printf("native HD LRU: PASS (8192 byte budget, eviction and on-demand reload)\n");
}
void resident_pressure(const std::filesystem::path &root) {
    save(root/"1-2-00000893.dds",dds(16,16));
    auto first=source(PSMT8,5,4);g_hd.configure(root.string());feed_source(first);
    const auto k1=expected(first);
    auto second=first;second.bytes[0]^=7;feed_source(second);
    const auto k2=expected(second);
    auto small=dds(128,64,1);
    save(root/(k1+".dds"),small);save(root/(k2+".dds"),dds(128,64));
    at1::hd::Consumer c(hd_locate,8192);c.configure(root.string());
    const auto publish=[&](Source &s) {
        const std::uint32_t rec[11]={256,2,PSMT8,0,0,32,0,512,0,0,8};c.upload(rec,s.bytes);
        const auto bytes=fake::bytes(256*4,17);
        const std::uint32_t pal[11]={1024,1,PSMCT32,0,0,16,0,256,0,0,32};c.upload(pal,bytes);
        const std::uint32_t clut[10]={0,1,1024,PSMCT32,0,0,1,0,0,0};c.palette_load(clut);s.request.slot=1;
    };
    publish(first);auto image=c.lookup(first.request);
    check(image && image->blocks.size()*4==4096,"resident pressure first DDS missing");
    std::weak_ptr<const at1::hd::Image> old=image;
    g_mode=Mode::primary;
    g_texture_resident.buffer=fake::buffer(8192);
    g_texture_resident.capacity=8192;
    const auto warm=[&](const std::shared_ptr<const at1::hd::Image> &value) {
        const auto at=arena_append(value->blocks.data(),value->blocks.size()*4);
        g_texture_resident.admit(at,value,c.generation(),g_serial);
        g_commands.push_back({kDisplay,1,1,push_params({0})});
        submit();post::drain();
    };
    warm(image);
    check(fake::word(g_texture_resident.buffer,0)==0x07e0f800,"resident pressure cold copy missing");
    image.reset();
    // The GPU already owns its payload. Its optional index must not pin an
    // otherwise idle CPU image and prevent another valid DDS from fitting.
    publish(second);image=c.lookup(second.request);
    check(image && image->blocks.size()*4==8192 && c.stats().evict==1,
          "GPU residency pinned idle CPU DDS and permanently blocked cache admission");
    check(old.expired(),"resident index retained an evicted CPU image");
    image.reset();
    // An evicted image can be read again with different selected bytes. The
    // expired identity cannot certify the old GPU range as an exact hit.
    put32(small,128,0x12345678);save(root/(k1+".dds"),small);
    publish(first);image=c.lookup(first.request);
    check(image && image->blocks[0]==0x12345678 && c.stats().evict==2,
          "evicted DDS did not load its current payload");
    const auto copies=fake::copy_records.size();
    warm(image);
    check(fake::copy_records.size()==copies+1 && fake::copy_records.back().to==g_texture_resident.buffer &&
          fake::copy_records.back().destination==4096,
          "expired resident identity reused old GPU bytes instead of a cold copy");
    check(fake::word(g_texture_resident.buffer,0)==0x07e0f800 &&
          fake::word(g_texture_resident.buffer,1024)==0x12345678,
          "new DDS payload overwrote or aliased the previous resident range");
    std::printf("NATIVE_HD_RESIDENT_PRESSURE PASS: CPU eviction, budget recovery and expired GPU identity\n");
}
void decode() {
    for(unsigned fmt:{1u,2u,3u}) {
        auto bytes=dds(4,4,fmt);auto im=at1::hd::parse_dds(bytes);
        for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x) {
            const auto c=at1::hd::decode_texel(im,x,y);check((c&0xffffff)!=0,"BC color unexpectedly zero");
            if(fmt==3 && x==0 && y==0)check((c>>24)==128,"raw GS alpha normalized");
            if(fmt==2)check((c>>24)==(y*4+x)*17u,"BC2 alpha nibble mismatch");
        }
        bytes.pop_back();bool bad=false;try{at1::hd::parse_dds(bytes);}catch(const std::exception&){bad=true;}check(bad,"truncated DDS admitted");
    }
    check(at1::hd::normalize_name("0001-0002-r0080005000000000-00006213.dds")=="1-2-r0x48-00002213","legacy region/TCC normalize mismatch");
    check(at1::hd::normalize_name("1-2-mip1-00006213.dds").empty(),"mip file treated as base");
    std::printf("native HD DDS: PASS (BC1/2/3, raw alpha, truncation, normalized legacy names)\n");
}
}
#ifndef AT1_HD_HELPERS_ONLY
int main(int argc,char **argv) {
    using namespace ps2::gs::gpu;
    try {
        if(argc==3 && std::string(argv[1])=="--resident") {
            fake::init();std::filesystem::path root(argv[2]);std::filesystem::create_directories(root);
            hdtest::resident(root);return 0;
        }
        if(argc==3 && std::string(argv[1])=="--resident-pressure") {
            fake::init();std::filesystem::path root(argv[2]);std::filesystem::create_directories(root);
            hdtest::resident_pressure(root);return 0;
        }
        if(argc==3 && std::string(argv[1])=="--invalidation") {
            fake::init();std::filesystem::path root(argv[2]);std::filesystem::create_directories(root);
            hdtest::invalidation(root);return 0;
        }
        if(argc==3 && std::string(argv[1])=="--readonly-pack") {
            fake::init();g_hd.configure(argv[2]);
            fake::check(g_hd.indexed()==4807,"supplied pack native normalized index differs from 4807");
            for(const auto&e:std::filesystem::recursive_directory_iterator(std::filesystem::path(argv[2]))) {
                if(!e.is_regular_file() || at1::hd::normalize_name(e.path().filename().string()).empty())continue;
                std::ifstream f(e.path(),std::ios::binary);std::vector<std::uint8_t>b(std::size_t(e.file_size()));f.read(reinterpret_cast<char*>(b.data()),std::streamsize(b.size()));
                const auto im=at1::hd::parse_dds(b);fake::check(im.format==3,"first real pack DDS not BC3");
                (void)at1::hd::decode_texel(im,0,0);
                std::printf("NATIVE_HD_READONLY_PACK PASS indexed=%zu first_DDS=%ux%u BC%u lookup=0 draw=0\n",g_hd.indexed(),im.width,im.height,im.format);return 0;
            }
            fake::forbidden();
        }
        fake::check(argc==2,"owned fixture path required");fake::init();std::filesystem::path root(argv[1]);std::filesystem::create_directories(root);
        hdtest::decode();hdtest::consumer(root);hdtest::hash_abort(root);hdtest::planner(root);hdtest::planner(root,true);hdtest::lru(root);
        std::printf("NATIVE_HD_CPU PASS checks=%d real_gpu=NOT_RUN real_pack_hash=NOT_RUN\n",fake::checks);return 0;
    } catch(const std::exception&e){std::fprintf(stderr,"NATIVE_HD_CPU FAIL %s\n",e.what());return 1;}
}
#endif
