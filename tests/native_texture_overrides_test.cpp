// Production resolver, DDS parser and Consumer ownership tests. Synthetic 4x4
// uploads use a linear locator; this is not evidence for GS/GPU/game rendering.
#include "at1_hd_textures.hpp"
#include "at1_model_sha256.hpp"
#include <algorithm>
#include <bit>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <new>
#include <semaphore>
#include <stdexcept>
#include <thread>

// Exercise the real allocation/read boundary without production test hooks.
// In particular, resizing a fixture at its payload allocation proves that a
// previously checked file extent cannot certify a truncated/mutated load.
namespace intake_probe {
bool active=false, mutated=false, fail_payload=false;
std::size_t payload=0, largest=0, payload_allocations=0;
const std::filesystem::path *resize_path=nullptr;
std::uintmax_t resize_to=0;
void observe(std::size_t size) {
    if (!active) return;
    largest=std::max(largest,size);
    if (size>=payload) ++payload_allocations;
    if (size!=payload) return;
    if (resize_path) {
        const auto *path=resize_path;resize_path=nullptr;
        std::error_code error;std::filesystem::resize_file(*path,resize_to,error);
        mutated=!error;
    }
    if (fail_payload) { fail_payload=false;throw std::bad_alloc{}; }
}
struct Scope {
    explicit Scope(std::size_t bytes) { payload=bytes;largest=payload_allocations=0;mutated=false;active=true; }
    ~Scope() { active=false;resize_path=nullptr;fail_payload=false; }
};
}
namespace cache_probe {
const at1::hd::Stats *stats=nullptr;
std::uint64_t previous_hits=0;
std::size_t calls=0, fail_at=0, failed_size=0;
bool failed=false;
void observe(std::size_t size) {
    // Only the real selected-key cache admission is under injection. Request
    // memo/source hashing occurs before hit and is outside this failure sweep.
    if (!stats || stats->hit==previous_hits) return;
    if (++calls==fail_at) { failed=true;failed_size=size;throw std::bad_alloc{}; }
}
struct Scope {
    Scope(const at1::hd::Stats &value,std::size_t failure) {
        stats=&value;previous_hits=value.hit;calls=0;fail_at=failure;failed=false;failed_size=0;
    }
    ~Scope() { stats=nullptr; }
};
}
namespace worker_probe {
std::atomic<std::size_t> pause_at{};
std::binary_semaphore entered{0}, proceed{0};
void observe(std::size_t size) {
    auto match=size;
    if (size && pause_at.compare_exchange_strong(match,0)) {
        entered.release();
        static_cast<void>(proceed.try_acquire_for(std::chrono::seconds(5)));
    }
}
struct Pause {
    explicit Pause(std::size_t bytes) { pause_at.store(bytes); }
    ~Pause() { resume(); }
    void resume() {
        if (paused) { paused=false; pause_at.store(0); proceed.release(); }
    }
    bool paused=true;
};
}
void *operator new(std::size_t size) {
    cache_probe::observe(size);
    intake_probe::observe(size);
    worker_probe::observe(size);
    if (auto *p=std::malloc(size?size:1)) return p;
    throw std::bad_alloc{};
}
void *operator new[](std::size_t size) { return ::operator new(size); }
[[gnu::noinline]] void operator delete(void *p) noexcept { std::free(p); }
void operator delete[](void *p) noexcept { ::operator delete(p); }
void operator delete(void *p,std::size_t) noexcept { ::operator delete(p); }
void operator delete[](void *p,std::size_t) noexcept { ::operator delete(p); }

namespace {
using namespace at1::hd;
using Bytes=std::vector<std::uint8_t>;
using Path=std::filesystem::path;
unsigned checks=0;
void check(bool ok,const char *message) { ++checks; if (!ok) throw std::runtime_error(message); }
void put(Bytes &b,std::size_t at,std::uint32_t value) {
    for (unsigned i=0;i<4;++i) b[at+i]=std::uint8_t(value>>(i*8));
}
Bytes dds(std::uint32_t marker,unsigned side=4) {
    Bytes b(128+std::size_t((side+3)/4)*((side+3)/4)*16);
    put(b,0,0x20534444); put(b,4,124); put(b,8,0x81007);
    put(b,12,side); put(b,16,side); put(b,20,unsigned(b.size()-128));
    put(b,76,32); put(b,80,4); put(b,84,0x35545844); put(b,108,0x1000);
    for (std::size_t p=128;p<b.size();p+=16) { put(b,p,marker); put(b,p+8,0x07e0f800); }
    return b;
}
Bytes dds_levels(unsigned width,unsigned height,unsigned format,unsigned mips,bool dx10) {
    const auto header=dx10?148u:128u, stride=format==1?8u:16u;
    auto total=std::size_t(header);
    unsigned w=width,h=height;
    for (unsigned i=0;i<std::max(1u,mips);++i) {
        total+=std::size_t((w+3)/4)*((h+3)/4)*stride;
        w=std::max(1u,w/2); h=std::max(1u,h/2);
    }
    Bytes b(total);
    put(b,0,0x20534444); put(b,4,124); put(b,8,0x81007|(mips?0x20000:0));
    put(b,12,height); put(b,16,width); put(b,20,((width+3)/4)*((height+3)/4)*stride);
    put(b,28,mips); put(b,76,32); put(b,80,4);
    put(b,84,dx10?0x30315844:format==1?0x31545844:format==2?0x33545844:0x35545844);
    put(b,108,mips>1?0x401008:0x1000);
    if (dx10) {
        put(b,128,format==1?71:format==2?74:77); put(b,132,3); put(b,140,1);
    }
    // Distinct words across the complete mip chain make either a wrong offset
    // or an accidental inclusion of lower-level blocks visible to the test.
    for (std::size_t i=header;i<total;i+=4) put(b,i,0x12340000u+unsigned((i-header)/4));
    return b;
}
Bytes mip_dds(unsigned width,unsigned height,unsigned format=3,bool dx10=false) {
    const auto levels=unsigned(std::bit_width(std::max(width,height))),stride=format==1?8u:16u;
    const auto base=std::size_t((width+3)/4)*((height+3)/4)*stride;
    const auto header=dx10?148u:128u;
    std::size_t total=header;
    for (unsigned i=0,w=width,h=height;i<levels;++i,w=std::max(1u,w/2),h=std::max(1u,h/2))
        total+=std::size_t((w+3)/4)*((h+3)/4)*stride;
    Bytes b(total);
    put(b,0,0x20534444);put(b,4,124);put(b,8,0xa1007);
    put(b,12,height);put(b,16,width);put(b,20,unsigned(base));put(b,28,levels);
    put(b,76,32);put(b,80,4);put(b,108,0x401008);
    put(b,84,dx10?0x30315844:format==1?0x31545844:format==2?0x33545844:0x35545844);
    if (dx10) { put(b,128,format==1?71:format==2?74:77);put(b,132,3);put(b,140,1);put(b,144,1); }
    for (std::size_t i=header;i<b.size();++i) b[i]=std::uint8_t(i*37+19);
    return b;
}
void save(const Path &p,const Bytes &bytes) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream f(p,std::ios::binary);
    f.write(reinterpret_cast<const char *>(bytes.data()),std::streamsize(bytes.size()));
    check(bool(f),"could not write isolated texture fixture");
}
Location locate(std::uint32_t psm,std::uint32_t bp,std::uint32_t,
                std::uint32_t x,std::uint32_t y) {
    if (psm==0x13) {
        const auto byte=y*16+x;
        return {bp*64+byte/4,(byte%4)*8,255u};
    }
    check(psm==0,"fixture supports CT32 and T8 only");
    return {bp*64+y*16+x,0,~0u};
}
struct Source {
    Bytes bytes=Bytes(64);
    Request request{256u|(1ull<<14)|(2ull<<26)|(2ull<<30),0,0,0,false};
    explicit Source(unsigned seed) { for (unsigned i=0;i<bytes.size();++i) bytes[i]=std::uint8_t(i+seed); }
    void feed(Consumer &c) const {
        const std::uint32_t rec[11]={256,1,0,0,0,4,0,16,0,0,32};
        c.upload(rec,bytes);
    }
    std::string key(Consumer &c) const {
        feed(c); std::string key; c.lookup(request,&key);
        check(!key.empty(),"coherent fixture did not produce content key");
        return key;
    }
};
struct Fixture {
    Path hd,ru,fix;
    Source a{17},b{89},c{134};
    std::string ka,kb,kc;
    explicit Fixture(const Path &root):hd(root/"hd"),ru(root/"ru"),fix(root/"fixes") {
        save(hd/"1-00000000.dds",dds(0));
        Consumer reader(locate);reader.configure(hd.string());
        ka=a.key(reader);kb=b.key(reader);kc=c.key(reader);
        check(ka!=kb && kb!=kc && ka!=kc,"source fixture content keys collided");
        std::filesystem::remove(hd/"1-00000000.dds");
        save(hd/(ka+".dds"),dds(0x11));save(hd/(kb+".dds"),dds(0x12));save(hd/(kc+".dds"),dds(0x13));
        save(fix/(ka+".dds"),dds(0x21));save(fix/(kb+".dds"),dds(0x22));
        save(ru/(ka+".dds"),dds(0x31));
    }
};
void verify(Consumer &c,const Source &s,std::uint32_t value,OverrideLayer layer) {
    s.feed(c);const auto im=c.lookup(s.request);
    check(im && im->blocks[0]==value && im->source.layer==layer,"wrong override layer/payload");
    const auto *source=c.override_source(im->key);
    check(source && source->layer==layer && source->path==im->source.path,"resolved source lost at lookup");
}
void precedence(const Path &root) {
    Fixture f(root);Consumer c(locate);
    for (unsigned bits=0;bits<8;++bits) {
        const auto hd=(bits&1)?f.hd.string():"",fix=(bits&2)?f.fix.string():"",ru=(bits&4)?f.ru.string():"";
        c.configure(hd,ru,fix);
        check(c.stats().load==0 && c.stats().bad_dds==0,"index preloaded DDS data");
        if (bits) verify(c,f.a,(bits&4)?0x31:(bits&2)?0x21:0x11,
                         (bits&4)?OverrideLayer::localization:(bits&2)?OverrideLayer::native_fix:OverrideLayer::user_hd);
        else {
            f.a.feed(c);std::string stale="previous-key";
            check(!c.lookup(f.a.request,&stale) && !c.enabled() && stale.empty(),"disabled lookup retained replacement/key");
        }
    }
    c.configure(f.hd.string(),f.ru.string(),f.fix.string());
    check(c.indexed()==3,"overlapping keys were counted multiple times");
    verify(c,f.b,0x22,OverrideLayer::native_fix);
    verify(c,f.c,0x13,OverrideLayer::user_hd);
    Source unknown(255);unknown.feed(c);
    std::string key;check(!c.lookup(unknown.request,&key) && !c.override_source(key),"unmapped source received guessed override");
    // The familiar PCSX2 pack parent remains an accepted user-HD root.
    const auto pack=root/"pack";save(pack/"replacements"/(f.ka+".dds"),dds(0x41));
    c.configure(pack.string());verify(c,f.a,0x41,OverrideLayer::user_hd);
}
void localization_startup(const Path &root) {
    Fixture f(root);
    constexpr auto locale=OverrideLayer::localization, hd=OverrideLayer::user_hd;
    Consumer c(locate,32); // One pinned BC3 block; enough room to churn one HD block.
    c.configure(f.hd.string(),f.ru.string());
    check(!c.stats().dds_read_bytes,"configure must remain index-only");
    c.prepare_localization();
    check(c.stats().load==1 && c.stats().cachebytes==16 && c.stats().dds_read_bytes==144,
          "startup did not load exactly the active locale");
    const auto ru_a=f.ru/(f.ka+".dds");
    save(ru_a,dds(0x61));
    verify(c,f.a,0x31,locale);
    check(c.stats().dds_read_bytes==144,"first localized draw performed disk intake");
    verify(c,f.b,0x12,hd);
    verify(c,f.c,0x13,hd);
    c.reset();
    verify(c,f.a,0x31,locale);
    check(c.stats().dds_read_bytes==3*144,"cache pressure or reset re-read pinned locale");

    const auto ru_b=f.ru/(f.kb+".dds");
    save(ru_b,dds(0x62));
    c.configure(f.hd.string(),f.ru.string());
    c.prepare_localization();
    check(!c.stats().load && !c.stats().cachebytes,"over-budget pack published a partial set");
    verify(c,f.a,0x61,locale);
    verify(c,f.b,0x62,locale);

    Consumer campaign(locate,32,32);
    campaign.configure(f.hd.string(),f.ru.string());
    campaign.prepare_localization();
    check(campaign.stats().cachebytes==32 && campaign.stats().load==2,"campaign locale was discarded at the shared cap");
    verify(campaign,f.a,0x61,locale); verify(campaign,f.b,0x62,locale);
    check(campaign.stats().dds_read_bytes==288,"campaign first draw read a locale DDS");
    verify(campaign,f.c,0x13,hd);
    check(campaign.stats().cachebytes==48,"pinned campaign displaced optional HD");
    campaign.configure(f.hd.string());
    verify(campaign,f.a,0x11,hd); verify(campaign,f.b,0x12,hd); verify(campaign,f.c,0x13,hd);
    check(campaign.stats().cachebytes==32,"unmount retained locale allowance");

    Consumer larger(locate,64);
    save(ru_b,Bytes(3));
    larger.configure(f.hd.string(),f.ru.string());
    larger.prepare_localization();
    check(!larger.stats().load && !larger.stats().cachebytes,"corrupt pack published a partial set");
    f.b.feed(larger);
    check(!larger.lookup(f.b.request) && larger.stats().bad_dds==1,
          "corrupt locale must not select the lower HD layer");
    verify(larger,f.a,0x61,locale);

    c.configure(f.hd.string());
    c.prepare_localization();
    check(!c.stats().dds_read_bytes,"startup read optional HD content");
    verify(c,f.a,0x11,hd);
}
void localization_aliases(const Path &root) {
    Fixture f(root);
    const auto ru=root/"aliases";
    constexpr unsigned side=512;
    constexpr std::size_t base=side*side;
    const auto original=dds(0x31,side);
    auto distinct=original;distinct.back()^=1; // Same extent and prefix; only the final byte differs.
    save(ru/"0-00000000.dds",distinct);
    save(ru/"1-00000000.dds",distinct); // Alias while another full payload still fits.
    save(ru/"2-00000000.dds",original);

    // Two real source selectors, with lower-priority compatible DDS files.
    // Their asset-* keys sort after the two distinct payloads that exhaust the cap.
    auto catalog=std::make_shared<at1::resources::SourceCatalog>();
    const auto add_asset=[&](const Source &source,char id) {
        Bytes tim2(64);
        put(tim2,0,0x324d4954);put(tim2,4,0x00010004);
        put(tim2,16,112);put(tim2,24,64);put(tim2,28,48);
        put(tim2,32,0x03000100);put(tim2,36,0x00040004);
        put(tim2,40,std::uint32_t(source.request.tex0));
        put(tim2,44,std::uint32_t(source.request.tex0>>32));
        tim2.insert(tim2.end(),source.bytes.begin(),source.bytes.end());
        const auto suffix=std::string(64,id);
        auto &asset=catalog->assets.emplace_back();
        asset.asset_id="at1:"+suffix;asset.tim2=std::move(tim2);
        return "asset-"+suffix;
    };
    const auto a=add_asset(f.a,'a'),b=add_asset(f.b,'b');
    const auto pa=ru/(a+".dds"),pb=ru/(b+".dds");
    save(pa,original);
    auto bc2=original;put(bc2,84,0x33545844);save(pb,bc2);
    const auto digest=at1::model_resource::detail::sha256({original.data()+128,base});
    std::string hex;
    for (auto byte:digest) {hex+="0123456789abcdef"[byte>>4];hex+="0123456789abcdef"[byte&15];}
    const auto profile=Path(pb.string()+".at1style");
    const auto style="AT1STYLE1 "+b+" 512 512 2 "+hex+" painted2d\n";
    save(profile,Bytes(style.begin(),style.end()));

    Consumer c(locate,base,2*base);
    c.bind_sources(catalog);
    const auto configure=[&] {c.configure(f.hd.string(),ru.string());};
    configure();
    {
        intake_probe::Scope measure(base);
        c.prepare_localization();
        check(c.stats().load==5 && c.stats().cachebytes==2*base,"aliases after a full startup cap discarded the locale set");
        check(intake_probe::payload_allocations<=3,"startup allocated a full payload for an alias beyond the cap");
    }
    const auto reads=c.stats().dds_read_bytes;
    check(reads==5*(128+base),"streamed alias did not read the complete base exactly once");
    const auto lookup=[&](const Source &source) {source.feed(c);return c.lookup(source.request);};
    const auto ia=lookup(f.a),ib=lookup(f.b);
    check(ia && ib && ia!=ib && ia->blocks.data()==ib->blocks.data(),"alias did not share only the immutable payload");
    check(ia->key==a && ib->key==b && ia->source.key==a && ib->source.key==b &&
          ia->source.path==pa && ib->source.path==pb && ia->source.layer==OverrideLayer::localization &&
          ib->source.layer==OverrideLayer::localization && ia->format==3 && ib->format==2 &&
          ia->art_profile==ArtProfile::original_filter && ib->art_profile==ArtProfile::painted2d,
          "aliases lost their independently selected key, source, format or style");

    c.reset();
    check(!c.lookup(f.b.request) && lookup(f.b)==ib && c.stats().dds_read_bytes==reads,
          "reset reused stale selector evidence or reloaded the resident alias");
    // An otherwise identical asset with a changed final byte must refuse the
    // whole warm set, never resolve to the previous generation's payload.
    std::filesystem::remove(profile);distinct.back()^=2;save(pb,distinct);configure();
    c.prepare_localization();
    check(!c.stats().load && !c.stats().cachebytes,"unequal payload after cap published a partial locale set");
    const auto changed=lookup(f.b);
    check(changed && changed->key==b && changed->blocks.back()!=ib->blocks.back() &&
          changed->art_profile==ArtProfile::original_filter,"reconfigure reused previous alias bytes/style or wrong selector");

    // An equal payload does not authorize another key's style sidecar.
    save(pb,bc2);auto bad_style=style;bad_style.replace(bad_style.find(b),b.size(),a);
    save(profile,Bytes(bad_style.begin(),bad_style.end()));configure();c.prepare_localization();
    check(!c.stats().load && !c.stats().cachebytes && !lookup(f.b) && c.stats().bad_dds==1,
          "corrupt alias style warmed the pack or fell through to HD");
}
void payload_layers(const Path &root, bool background) {
    using namespace std::chrono_literals;
    Fixture f(root);
    constexpr unsigned side=64;
    constexpr std::size_t base=side*side;
    const auto original=dds(0x31,side);
    auto correction=original;
    put(correction,12,32);put(correction,16,128);put(correction,84,0x33545844);
    save(f.ru/(f.ka+".dds"),original);
    save(f.fix/(f.kb+".dds"),correction);
    save(f.hd/(f.kc+".dds"),original);
    const auto digest=at1::model_resource::detail::sha256({correction.data()+128,base});
    std::string hex;
    for (auto byte:digest) {hex+="0123456789abcdef"[byte>>4];hex+="0123456789abcdef"[byte&15];}
    const auto style="AT1STYLE1 "+f.kb+" 128 32 2 "+hex+" painted2d\n";
    save(Path((f.fix/(f.kb+".dds")).string()+".at1style"),Bytes(style.begin(),style.end()));
    // This fourth source has exactly the same bytes but invalid own metadata.
    // A resident alias must never bypass its selected file's validation.
    Source invalid{211};
    Consumer keys(locate);keys.configure(f.hd.string());
    const auto invalid_key=invalid.key(keys);
    save(f.fix/(invalid_key+".dds"),original);
    save(Path((f.fix/(invalid_key+".dds")).string()+".at1style"),Bytes{'b','a','d'});
    for (bool warm:{false,true}) {
        Consumer c(locate,base,base);
        c.configure(f.hd.string(),f.ru.string(),f.fix.string(),
                    background?Consumer::UserHdLoading::background:Consumer::UserHdLoading::immediate);
        if (warm) c.prepare_localization();
        const auto lookup=[&](const Source &source) {source.feed(c);return c.lookup(source.request);};
        const auto a=lookup(f.a),b=lookup(f.b);
        check(a && b,"full budget rejected a native-fix alias of localized bytes");
        auto hd=lookup(f.c);
        if (background) {
            check(!hd,"optional HD did not retain frame-boundary publication");
            const auto deadline=std::chrono::steady_clock::now()+3s;
            while (!c.stats().streamed && std::chrono::steady_clock::now()<deadline) {
                c.publish_ready();std::this_thread::sleep_for(1ms);
            }
            hd=lookup(f.c);
        }
        check(hd && a!=b && b!=hd && a!=hd && a->blocks.data()==b->blocks.data() &&
              a->blocks.data()==hd->blocks.data(),"override layers did not share only immutable bytes");
        check(a->key==f.ka && b->key==f.kb && hd->key==f.kc &&
              a->source.layer==OverrideLayer::localization && b->source.layer==OverrideLayer::native_fix &&
              hd->source.layer==OverrideLayer::user_hd && a->source.path==f.ru/(f.ka+".dds") &&
              b->source.path==f.fix/(f.kb+".dds") && hd->source.path==f.hd/(f.kc+".dds") &&
              a->width==64 && a->height==64 && b->width==128 && b->height==32 &&
              a->format==3 && b->format==2 && hd->format==3 &&
              a->art_profile==ArtProfile::original_filter && b->art_profile==ArtProfile::painted2d &&
              hd->art_profile==ArtProfile::original_filter,"payload sharing changed selected metadata");
        check(c.stats().load==3 && c.stats().cachebytes==base && !c.stats().evict && !c.stats().reject,
              "same payload was charged repeatedly or displaced a live alias");
        const auto reads=c.stats().dds_read_bytes;
        c.reset();
        check(!c.lookup(f.c.request) && lookup(f.a)==a && lookup(f.b)==b && lookup(f.c)==hd &&
              c.stats().dds_read_bytes==reads,"reset broke alias lifetime or repeated file intake");
        check(!lookup(invalid) && c.stats().bad_dds==1 && c.stats().cachebytes==base,
              "payload alias bypassed selected style validation");
        // Reconfiguration may drop the cache, but returned immutable images
        // still own their bytes and keep independent interpretation.
        c.configure({});
        check(a->blocks==parse_dds(original).blocks && b->blocks==parse_dds(correction).blocks &&
              decode_texel(*a,0,0)==decode_texel(parse_dds(original),0,0) &&
              decode_texel(*b,0,0)==decode_texel(parse_dds(correction),0,0),
              "cache retirement changed returned alias data or format");
    }
    const auto unchanged=[&](const Path &path,const Bytes &expected) {
        std::ifstream input(path,std::ios::binary);
        return Bytes(std::istreambuf_iterator<char>(input),{})==expected;
    };
    check(unchanged(f.ru/(f.ka+".dds"),original) && unchanged(f.fix/(f.kb+".dds"),correction) &&
          unchanged(f.hd/(f.kc+".dds"),original),"runtime modified a source DDS");
}
void payload_eviction(const Path &root) {
    Fixture f(root);
    constexpr std::size_t base=16;
    for (const auto &key:{f.ka,f.kb,f.kc}) save(f.hd/(key+".dds"),dds(0x51));
    Source next{211};
    Consumer keys(locate);keys.configure(f.hd.string());
    const auto next_key=next.key(keys);
    save(f.hd/(next_key+".dds"),dds(0x61));
    Consumer c(locate,base);c.configure(f.hd.string());
    const auto lookup=[&](const Source &source) {source.feed(c);return c.lookup(source.request);};
    auto a=lookup(f.a),b=lookup(f.b),alias=lookup(f.c);
    check(a && b && alias && c.stats().cachebytes==base && c.stats().load==3,
          "demand aliases consumed separate cache budgets");
    const std::weak_ptr<const Image> old_a=a,old_b=b,old_c=alias;
    a.reset();alias.reset();
    check(!lookup(next) && !c.stats().evict && c.stats().cachebytes==base &&
          !old_a.expired() && !old_c.expired(),"a pinned alias allowed partial payload eviction");
    const auto reads=c.stats().dds_read_bytes;
    check(!lookup(next) && c.stats().dds_read_bytes==reads,"unchanged alias pressure repeated disk intake");
    b.reset();
    auto replacement=lookup(next);
    check(replacement && replacement->blocks[0]==0x61 && c.stats().cachebytes==base &&
          c.stats().load==4 && c.stats().evict==3 && old_a.expired() && old_b.expired() && old_c.expired(),
          "payload retirement did not release all logical aliases and charge the bytes once");
    replacement.reset();save(f.hd/(f.ka+".dds"),dds(0x71));
    const auto reloaded=lookup(f.a);
    check(reloaded && reloaded->blocks[0]==0x71 && c.stats().cachebytes==base && c.stats().evict==4,
          "retired payload index reused outdated bytes on reload");

    // C was refused while X filled the cache. B subsequently brings in Y,
    // then pins it: C must retry as Y's alias even though no free bytes exist.
    save(f.hd/(f.kb+".dds"),dds(0x81));save(f.hd/(f.kc+".dds"),dds(0x81));
    Consumer pending(locate,base);pending.configure(f.hd.string());
    const auto get=[&](const Source &source) {source.feed(pending);return pending.lookup(source.request);};
    auto x=get(f.a);
    check(x && !get(f.c),"waiting alias fixture did not encounter real pin pressure");
    x.reset();
    const auto y=get(f.b),retry=get(f.c);
    check(y && retry && y->blocks.data()==retry->blocks.data() && pending.stats().cachebytes==base &&
          pending.stats().load==3 && pending.stats().evict==1,
          "new resident bytes did not unblock a previously refused alias");
    check(!get(next),"different payload bypassed the shared group's live pins");
    const auto blocked_reads=pending.stats().dds_read_bytes;
    check(get(f.c)==retry && !get(next) && pending.stats().dds_read_bytes==blocked_reads,
          "unchanged payload membership repeatedly retried an unrelated refused file");
}
void background(const Path &root) {
    using namespace std::chrono_literals;
    const auto loading=Consumer::UserHdLoading::background;
    Fixture f(root);
    Consumer c(locate);
    constexpr std::size_t large=4u<<20, gate=1u<<20;
    save(f.hd/(f.kb+".dds"),dds(0x51,2048));
    save(f.hd/(f.kc+".dds"),dds(0x53,1024));
    c.configure(f.hd.string(),f.ru.string(),{},loading);
    worker_probe::Pause pause(gate);
    for (const auto *source : {&f.b,&f.c}) {
        source->feed(c);
        check(!c.lookup(source->request),"cold HD lookup blocked for file intake");
        check(!c.lookup(source->request),"pending HD lookup published mid-frame");
    }
    check(worker_probe::entered.try_acquire_for(3s),"background DDS never reached its payload");
    auto original=c.snapshot(f.c.request);
    check(original && original->source.layer==OverrideLayer::none,"pending HD displaced the native original snapshot");
    verify(c,f.a,0x31,OverrideLayer::localization);
    check(c.stats().dds_read_bytes==144 && c.stats().load==1,"worker updated the live cache before a frame boundary");
    c.publish_ready();
    f.b.feed(c);
    const auto image=c.lookup(f.b.request);
    check(image && image->width==2048 && image->blocks[0]==0x51 && c.stats().streamed==1,
          "ready DDS was not published while the reader was stalled");
    check(c.stats().dds_read_bytes==large+272,"duplicate request scheduled redundant file intake");

    pause.resume();
    const auto await=[&](const auto &complete) {
        const auto deadline=std::chrono::steady_clock::now()+3s;
        while (!complete() && std::chrono::steady_clock::now()<deadline) {
            c.publish_ready();
            std::this_thread::sleep_for(1ms);
        }
        check(complete(),"DDS work did not finish within the fixture deadline");
    };
    await([&] { return c.stats().streamed==2; });
    verify(c,f.c,0x53,OverrideLayer::user_hd);

    // Record three ready jobs ahead of a paused fourth. Only one large base
    // level may enter the cache in a frame, even when the disk is already done.
    Source d(211);
    const auto kd=d.key(c);
    save(f.hd/(f.ka+".dds"),dds(0x54,2048));
    save(f.hd/(f.kc+".dds"),dds(0x55,4));
    save(f.hd/(kd+".dds"),dds(0x56,1024));
    c.configure(f.hd.string(),{},{},loading);
    worker_probe::Pause throttle(gate);
    for (const auto *source : {&f.a,&f.b,&f.c,&d}) {
        source->feed(c);
        check(!c.lookup(source->request),"cold reconfiguration reused a resident");
    }
    check(worker_probe::entered.try_acquire_for(3s),"queued jobs did not reach the frame-budget barrier");
    c.publish_ready();
    check(c.stats().streamed==1 && c.stats().cachebytes==large,"one frame published more than its DDS budget");
    c.publish_ready();
    check(c.stats().streamed==2 && c.stats().cachebytes==2*large,"the deferred DDS did not progress next frame");
    throttle.resume();
    await([&] { return c.stats().streamed==4; });
    verify(c,f.c,0x55,OverrideLayer::user_hd);

    // While a generation has pending work, reconfigure to a different file
    // at the same key, then test negative caching on the new generation.
    c.configure(f.hd.string(),{},{},loading);
    f.b.feed(c);
    check(!c.lookup(f.b.request),"generation did not queue new work");
    save(f.fix/(f.kb+".dds"),dds(0x62));
    c.configure(f.hd.string(),{},f.fix.string(),loading);
    c.publish_ready();
    verify(c,f.b,0x62,OverrideLayer::native_fix);
    check(!c.stats().streamed,"a result from the old pack generation was applied");
    save(f.hd/(f.kc+".dds"),Bytes(3));
    f.c.feed(c);
    check(!c.lookup(f.c.request),"corrupt background image published");
    await([&] { return c.stats().bad_dds==1; });
    const auto read=c.stats().dds_read_bytes;
    check(!c.lookup(f.c.request) && c.stats().dds_read_bytes==read,"corrupt background image retried");
}
void background_pressure(const Path &root) {
    using namespace std::chrono_literals;
    Fixture f(root);
    constexpr std::size_t payload=256*256;
    save(f.hd/(f.ka+".dds"),dds(0x51,256));
    save(f.hd/(f.kb+".dds"),dds(0x52,256));
    Consumer c(locate,payload);
    c.configure(f.hd.string(),{},{},Consumer::UserHdLoading::background);
    const auto await=[&](const auto &complete,const auto &frame) {
        const auto deadline=std::chrono::steady_clock::now()+3s;
        while (!complete() && std::chrono::steady_clock::now()<deadline) {
            frame();
            c.publish_ready();
            std::this_thread::sleep_for(1ms);
        }
        check(complete(),"background pressure fixture exceeded its worker deadline");
    };
    f.a.feed(c);check(!c.lookup(f.a.request),"cold first image did not queue");
    await([&] { return c.stats().streamed==1; },[] {});
    f.a.feed(c);
    const std::weak_ptr<const Image> first=c.lookup(f.a.request);
    check(!first.expired() && first.use_count()==1,"fixture must not pin its rendered payload");
    // The GPU arena can own copied bytes without retaining the Image. Both
    // sources stay on screen, but their optional replacements do not fit
    // together. A ready job must not turn the visible first image back into
    // its original while selecting the second, then reverse that next frame.
    const auto visible=[&] {
        f.a.feed(c);
        const auto image=c.lookup(f.a.request);
        check(image && image==first.lock(),"visible streamed image flickered back to its original");
    };
    const auto deferred=[&] {
        f.b.feed(c);
        check(!c.lookup(f.b.request),"working set admitted an over-budget optional image");
        const auto original=c.snapshot(f.b.request);
        check(original && original->source.layer==OverrideLayer::none,
              "deferred optional image refused its coherent original snapshot");
    };
    worker_probe::Pause pause(payload);
    visible();deferred();
    check(worker_probe::entered.try_acquire_for(3s),"second DDS did not pause before payload intake");
    c.publish_ready(); // completes the source frame while B is still pending
    for (unsigned blank=0;blank<3;++blank) c.publish_ready();
    pause.resume();
    // I/O now completes during empty Vblanks, without new draw lookups. The
    // retained source is still visible and must keep its working set.
    await([&] { return c.stats().dds_read_bytes==2*(128+payload); },[] {});
    check(!first.expired() && c.stats().evict==0 && c.stats().load==1 && c.stats().cachebytes==payload,
          "frame publication evicted an image used by the source frame");
    const auto reads=c.stats().dds_read_bytes;
    for (unsigned frame=0;frame<16;++frame) {
        if (frame%2) { visible();deferred(); }
        else { deferred();visible(); }
        c.publish_ready();
        std::this_thread::sleep_for(1ms);
    }
    check(c.stats().dds_read_bytes==reads && c.stats().evict==0,
          "stable over-budget working set repeatedly reread or evicted DDS images");
    // Once the scene stops using the first image, normal LRU admission must
    // recover without reconfiguration or retaining an unbounded working set.
    await([&] { return c.stats().streamed==2; },[&] { f.b.feed(c);c.lookup(f.b.request); });
    f.b.feed(c);
    const auto second=c.lookup(f.b.request);
    check(second && second->blocks[0]==0x52 && first.expired() && c.stats().evict==1 &&
          c.stats().cachebytes==payload,"unused prior-scene image blocked bounded cache recovery");
}
void corrupt(const Path &root) {
    Fixture f(root);Consumer c(locate);
    save(f.ru/(f.ka+".dds"),Bytes{1,2,3});
    c.configure(f.hd.string(),f.ru.string(),f.fix.string());
    check(c.stats().bad_dds==0,"malformed unused replacement was eagerly parsed");
    f.a.feed(c);check(!c.lookup(f.a.request) && c.stats().bad_dds==1,"corrupt locale fell through to untranslated art");
    check(!c.lookup(f.a.request) && c.stats().bad_dds==1,"corrupt DDS was reread without reconfigure");
    save(f.ru/(f.ka+".dds"),dds(0x32));
    check(!c.lookup(f.a.request),"file mutation bypassed configured negative-cache lifetime");
    c.configure(f.hd.string(),f.ru.string(),f.fix.string());verify(c,f.a,0x32,OverrideLayer::localization);
    save(f.fix/(f.ka+".dds"),Bytes{});
    c.configure(f.hd.string(),"",f.fix.string());f.a.feed(c);
    check(!c.lookup(f.a.request) && c.stats().bad_dds==1,"corrupt native correction silently used lower layer");
    c.configure(f.hd.string());verify(c,f.a,0x11,OverrideLayer::user_hd);
}
void pressure(const Path &root) {
    Fixture f(root);Consumer c(locate,16);
    c.configure(f.hd.string(),f.ru.string(),f.fix.string());
    f.c.feed(c);auto pinned=c.lookup(f.c.request);
    check(pinned && c.stats().cachebytes==16,"first compressed image not retained");
    f.a.feed(c);check(!c.lookup(f.a.request),"pinned cache exceeded budget");
    check(c.stats().bad_dds==0 && c.stats().cache_pressure==1 && c.stats().load==1 && c.stats().evict==0,
          "temporary pressure was counted as corrupt data or evicted pinned image");
    // While blocked, metadata alone must reject without reopening/decoding.
    std::filesystem::remove(f.ru/(f.ka+".dds"));
    check(!c.lookup(f.a.request) && c.stats().bad_dds==0 && c.stats().cache_pressure==2,
          "same pin pressure retried file I/O or invalidated the selected layer");
    save(f.ru/(f.ka+".dds"),dds(0x31));pinned.reset();
    auto recovered=c.lookup(f.a.request);
    check(recovered && recovered->blocks[0]==0x31 && recovered->source.layer==OverrideLayer::localization,
          "valid localized texture stayed blacklisted after pins released");
    check(c.stats().cachebytes==16 && c.stats().evict==1 && c.stats().load==2 && c.stats().bad_dds==0,
          "pressure recovery broke LRU accounting");
    recovered.reset();verify(c,f.c,0x13,OverrideLayer::user_hd);
    check(c.stats().evict==2 && c.stats().load==3,"evicted image did not reload on demand");
    // Impossible admission must not evict anything before detecting live pins.
    Consumer d(locate,32);d.configure(f.hd.string());
    f.a.feed(d);auto held=d.lookup(f.a.request);f.b.feed(d);check(bool(d.lookup(f.b.request)),"second cache slot did not load");
    save(f.hd/(f.kc+".dds"),dds(0x13,8)); // 64 bytes exceeds this fixed budget
    f.c.feed(d);check(!d.lookup(f.c.request),"over-budget DDS admitted");
    check(d.stats().over_budget==1 && d.stats().bad_dds==0 && d.stats().evict==0 && d.stats().cachebytes==32,
          "over-budget DDS counted as corrupt or disturbed resident images");
    check(!d.lookup(f.c.request) && d.stats().over_budget==1,"fixed over-budget failure was repeatedly parsed");

    // Some images are reclaimable, but reclaiming them cannot admit this image
    // while one owner stays pinned. Do not evict them before checking feasibility.
    Consumer e(locate,64);e.configure(f.hd.string());
    f.a.feed(e);auto held_a=e.lookup(f.a.request);
    f.b.feed(e);check(bool(e.lookup(f.b.request)),"reclaimable cache slot did not load");
    f.c.feed(e);check(!e.lookup(f.c.request),"partly pinned cache exceeded budget");
    check(e.stats().cache_pressure==1 && e.stats().bad_dds==0 &&
          e.stats().evict==0 && e.stats().cachebytes==32,
          "impossible admission evicted a usable image before observing pins");
    held_a.reset();
    check(bool(e.lookup(f.c.request)) && e.stats().evict==2 && e.stats().cachebytes==64,
          "release did not reclaim exactly the old payloads and admit waiting image");
}
void palette(const Path &root) {
    const auto hd=root/"hd",ru=root/"ru",fix=root/"fixes";
    save(hd/"1-00000000.dds",dds(0));
    Consumer c(locate);c.configure(hd.string());
    // Linear fixture layout, with complete T8 blocks and a 256-entry CT32
    // palette. Production upload, CLUT lifetime and key logic remain under test.
    Bytes indices(256),colors(1024);
    for (unsigned i=0;i<indices.size();++i) indices[i]=std::uint8_t(i);
    const std::uint32_t source[11]={256,1,0x13,0,0,16,0,256,0,0,8};
    const std::uint32_t pal_upload[11]={512,1,0,0,0,16,0,256,0,0,32};
    const std::uint32_t pal_load[10]={0,1,512,0,0,0,1,0,0,0};
    const Request request{256u|(1ull<<14)|(0x13ull<<20)|(4ull<<26)|(4ull<<30),0,0,1,false};
    const auto set_palette=[&](unsigned seed) {
        for (unsigned i=0;i<256;++i) put(colors,i*4,0x80000000u|((i+seed)&0xffffffu));
        c.upload(pal_upload,colors);c.palette_load(pal_load);
    };
    c.upload(source,indices);set_palette(17);
    std::string ka,kb;c.lookup(request,&ka);
    set_palette(81);c.lookup(request,&kb);
    check(!ka.empty() && !kb.empty() && ka!=kb,"historical CLUT was missing from content identity");
    std::filesystem::remove(hd/"1-00000000.dds");
    save(hd/(ka+".dds"),dds(0x11,16));save(hd/(kb+".dds"),dds(0x12,16));
    save(fix/(ka+".dds"),dds(0x21,16));save(ru/(kb+".dds"),dds(0x31,16));
    c.configure(hd.string(),ru.string(),fix.string());c.upload(source,indices);
    set_palette(17);auto first=c.lookup(request);
    check(first && first->key==ka && first->source.layer==OverrideLayer::native_fix,
          "T8 source selected override with wrong palette identity");
    set_palette(81);auto second=c.lookup(request);
    check(second && second->key==kb && second->source.layer==OverrideLayer::localization,
          "palette change reused stale replacement or lost locale precedence");
    c.invalidate(std::uint64_t(512)*64*4,(std::uint64_t(512)*64+256)*4);
    check(c.lookup(request)==second,"VRAM overwrite invalidated already loaded historical CLUT");
    c.palette_load(pal_load);
    std::string unknown="stale-key";
    check(!c.lookup(request,&unknown) && unknown.empty(),"unknown palette bytes admitted stale HD artwork");
    check(first->key==ka && first->blocks[0]==0x21,"later CLUT choice mutated retained image");
}
void validation(const Path &root) {
    Fixture f(root);Consumer c(locate);
    auto fail=[&](const std::string &hd,const std::string &ru,const std::string &fix){
        c.configure(f.hd.string());bool rejected=false;
        try { c.configure(hd,ru,fix); } catch (const std::exception &) { rejected=true; }
        check(rejected && !c.enabled() && !c.indexed(),"invalid configure left partial resolver active");
    };
    fail(f.hd.string(),"","relative/fixes");
    fail(f.hd.string(),(root/"missing").string(),f.fix.string());
    const auto empty=root/"empty";std::filesystem::create_directories(empty);
    fail(f.hd.string(),"",empty.string());
    save(f.fix/"duplicate"/(f.ka+".DDS"),dds(0x22));
    fail(f.hd.string(),f.ru.string(),f.fix.string());
    std::filesystem::remove_all(f.fix/"duplicate");
    std::error_code ec;std::filesystem::create_directory_symlink(f.fix,root/"linked",ec);
    if (!ec) fail(f.hd.string(),"",(root/"linked").string());
    save(f.fix/"asset-provenance.json",Bytes{'{','}'});
    c.configure(f.hd.string(),f.ru.string(),f.fix.string());check(c.indexed()==3,"provenance JSON became a texture key");
    // Same exact key changes selection only through configure, keeping old image owners valid.
    f.a.feed(c);auto old=c.lookup(f.a.request);const auto generation=c.generation();
    c.configure(f.hd.string());check(c.generation()!=generation,"layer switch failed to advance renderer generation");
    check(old && old->blocks[0]==0x31 && old->source.layer==OverrideLayer::localization,"reconfigure mutated retained image");
    check(!c.lookup(f.a.request),"reconfigure retained source/VRAM validity");
    verify(c,f.a,0x11,OverrideLayer::user_hd);
    check(old->blocks[0]==0x31,"new layer aliased retained image data");
}
void descriptors(const Path &root) {
    Fixture f(root);Consumer c(locate);
    c.configure(f.hd.string());f.a.feed(c);
    const auto base=f.a.request;
    std::vector<Request> variants{base};
    for (const unsigned bit:{0u,14u,20u,26u,30u,34u,51u,56u,63u}) {
        auto r=base;r.tex0^=1ull<<bit;variants.push_back(r);
    }
    for (const unsigned bit:{0u,15u,32u,63u}) {
        auto r=base;r.texa^=1ull<<bit;variants.push_back(r);
    }
    for (const auto clamp:{2ull|(1ull<<4)|(3ull<<14),
                          (2ull<<2)|(1ull<<24)|(3ull<<34),
                          2ull|(3ull<<14)|(2ull<<2)|(3ull<<34)}) {
        auto r=base;r.clamp=clamp;variants.push_back(r);
    }
    auto r=base;r.slot=0xffffffffu;variants.push_back(r);
    r=base;r.mipmapped=true;variants.push_back(r);
    // Compare a cache containing every descriptor against independently cold
    // consumers. Changes to layout, region and refusal fields cannot alias.
    std::vector<std::string> expected;
    for (const auto &request:variants) {
        Consumer oracle(locate);oracle.configure(f.hd.string());f.a.feed(oracle);
        std::string key;oracle.lookup(request,&key);expected.push_back(key);
    }
    for (unsigned pass=0;pass<3;++pass) {
        for (std::size_t i=variants.size();i>0;--i) {
            std::string key;c.lookup(variants[i-1],&key);
            check(key==expected[i-1],"memo descriptor aliased a different layout/region/request");
        }
    }
    // A full bounded memo must retain its current entries. Unsupported mip
    // requests are observable without reading any texture or palette bytes.
    c.configure(f.hd.string());r=base;r.mipmapped=true;
    for (unsigned i=0;i<2048;++i) { r.slot=i;c.lookup(r); }
    check(c.stats().unsupported==2048,"distinct descriptors shared a refusal memo");
    for (unsigned i=0;i<2048;++i) { r.slot=i;c.lookup(r); }
    check(c.stats().unsupported==2048,"full memo discarded existing hot requests");
    r.slot=2048;c.lookup(r);r.slot=0;c.lookup(r);
    check(c.stats().unsupported==2050,"new descriptor failed to retire bounded memo entries");
    f.a.feed(c);r.slot=0;c.lookup(r);
    check(c.stats().unsupported==2051,"source revision failed to retire a cached refusal");
}
void compatibility_filter(const Path &root) {
    Fixture f(root);
    const auto pack=root/"unrelated-pack";
    // The fixture is CT32, TW=2, TH=2. Each admitted filename differs in
    // exactly one component; independent PSM/TW/TH sets would all match.
    save(pack/"replacements"/"1-2-00000893.dds",dds(0)); // T8
    save(pack/"replacements"/"1-000008c0.dds",dds(0));   // TW=3
    save(pack/"replacements"/"1-00000c80.dds",dds(0));   // TH=3
    std::size_t reads=0;
    Consumer c([&](auto p,auto bp,auto bw,auto x,auto y) { ++reads;return locate(p,bp,bw,x,y); });
    c.enable_original_tracking(true);
    c.configure(pack.string());
    check(c.indexed()==3,"unrelated external pack filenames were not indexed");
    for (const auto *s:{&f.a,&f.b}) {
        s->feed(c);reads=0;
        const auto image=c.lookup(s->request);
        std::printf("HD_COMPATIBILITY_FILTER normal_locator_reads=%zu\n",reads);
        check(!image && !reads,"ordinary impossible lookup still read GS content");
        std::string key="previous-key";
        check(!c.lookup(s->request,&key) && reads==16 && key==(s==&f.a?f.ka:f.kb),
              "diagnostic lookup skipped or reused an incomplete/stale content key");
    }
    check(c.stats().lookup==4 && !c.stats().hit && !c.stats().dds_read_bytes,
          "impossible keys changed lookup accounting or opened DDS payloads");
    reads=0;SnapshotStatus status;
    const auto original=c.snapshot(f.b.request,&status);
    check(original && status==SnapshotStatus::ready && reads==16 &&
          original->source.layer==OverrideLayer::none && original->pixels.front()==0x5c5b5a59u,
          "filename miss did not leave the original native snapshot available");

    // Refresh the index without changing the valid GS shadow. Old TCC and a
    // case-insensitive extension must not mask a real filename candidate.
    const auto old_name=f.kb.substr(0,f.kb.size()-8)+"00004880.DDS";
    const auto matching_pack=root/"matching-pack";
    save(matching_pack/"replacements"/old_name,dds(0x71));
    c.configure(matching_pack.string());reads=0;
    const auto exact=c.lookup(f.b.request);
    check(exact && exact->key==f.kb && exact->blocks[0]==0x71 && reads==16,
          "matching normalized filename no longer selected its exact DDS");
    c.configure(pack.string());reads=0;
    check(!c.lookup(f.b.request) && !reads,"reconfigure retained an obsolete candidate signature");
}
void dds_stream(const Path &root) {
    Fixture f(root);Consumer c(locate);
    const auto path=f.hd/(f.ka+".dds");
    const auto file_image=[&](const Bytes &bytes) {
        save(path,bytes); c.configure(f.hd.string()); f.a.feed(c);
        return c.lookup(f.a.request);
    };
    for (const bool dx10:{false,true}) for (const unsigned format:{1u,2u,3u}) {
        for (const auto dims:{std::array<unsigned,3>{1,1,1},
                             std::array<unsigned,3>{7,5,0},
                             std::array<unsigned,3>{7,5,3},
                             std::array<unsigned,3>{31,17,5}}) {
            const auto bytes=dds_levels(dims[0],dims[1],format,dims[2],dx10);
            const auto oracle=parse_dds(bytes);const auto actual=file_image(bytes);
            check(actual && actual->width==dims[0] && actual->height==dims[1] && actual->format==format,
                  "streamed DDS changed base-level shape/format");
            const auto words=((dims[0]+3)/4)*((dims[1]+3)/4)*(format==1?2u:4u);
            check(actual->blocks.size()==words && actual->blocks==oracle.blocks,
                  "streamed DDS did not preserve exactly the parsed base level");
            for (std::size_t i=0;i<words;++i)
                check(actual->blocks[i]==0x12340000u+i,"streamed DDS read the wrong payload offset/mip");
            check(actual->key==f.ka && actual->source.path==path && c.stats().load==1 && !c.stats().bad_dds,
                  "streamed DDS lost exact key/provenance or successful cache admission");
            // Legacy DDS writers may omit these advisory header/caps hints.
            // The actual pixel format, mip count and complete payload still
            // identify one exact base level for both memory and file intake.
            for (const auto hint:{std::array<unsigned,2>{8,0x1}, {8,0x1000}, {8,0x20000},
                                  {108,0x1000}, {108,0x8}, {108,0x400000}, {108,0x401008}}) {
                auto omitted=bytes;
                const auto flags=hint[0]==8 ? 0x81007u|(dims[2]?0x20000u:0u) : dims[2]>1?0x401008u:0x1000u;
                put(omitted,hint[0],flags&~hint[1]);
                const auto memory=parse_dds(omitted);
                const auto file=file_image(omitted);
                check(memory.blocks==oracle.blocks && file && file->blocks==oracle.blocks &&
                      file->width==oracle.width && file->height==oracle.height && file->format==oracle.format,
                      "advisory DDS flags rejected or changed an otherwise exact payload");
            }
            auto omitted=bytes;
            put(omitted,8,0x80006);put(omitted,108,0);
            const auto file=file_image(omitted);
            check(parse_dds(omitted).blocks==oracle.blocks && file && file->blocks==oracle.blocks,
                  "combined omitted DDS hints changed base-level admission");
        }
    }
    const auto rejected=[&](const Bytes &bytes) {
        bool memory_refused=false;
        try { (void)parse_dds(bytes); } catch (const std::exception &) { memory_refused=true; }
        check(memory_refused,"malformed fixture was accepted by memory parser");
        check(!file_image(bytes) && c.stats().bad_dds==1 && c.stats().cachebytes==0 && c.stats().load==0,
              "malformed/truncated streamed DDS published an image");
    };
    rejected({}); rejected(Bytes(127));
    for (const bool dx10:{false,true}) {
        const auto valid=dds_levels(7,5,3,3,dx10);
        for (const auto length:{std::size_t(128),dx10?std::size_t(147):std::size_t(129),
                               valid.size()-1}) {
            auto bad=valid;bad.resize(length);rejected(bad);
        }
        auto bad=valid;bad.push_back(0);rejected(bad);
        bad=valid;put(bad,20,0xffffffffu);rejected(bad);
        bad=valid;put(bad,28,31);rejected(bad);
        bad=valid;put(bad,28,0);rejected(bad);
        bad=valid;put(bad,8,0x8a1007);put(bad,24,1);rejected(bad); // explicit volume, even one slice
        bad=valid;put(bad,16,0xffffffffu);rejected(bad);
        bad=valid;put(bad,112,0x200);rejected(bad);
        if (dx10) {
            bad=valid;put(bad,128,78);rejected(bad); // explicit sRGB
            bad=valid;put(bad,140,2);rejected(bad);  // array
            bad=valid;put(bad,144,2);rejected(bad);  // premultiplied
        }
    }
    // Intake checks the selected path at lookup time, not stale configure-time
    // metadata. Sparse oversize files must fail before any payload allocation.
    save(path,dds(0x11));c.configure(f.hd.string());f.a.feed(c);
    std::filesystem::resize_file(path,(128u<<20)+1u);
    check(!c.lookup(f.a.request) && c.stats().bad_dds==1,"unbounded DDS intake accepted an oversize file");
    save(path,dds(0x11));c.configure(f.hd.string());f.a.feed(c);
    std::filesystem::remove(path);
    check(!c.lookup(f.a.request) && c.stats().bad_dds==1,"missing configured DDS published an image");
}
void intake(const Path &root) {
    Fixture f(root);Consumer c(locate);
    const auto target=f.ru/(f.ka+".dds");
    for (const bool dx10:{false,true}) for (unsigned format:{1u,2u,3u}) {
        const auto bytes=mip_dds(17,9,format,dx10);const auto oracle=parse_dds(bytes);
        save(target,bytes);c.configure(f.hd.string(),f.ru.string());f.a.feed(c);
        const auto image=c.lookup(f.a.request);
        check(image && image->width==17 && image->height==9 && image->format==format && image->blocks==oracle.blocks,
              "file/base-only DDS reader changed retained compressed bytes");
        check(image->source.layer==OverrideLayer::localization && c.stats().dds_read_bytes==(dx10?148:128)+image->blocks.size()*4,
              "DDS intake read discarded mip payloads or lost selected layer");
        const auto reads=c.stats().dds_read_bytes;
        check(c.lookup(f.a.request)==image && c.stats().dds_read_bytes==reads,"resident image repeated DDS intake");
    }
    const auto large=mip_dds(1024,1024);constexpr std::size_t base=1024u*1024u;
    save(target,large);c.configure(f.hd.string(),f.ru.string());f.a.feed(c);
    std::shared_ptr<const Image> image;
    {
        intake_probe::Scope measure(base);image=c.lookup(f.a.request);
        check(image && intake_probe::largest==base && intake_probe::payload_allocations==1,
              "DDS intake allocated a second full file/base payload");
    }
    check(image->blocks==parse_dds(large).blocks && c.stats().dds_read_bytes==128+base,
          "large mipmapped replacement changed compressed base or read its tail");
    std::printf("DDS_INTAKE file_bytes=%zu retained_bytes=%zu consumed_bytes=%llu largest_allocation=%zu payload_allocations=%zu CPU_ONLY\n",
                large.size(),base,(unsigned long long)c.stats().dds_read_bytes,intake_probe::largest,intake_probe::payload_allocations);
    image.reset();
    Consumer small(locate,base-1);small.configure(f.hd.string(),f.ru.string());f.a.feed(small);
    {
        intake_probe::Scope measure(base);
        check(!small.lookup(f.a.request) && intake_probe::largest<base && intake_probe::payload_allocations==0,
              "fixed-budget refusal allocated a discarded DDS payload");
    }
    check(small.stats().over_budget==1 && small.stats().bad_dds==0 && small.stats().dds_read_bytes==128,
          "budget refusal read payload or classified valid DDS as corrupt");
    check(!small.lookup(f.a.request) && small.stats().dds_read_bytes==128,"fixed-budget refusal repeated file intake");
    Consumer pinned(locate,base);pinned.configure(f.hd.string(),f.ru.string());f.b.feed(pinned);
    auto owner=pinned.lookup(f.b.request);check(bool(owner),"pin fixture did not load");
    const auto resident_reads=pinned.stats().dds_read_bytes;f.a.feed(pinned);
    {
        intake_probe::Scope measure(base);
        check(!pinned.lookup(f.a.request) && intake_probe::largest<base && intake_probe::payload_allocations==0,
              "pin-pressure refusal allocated a discarded DDS payload");
    }
    check(pinned.stats().dds_read_bytes==resident_reads+128 && pinned.stats().cache_pressure==1 && pinned.stats().evict==0,
          "pin refusal consumed payload or evicted an existing owner");
    check(!pinned.lookup(f.a.request) && pinned.stats().dds_read_bytes==resident_reads+128,
          "same pin pressure repeated header intake");
    owner.reset();check(bool(pinned.lookup(f.a.request)) && pinned.stats().evict==1 && pinned.stats().load==2,
                        "header-only refusal failed to recover after pin release");
    check(pinned.stats().dds_read_bytes==resident_reads+256+base,"pin recovery did not reread and validate the selected file");

    // The same validator must reject malformed complete extents before a budget
    // decision, even when only the header is read and the base exceeds budget.
    auto truncated=large;truncated.pop_back();
    auto trailing=large;trailing.push_back(0);
    auto no_count=large;put(no_count,28,0);
    auto bad_count=large;put(bad_count,28,12);
    auto bad_linear=large;put(bad_linear,20,1);
    auto bad_color=mip_dds(17,9,3,true);put(bad_color,128,78);
    auto bad_array=mip_dds(17,9,3,true);put(bad_array,140,2);
    auto short_dx10=mip_dds(17,9,3,true);short_dx10.resize(140);
    for (const auto &bytes:{Bytes{1,2,3},truncated,trailing,no_count,bad_count,bad_linear,bad_color,bad_array,short_dx10}) {
        bool rejected=false;try { (void)parse_dds(bytes); } catch (const std::exception &) { rejected=true; }
        check(rejected,"pure DDS parser accepted malformed fixture");
        save(target,bytes);small.configure(f.hd.string(),f.ru.string());f.a.feed(small);
        check(!small.lookup(f.a.request) && small.stats().bad_dds==1 && small.stats().over_budget==0 && !small.stats().load,
              "header-only file path accepted malformed DDS, downgraded layer or poisoned budget state");
    }
    save(target,large);std::filesystem::resize_file(target,(128u<<20)+1u);
    small.configure(f.hd.string(),f.ru.string());f.a.feed(small);
    check(!small.lookup(f.a.request) && small.stats().bad_dds==1 && !small.stats().dds_read_bytes,
          "oversized file bypassed bounded intake before read");

    // Mutate after header validation, at the actual base vector allocation.
    // A short base, a missing mip tail and an appended byte all fail without
    // discarding a resident image, and preserve localized-layer fallback rules.
    // The cache fits exactly the candidate: its unpinned 16-byte resident is a
    // required eviction on success, not an image protected by unused capacity.
    Consumer mutation(locate,base);
    for (const auto extent:{std::uintmax_t(128+base/2),std::uintmax_t(128+base),std::uintmax_t(large.size()+1)}) {
        save(target,large);mutation.configure(f.hd.string(),f.ru.string());f.b.feed(mutation);
        const std::weak_ptr<const Image> resident=mutation.lookup(f.b.request);
        check(!resident.expired() && resident.use_count()==1 && mutation.stats().cachebytes==16,
              "mutation fixture must retain an unpinned eviction candidate");f.a.feed(mutation);
        {
            intake_probe::Scope measure(base);intake_probe::resize_path=&target;intake_probe::resize_to=extent;
            check(!mutation.lookup(f.a.request) && intake_probe::mutated,"DDS mutation was not rejected at the real allocation boundary");
        }
        check(!resident.expired() && resident.use_count()==1 && mutation.stats().bad_dds==1 &&
              mutation.stats().load==1 && mutation.stats().cachebytes==16 && mutation.stats().evict==0,
              "failed mutable-file intake changed cache ownership/accounting");
        f.b.feed(mutation);const auto reads=mutation.stats().dds_read_bytes;
        check(mutation.lookup(f.b.request)==resident.lock() && mutation.stats().load==1 &&
              mutation.stats().dds_read_bytes==reads,"failed intake lost the resident image or reloaded it from disk");
    }
    // Control: the same cache and intact candidate really do require eviction.
    save(target,large);mutation.configure(f.hd.string(),f.ru.string());f.b.feed(mutation);
    const std::weak_ptr<const Image> resident=mutation.lookup(f.b.request);f.a.feed(mutation);
    check(!resident.expired() && resident.use_count()==1,"successful-admission fixture retained a pin");
    check(bool(mutation.lookup(f.a.request)) && resident.expired() && mutation.stats().evict==1 &&
          mutation.stats().load==2 && mutation.stats().cachebytes==base && !mutation.stats().bad_dds,
          "intact candidate did not evict the same unpinned resident at the exact budget");
    save(target,large);c.configure(f.hd.string(),f.ru.string());f.a.feed(c);
    {
        intake_probe::Scope measure(base);intake_probe::fail_payload=true;
        check(!c.lookup(f.a.request) && c.stats().cache_pressure==1 && !c.stats().bad_dds && !c.stats().cachebytes,
              "payload allocation failure poisoned DDS classification or accounting");
    }
    check(bool(c.lookup(f.a.request)) && c.stats().load==1,"transient payload allocation failure permanently blacklisted DDS");
}
void allocation(const Path &root) {
    Fixture f(root);save(f.ru/(f.kc+".dds"),dds(0x33,8));
    const auto prepare=[&](Consumer &consumer,bool populated) {
        std::array<std::weak_ptr<const Image>,2> owners;
        consumer.configure(f.hd.string(),f.ru.string(),f.fix.string());
        if (populated) {
            f.a.feed(consumer);owners[0]=consumer.lookup(f.a.request);
            f.b.feed(consumer);owners[1]=consumer.lookup(f.b.request);
            check(!owners[0].expired() && !owners[1].expired(),"allocation fixture failed to retain reclaimable images");
        }
        f.c.feed(consumer);return owners;
    };
    for (const bool populated:{false,true}) {
        std::size_t allocations=0;
        {
            Consumer consumer(locate,64);prepare(consumer,populated);
            std::shared_ptr<const Image> image;
            {
                cache_probe::Scope observe(consumer.stats(),0);image=consumer.lookup(f.c.request);
                allocations=cache_probe::calls;
            }
            check(image && image->blocks[0]==0x33 && consumer.stats().cachebytes==64 && allocations>0,
                  "successful cache admission probe did not exercise actual allocations");
        }
        // Exercise every allocation, including the actual unordered_map node,
        // key and first bucket array. No STL-private node size/order is assumed.
        for (std::size_t failure=1;failure<=allocations;++failure) {
            Consumer consumer(locate,64);const auto owners=prepare(consumer,populated);
            const auto before=consumer.stats();
            std::shared_ptr<const Image> image;bool escaped=false,injected=false;
            {
                cache_probe::Scope inject(consumer.stats(),failure);
                try { image=consumer.lookup(f.c.request); } catch (const std::bad_alloc &) { escaped=true; }
                injected=cache_probe::failed;
            }
            if (escaped || image || consumer.stats().bad_dds!=before.bad_dds || consumer.stats().cachebytes!=before.cachebytes)
                std::fprintf(stderr,"DDS_CACHE_ALLOCATION populated=%u failure=%zu bytes=%zu escaped=%u cachebytes=%zu before=%zu bad_dds=%llu\n",
                             unsigned(populated),failure,cache_probe::failed_size,unsigned(escaped),consumer.stats().cachebytes,before.cachebytes,
                             (unsigned long long)consumer.stats().bad_dds);
            check(injected && !escaped && !image,"cache admission allocation failure escaped or published an image");
            check(consumer.stats().cachebytes==before.cachebytes && consumer.stats().load==before.load &&
                  consumer.stats().evict==before.evict && consumer.stats().bad_dds==before.bad_dds &&
                  consumer.stats().over_budget==before.over_budget && consumer.stats().cache_pressure==before.cache_pressure+1 &&
                  consumer.stats().reject==before.reject+1,
                  "failed cache metadata/payload allocation changed resident accounting or error classification");
            if (failure==1) check(consumer.stats().dds_read_bytes==before.dds_read_bytes,
                                  "cache metadata admission happened after file intake");
            if (populated) check(!owners[0].expired() && !owners[1].expired(),
                                 "failed cache allocation partially evicted reclaimable resident images");
            image=consumer.lookup(f.c.request);
            check(image && image->blocks[0]==0x33 && image->source.layer==OverrideLayer::localization &&
                  consumer.stats().cachebytes==64 && consumer.stats().load==before.load+1 &&
                  consumer.stats().evict==before.evict+(populated?2:0),
                  "failed cache admission left a permanent null entry or broke retry/budget accounting");
            if (populated) check(owners[0].expired() && owners[1].expired(),
                                 "successful retry did not reclaim exactly the former residents");
        }
        std::printf("DDS_CACHE_ALLOCATION populated=%u failures=%zu retries=%zu partial_evictions=0 CPU_ONLY\n",
                    unsigned(populated),allocations,allocations);
    }
}
}
int main(int argc,char **argv) {
    try {
        check(argc==3,"test case and isolated fixture root required");
        const std::string mode=argv[1];const Path root=argv[2];
        if (mode=="precedence") precedence(root);
        else if (mode=="localization-startup") localization_startup(root);
        else if (mode=="localization-aliases") localization_aliases(root);
        else if (mode=="payload-layers") payload_layers(root,false);
        else if (mode=="payload-background") payload_layers(root,true);
        else if (mode=="payload-eviction") payload_eviction(root);
        else if (mode=="background") background(root);
        else if (mode=="background-pressure") background_pressure(root);
        else if (mode=="corrupt") corrupt(root);
        else if (mode=="pressure") pressure(root);
        else if (mode=="palette") palette(root);
        else if (mode=="validation") validation(root);
        else if (mode=="descriptors") descriptors(root);
        else if (mode=="compatibility-filter") compatibility_filter(root);
        else if (mode=="dds-stream") dds_stream(root);
        else if (mode=="intake") intake(root);
        else if (mode=="allocation") allocation(root);
        else throw std::runtime_error("unknown test case");
        std::printf("TEXTURE_OVERRIDES PASS case=%s checks=%u real_gpu=NOT_RUN real_assets=NOT_RUN\n",mode.c_str(),checks);
        return 0;
    } catch (const std::exception &e) { std::fprintf(stderr,"TEXTURE_OVERRIDES FAIL: %s\n",e.what());return 1; }
}
