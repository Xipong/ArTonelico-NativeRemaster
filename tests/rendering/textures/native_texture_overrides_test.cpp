// Production resolver, DDS parser and immutable source ownership tests.
// Synthetic pixels and palettes exercise public Consumer operations.
#include "at1_hd_textures.hpp"
#include "at1_sha256.hpp"
#include "native_image_binding.hpp"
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

// Observe allocations at the public lookup boundary. Neither object sizes
// nor allocation order are part of the asserted result.
namespace intake_probe {
bool active=false;
std::size_t largest=0;
void observe(std::size_t size) { if (active) largest=std::max(largest,size); }
struct Scope {
    explicit Scope(std::size_t) { largest=0;active=true; }
    ~Scope() { active=false; }
};
}
namespace cache_probe {
bool active=false, failed=false;
std::size_t calls=0, fail_at=0;
void observe(std::size_t) {
    if (active && ++calls==fail_at) { failed=true;throw std::bad_alloc{}; }
}
struct Scope {
    explicit Scope(std::size_t failure) { calls=0;fail_at=failure;failed=false;active=true; }
    ~Scope() { active=false; }
};
}
void *operator new(std::size_t size) {
    cache_probe::observe(size);
    intake_probe::observe(size);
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
std::uint32_t u32(const Bytes &bytes,std::size_t at) {
    std::uint32_t value=0;
    for (unsigned i=0;i<4;++i) value|=std::uint32_t(bytes[at+i])<<(8*i);
    return value;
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
namespace owned=ps2::renderer::gpu::hw::native_image;
struct Source {
    Bytes bytes=Bytes(64);
    Request request{256u|(1ull<<14)|(2ull<<26)|(2ull<<30),0,0,false};
    owned::Texture texture;
    explicit Source(unsigned seed) {
        for (unsigned i=0;i<bytes.size();++i) bytes[i]=std::uint8_t(i+seed);
        owned::Registry owner;
        texture.images[0]=owner.upload({seed+1,0,0},{4,4,0},bytes);
        texture.width=texture.height=4;
    }
    std::string key(Consumer &consumer) const {
        std::string result;consumer.lookup_native(request,texture,&result);
        check(!result.empty(),"owned fixture did not produce a content key");
        return result;
    }
};
struct Fixture {
    Path hd,ru,fix;
    Source a{17},b{89},c{134};
    std::string ka,kb,kc;
    explicit Fixture(const Path &root):hd(root/"hd"),ru(root/"ru"),fix(root/"fixes") {
        save(hd/"1-00000000.dds",dds(0));
        Consumer reader;reader.configure(hd.string());
        ka=a.key(reader);kb=b.key(reader);kc=c.key(reader);
        check(ka!=kb && kb!=kc && ka!=kc,"source fixture content keys collided");
        std::filesystem::remove(hd/"1-00000000.dds");
        save(hd/(ka+".dds"),dds(0x11));save(hd/(kb+".dds"),dds(0x12));save(hd/(kc+".dds"),dds(0x13));
        save(fix/(ka+".dds"),dds(0x21));save(fix/(kb+".dds"),dds(0x22));
        save(ru/(ka+".dds"),dds(0x31));
    }
};
bool equivalent(const std::shared_ptr<const Image> &left,const std::shared_ptr<const Image> &right) {
    if (!left || !right) return bool(left)==bool(right);
    return left->blocks==right->blocks && left->width==right->width && left->height==right->height &&
        left->format==right->format && left->key==right->key && left->source.key==right->source.key &&
        left->source.path==right->source.path && left->source.layer==right->source.layer &&
        left->art_profile==right->art_profile;
}
void bounded(const Consumer &consumer,std::size_t budget) {
    check(consumer.stats().cachebytes<=budget,"replacement payload exceeded the configured byte budget");
}
std::shared_ptr<const Image> selected(Consumer &consumer,const Source &source) {
    return consumer.lookup_native(source.request,source.texture);
}
std::shared_ptr<const Image> await_image(Consumer &consumer,const Source &source) {
    using namespace std::chrono_literals;
    const auto deadline=std::chrono::steady_clock::now()+3s;
    do {
        consumer.publish_ready();
        if (auto image=selected(consumer,source)) return image;
        std::this_thread::sleep_for(1ms);
    } while (std::chrono::steady_clock::now()<deadline);
    throw std::runtime_error("background replacement did not become available");
}
void verify(Consumer &c,const Source &s,std::uint32_t value,OverrideLayer layer) {
    const auto im=c.lookup_native(s.request,s.texture);
    check(im && im->blocks[0]==value && im->source.layer==layer,"wrong override layer/payload");
    const auto *source=c.override_source(im->key);
    check(source && source->layer==layer && source->path==im->source.path,"resolved source lost at lookup");
}
void precedence(const Path &root) {
    Fixture f(root);Consumer c;
    for (unsigned bits=0;bits<8;++bits) {
        const auto hd=(bits&1)?f.hd.string():"",fix=(bits&2)?f.fix.string():"",ru=(bits&4)?f.ru.string():"";
        c.configure(hd,ru,fix);

        if (bits) verify(c,f.a,(bits&4)?0x31:(bits&2)?0x21:0x11,
                         (bits&4)?OverrideLayer::localization:(bits&2)?OverrideLayer::native_fix:OverrideLayer::user_hd);
        else {
            std::string stale="previous-key";
            check(!c.lookup_native(f.a.request,f.a.texture,&stale) && !c.enabled() && stale.empty(),"disabled lookup retained replacement/key");
        }
    }
    c.configure(f.hd.string(),f.ru.string(),f.fix.string());
    check(c.indexed()==3,"overlapping keys were counted multiple times");
    verify(c,f.b,0x22,OverrideLayer::native_fix);
    verify(c,f.c,0x13,OverrideLayer::user_hd);
    Source unknown(255);
    std::string key;check(!c.lookup_native(unknown.request,unknown.texture,&key) && !c.override_source(key),"unmapped source received guessed override");
    // The familiar PCSX2 pack parent remains an accepted user-HD root.
    const auto pack=root/"pack";save(pack/"replacements"/(f.ka+".dds"),dds(0x41));
    c.configure(pack.string());verify(c,f.a,0x41,OverrideLayer::user_hd);
}
void source_publications(const Path &root) {
    Fixture fixture(root);
    const auto source_key="asset-"+std::string(64,'a');
    const auto asset_only=root/"source-only";
    save(asset_only/(source_key+".dds"),dds(0x71));
    auto catalog=std::make_shared<at1::resources::SourceCatalog>();
    Bytes tim2(64);
    put(tim2,0,0x324d4954);put(tim2,4,0x00010004);
    put(tim2,16,112);put(tim2,24,64);put(tim2,28,48);
    put(tim2,32,0x03000100);put(tim2,36,0x00040004);
    put(tim2,40,std::uint32_t(fixture.a.request.tex0));
    put(tim2,44,std::uint32_t(fixture.a.request.tex0>>32));
    tim2.insert(tim2.end(),fixture.a.bytes.begin(),fixture.a.bytes.end());
    auto &asset=catalog->assets.emplace_back();
    asset.asset_id="at1:"+std::string(64,'a');asset.tim2=std::move(tim2);
    Consumer consumer;consumer.configure(asset_only.string());
    const auto texture=std::make_shared<const owned::Texture>(fixture.a.texture);
    // The production World admission order: observe the package, reject an
    // impossible shape, then resolve only a material with a possible override.
    const auto select=[&](const Request &request) {
        consumer.refresh_sources();
        return consumer.may_replace(request.tex0) ? consumer.lookup_native(request,texture) : nullptr;
    };
    at1::resources::source_catalog.publish(catalog);
    const auto first=select(fixture.a.request);
    check(first && first->key==source_key,"published catalog did not select its source artwork");
    auto narrow=fixture.a.request;
    narrow.tex0=(narrow.tex0&~(15ull<<26))|(1ull<<26);
    const auto lookups=consumer.stats().lookup;
    for(unsigned i=0;i<8192;++i) {
        check(!select(narrow),"unrelated shape entered a source replacement");
    }
    check(consumer.stats().source_observations==8193 && consumer.stats().source_acquisitions==1,
          "unchanged package was reacquired for every material");
    check(consumer.stats().lookup==lookups,"impossible source shapes entered the HD resolver");
    {
        cache_probe::Scope no_allocation(1);
        check(select(fixture.a.request)==first,"stable source publication rebuilt its selection");
    }
    // Republishing an identical immutable catalog is a new channel publication
    // but does not invalidate source matches or the selected DDS payload.
    at1::resources::source_catalog.publish(catalog);
    check(select(fixture.a.request)==first && consumer.stats().source_acquisitions==2,
          "same catalog publication lost the selected payload");
    auto ambiguous=std::make_shared<at1::resources::SourceCatalog>(*catalog);
    ambiguous->assets.push_back(ambiguous->assets.front());
    ambiguous->assets.back().asset_id="at1:"+std::string(64,'b');
    at1::resources::source_catalog.publish(ambiguous);
    check(!select(fixture.a.request),"package change kept a formerly unique source match");
    at1::resources::source_catalog.publish(catalog);
    check(select(fixture.a.request)==first,"returning package failed to restore its source match");
    consumer.configure(fixture.hd.string());
    check(select(fixture.a.request)->key==fixture.ka,
          "changing pack lost a compatible filename after publication observation");
    consumer.configure(asset_only.string());
    const auto restored=select(fixture.a.request);
    check(restored && restored->key==source_key,
          "source-only pack could not restore its shape admission");
    std::weak_ptr<const at1::resources::SourceCatalog> old=catalog;
    catalog.reset();
    at1::resources::source_catalog.publish(nullptr);
    check(!old.expired(),"observed source disappeared before explicit consumer retirement");
    consumer.bind_sources(nullptr);
    check(old.expired(),"explicit unbind left an observer owning a retired package");
    check(!select(fixture.a.request),"unmounted package kept its source override");
    std::printf("SOURCE_PUBLICATIONS observations=8193 acquisitions=1 rejected_before_lookup=8192 CPU_ONLY\n");
}
void native_owned(const Path &root) {
    namespace owned=ps2::renderer::gpu::hw::native_image;
    Fixture f(root); Consumer c; owned::Registry registry;
    const auto publish=[&](owned::Registry &owner,const Source &source) {
        owned::Texture texture;
        texture.images[0]=owner.upload({0xc800000000000001ull,0,0},{4,4,0},source.bytes);
        texture.width=texture.height=4;
        return texture;
    };
    auto a=publish(registry,f.a);
    for (unsigned layers=1;layers<8;++layers) {
        c.configure((layers&1)?f.hd.string():"",(layers&4)?f.ru.string():"",(layers&2)?f.fix.string():"");
        // A different owned asset cannot change this material.
        std::string key;
        auto image=c.lookup_native(f.a.request,a,&key);
        check(key==f.ka && image && image->blocks[0]==((layers&4)?0x31u:(layers&2)?0x21u:0x11u),
              "native source selected another owner or changed layer priority");
    }
    c.configure(f.hd.string(),f.ru.string(),f.fix.string());

    const auto original=c.lookup_native(f.a.request,a);
    check(original && original->source.layer==OverrideLayer::localization,"native source lost localized replacement");
    auto texture=std::make_shared<const owned::Texture>(a);
    const auto world_replacement=[&](const Request &request) {
        return c.may_replace(request.tex0) ? c.lookup_native(request,texture) : nullptr;
    };
    auto narrow=f.a.request;
    narrow.tex0=(narrow.tex0&~(15ull<<26))|(1ull<<26);
    check(!world_replacement(narrow) && world_replacement(f.a.request)==original,
          "texture format admission discarded a valid localized source or reused it at a different width");
    auto relocated=f.a.request;
    relocated.tex0^=0x5a5aull | (17ull<<14) | (1234ull<<37) | (3ull<<56);
    check(c.lookup_native(relocated,a)==original,"native source key depended on historical placement bits");
    c.reset();
    check(c.lookup_native(f.a.request,a)==original,
          "cache reset invalidated immutable native replacement selection");
    {
        cache_probe::Scope no_allocation(1);
        check(c.lookup_native(relocated,a)==original,"warm immutable native lookup required a new allocation");
    }
    auto updated=publish(registry,f.b);
    check(c.lookup_native(f.a.request,updated)->key==f.kb && c.lookup_native(f.a.request,a)==original,
          "source update changed an older retained material or reused its stale key");
    owned::Registry independent;
    auto foreign=publish(independent,f.c);
    check(c.lookup_native(f.a.request,foreign)->key==f.kc && c.lookup_native(f.a.request,a)==original,
          "independent registry numeric identities aliased cached content");

    auto catalog=std::make_shared<at1::resources::SourceCatalog>();
    Bytes tim2(64);
    put(tim2,0,0x324d4954);put(tim2,4,0x00010004);
    put(tim2,16,112);put(tim2,24,64);put(tim2,28,48);
    put(tim2,32,0x03000100);put(tim2,36,0x00040004);
    put(tim2,40,std::uint32_t(f.a.request.tex0));put(tim2,44,std::uint32_t(f.a.request.tex0>>32));
    tim2.insert(tim2.end(),f.a.bytes.begin(),f.a.bytes.end());
    auto &asset=catalog->assets.emplace_back();
    asset.asset_id="at1:"+std::string(64,'a');asset.tim2=std::move(tim2);
    const auto source_key="asset-"+std::string(64,'a');
    save(f.ru/(source_key+".dds"),dds(0x71));
    c.bind_sources(catalog);c.configure(f.hd.string(),f.ru.string(),f.fix.string());
    const auto match=c.source_match_native(relocated,a);
    check(match.status==SourceMatch::Status::unique_package_content && match.asset==&catalog->assets.front(),
          "native caption source matching used another image owner");
    {
        cache_probe::Scope no_allocation(1);
        check(c.source_match_native(relocated,a).asset==match.asset,"warm native source match allocated or lost its lease");
    }
    check(c.lookup_native(relocated,a)->key==f.ka,"native source naming changed same-layer exact-key precedence");
    std::filesystem::remove(f.ru/(f.ka+".dds"));
    c.configure(f.hd.string(),f.ru.string(),f.fix.string());

    const auto selected_source=c.lookup_native(relocated,a);
    check(selected_source && selected_source->key==source_key && selected_source->blocks[0]==0x71,
          "native source catalogue proof did not select its own localized asset");
    auto ambiguous=std::make_shared<at1::resources::SourceCatalog>(*catalog);
    ambiguous->assets.push_back(ambiguous->assets.front());ambiguous->assets.back().asset_id="at1:"+std::string(64,'b');
    {
        const auto asset_only=root/"source-only";
        save(asset_only/(source_key+".dds"),dds(0x71));
        Consumer world;
        world.configure(asset_only.string());
        const auto lease=std::make_shared<const owned::Texture>(a);
        const auto selected=[&] {
            return world.may_replace(relocated.tex0) ? world.lookup_native(relocated,lease) : nullptr;
        };
        world.bind_sources(ambiguous);
        check(!selected() && !selected(),"ambiguous source selected a World replacement");
        world.bind_sources(catalog);
        // AssetId filenames cannot match an unrelated logical texture shape.
        // Both lookup routes must avoid even trying native pixel provenance.
        const auto filtered=world.stats().source_shape_filtered;
        for (unsigned i=0;i<4096;++i) {
            check(!world.lookup_native(narrow,lease),"unrelated World shape selected an asset");
            check(!world.lookup_native(narrow,a),"unrelated Screen shape selected an asset");
        }
        check(world.stats().source_shape_filtered==filtered+8192 && !world.stats().unsupported &&
              !world.stats().pixel_digest_scans,"source-only shape filter entered the pixel proof");
        const auto rebound=selected();
        check(rebound && rebound->key==source_key,"catalog change retained a World texture miss");
        check(selected()==rebound,"unchanged World material lost its selected payload");
        world.bind_sources(ambiguous);
        check(!selected(),"catalog change kept a stale positive World selection");
        world.bind_sources(catalog);
        world.configure(f.hd.string());
        check(world.lookup_native(relocated,lease)->key==f.ka,
              "compatible filename was lost when removing the AssetId pack");
        world.configure(asset_only.string());
        check(selected() && selected()->key==source_key,
              "source shape filter was not rebuilt on pack change");
    }
    c.bind_sources(ambiguous);
    check(c.source_match_native(relocated,a).status==SourceMatch::Status::ambiguous,
          "native caption source match kept a stale unique catalogue result");
    check(c.lookup_native(relocated,a)->key==f.ka,"ambiguous native content retained a guessed source identity");
    c.bind_sources(catalog);save(f.ru/(source_key+".dds"),Bytes{1,2,3});
    c.configure(f.hd.string(),f.ru.string(),f.fix.string());
    check(!c.lookup_native(relocated,a),"corrupt source-selected locale fell through to a lower replacement");
    unsigned colour_case=0;
    for (unsigned format:{1u,2u,10u}) {
        const auto id=std::string(64,"cde"[colour_case++]);
        auto raw=f.a.bytes;raw.resize(16*(format==1 ? 3u : 2u));
        auto request=f.a.request;request.tex0=(request.tex0&~(63ull<<20))|(std::uint64_t(format)<<20);
        owned::Texture colour;colour.width=colour.height=4;
        colour.images[0]=registry.upload({0xc800000000000100ull+format,0,0},{4,4,format},raw);
        auto source=std::make_shared<at1::resources::SourceCatalog>();
        Bytes body(64);put(body,0,0x324d4954);put(body,4,0x00010004);
        put(body,16,48+unsigned(raw.size()));put(body,24,unsigned(raw.size()));put(body,28,48);
        put(body,32,((format==1 ? 2u : 1u)<<24)|0x100u);put(body,36,0x00040004);
        put(body,40,std::uint32_t(request.tex0));put(body,44,std::uint32_t(request.tex0>>32));
        body.insert(body.end(),raw.begin(),raw.end());
        auto &resource=source->assets.emplace_back();resource.asset_id="at1:"+id;resource.tim2=std::move(body);
        const auto key="asset-"+id;save(f.ru/(key+".dds"),dds(0x80+format));
        c.bind_sources(source);c.configure(f.hd.string(),f.ru.string(),f.fix.string());
        std::string compatible;const auto replacement=c.lookup_native(request,colour,&compatible);
        check(compatible.empty() && replacement && replacement->key==key && replacement->blocks[0]==0x80+format,
              "native direct-colour asset was blocked by unsupported external filename hashing");
    }
    const auto weak=std::weak_ptr(a.images[0]);
    texture.reset();a.images[0].reset();updated.images[0].reset();registry.clear();
    check(weak.expired(),"native HD memo retained a retired source image");
}
// A small visible set, a stream of unrelated immutable textures and repeated
// publications of the same pixels. Observe only the actual Consumer boundary:
// DDS bytes stay exact, and already-proven selections don't allocate again.
void native_working_set(const Path &root) {
    Fixture f(root); Consumer c, reselect;
    c.configure(f.hd.string()); reselect.configure(f.hd.string());
    auto catalog=std::make_shared<at1::resources::SourceCatalog>();
    owned::Registry registry;
    const auto publish=[&](unsigned slot,const Bytes &bytes) {
        owned::Texture t; t.width=t.height=4;
        t.images[0]=registry.upload({slot+1u,0,0},{4,4,0},bytes);
        return t;
    };
    const auto source=[&](unsigned slot) {
        auto bytes=f.a.bytes; if (slot) put(bytes,0,slot);
        return publish(slot,bytes);
    };
    std::array<owned::Texture,32> visible;
    std::array<std::shared_ptr<const Image>,32> expected;
    for (unsigned i=0;i<visible.size();++i) {
        visible[i]=source(i);
        expected[i]=c.lookup_native(f.a.request,visible[i]);
        check(equivalent(reselect.lookup_native(f.a.request,visible[i]),expected[i]),"initial catalogue disagreed");
        check(i ? !expected[i] : expected[i] && expected[i]->blocks[0]==0x11,
              "working-set oracle selected the wrong file");
    }
    std::size_t hot_allocations=0, alias_allocations=0;
    std::uint64_t rescans=0;
    for (unsigned i=32;i<32+4096;++i) {
        const auto incoming=source(i);
        check(!c.lookup_native(f.a.request,incoming),"unrelated pixels received a replacement");
        check(!reselect.lookup_native(f.a.request,incoming),"catalogue selected unrelated pixels");
        if ((i%32)==31) {
            // A new catalogue must reconsider file selection, not reserialize
            // unchanged source pixels. Unrelated admissions continue meanwhile.
            reselect.bind_sources((i/32)%2 ? catalog : nullptr);
            const auto before=reselect.stats().pixel_digest_scans;
            for (unsigned j=0;j<visible.size();++j)
                check(equivalent(reselect.lookup_native(f.a.request,visible[j]),expected[j]),"catalogue changed pixel content");
            rescans+=reselect.stats().pixel_digest_scans-before;
            cache_probe::Scope observe(0);
            for (unsigned j=0;j<visible.size();++j)
                check(c.lookup_native(f.a.request,visible[j])==expected[j],"churn altered the live selection");
            hot_allocations+=cache_probe::calls;
        }
    }
    // The registry can republish the same bytes from another logical source.
    // Re-admit the hot image first: content interning history is independently bounded.
    auto anchor=publish(5000,f.a.bytes);
    check(c.lookup_native(f.a.request,anchor)==expected[0],"republished content lost its override");
    for (unsigned i=0;i<64;++i) {
        auto alias=publish(5001+i,f.a.bytes);
        check(alias.images[0]->revision!=anchor.images[0]->revision && alias.images[0]->pixels==anchor.images[0]->pixels,
              "alias fixture did not publish the same pixels under a fresh identity");
        cache_probe::Scope observe(0);
        check(c.lookup_native(f.a.request,alias)==expected[0],"alias selected different replacement bytes");
        alias_allocations+=cache_probe::calls;
    }
    std::printf("DDS_NATIVE_WORKING_SET hot_lookups=4096 allocations=%zu aliases=64 allocations=%zu hot_digest_rescans=%llu CPU_ONLY\n",
                hot_allocations,alias_allocations,(unsigned long long)rescans);

    // Same physical pixels, different row stride: a 2x2 sample must not
    // reuse the digest of the other rectangle, even across a cache hit.
    auto request=f.a.request;
    request.tex0=(request.tex0&~(255ull<<26))|(1ull<<26)|(1ull<<30);
    auto view=anchor;
    auto wide=std::make_shared<owned::Image>(*anchor.images[0]);
    wide->width=8; wide->height=2;
    view.images[0]=wide; view.width=8; view.height=2;
    std::string regular,wider,again;
    c.lookup_native(request,anchor,&regular); c.lookup_native(request,view,&wider);
    c.lookup_native(request,anchor,&again);
    Consumer oracle; oracle.configure(f.hd.string());
    std::string independent; oracle.lookup_native(request,view,&independent);
    check(!regular.empty() && regular==again && wider==independent && regular!=wider,
          "shared storage aliased views with different row strides");
    std::weak_ptr<const owned::ImagePixels> retired=anchor.images[0]->pixels;
    anchor={}; view={}; visible={}; wide.reset(); registry.clear();
    check(retired.expired(),"metadata retained the retired immutable pixel owner");
    check(!hot_allocations && !alias_allocations && !rescans,"unrelated admissions or aliases rebuilt a warm texture selection or its pixels");
}
void native_snapshots(const Path &root) {
    namespace owned=ps2::renderer::gpu::hw::native_image;
    Fixture f(root);owned::Registry registry;
    Consumer raw;
    owned::Texture texture;texture.width=texture.height=4;
    texture.images[0]=registry.upload({0xc800000000000001ull,0,0},{4,4,0},f.a.bytes);
    const auto retained=raw.snapshot_native(f.a.request,texture,TextureRect{1,1,2,2});
    check(retained && retained->source_rect==TextureRect{1,1,2,2} && retained->pixels.size()==4 &&
          retained->pixels.front()==u32(f.a.bytes,20),"native snapshot did not crop exact original samples");
    auto other=f.a.bytes;std::fill(other.begin(),other.end(),0x83);
    texture.images[0]=registry.upload({0xc800000000000001ull,0,0},{4,4,0},other);
    registry.clear();raw.reset();
    check(retained->pixels.front()==u32(f.a.bytes,20) &&
          raw.snapshot_native(f.a.request,texture)->pixels.front()==0x83838383,
          "native snapshot did not survive update/retirement/reset as an immutable value");
    for (unsigned format:{1u,2u,10u}) {
        Bytes bytes(16*(format==1?3u:2u));bytes[format==1?3:2]=0x1f;
        owned::Texture colour;colour.width=colour.height=4;colour.texa=0xc031;colour.aem=true;
        colour.images[0]=registry.upload({0xc800000000000100ull+format,0,0},{4,4,format},bytes);
        auto request=f.a.request;request.tex0=(request.tex0&~(63ull<<20))|(std::uint64_t(format)<<20);
        request.texa=0; // the material owns TEXA, independently of this diagnostic request
        const auto snapshot=raw.snapshot_native(request,colour);
        check(snapshot && snapshot->pixels[0]==0 && snapshot->pixels[1]==(format==1?0x3100001fu:0x310000f8u),
              "native direct-colour snapshot lost material TEXA/AEM or raw alpha");
    }
    owned::Texture indexed;indexed.width=indexed.height=4;indexed.palette_first=64;indexed.palette_format=2;
    indexed.texa=0xc031;indexed.aem=true;
    const Bytes indices{0x21,0x33,0x33,0x33,0x33,0x33,0x33,0x33};
    indexed.images[0]=registry.upload({0xc800000000000200ull,0,0},{4,4,0x14},indices);
    std::array<std::uint32_t,512> entries{};std::bitset<512> valid;
    entries[65]=0x8000|0x1f;valid.set(65);
    indexed.palette=registry.intern_palette(entries,valid);
    auto request=f.a.request;request.tex0|=0x14ull<<20;
    SnapshotStatus status{};
    const auto crop=raw.snapshot_native(request,indexed,TextureRect{0,0,1,1},&status);
    check(crop && status==SnapshotStatus::ready && crop->pixels.front()==0xc00000f8u,
          "native indexed crop ignored its selected palette range or used mutable slot state");
    check(!raw.snapshot_native(request,indexed,TextureRect{1,0,1,1},&status) && status==SnapshotStatus::unknown_palette,
          "native indexed snapshot guessed a missing selected palette entry");
    request.mipmapped=true;
    check(!raw.snapshot_native(request,indexed,&status) && status==SnapshotStatus::unsupported_mipmap,
          "native snapshot silently sampled base level of an unsupported mip request");
    Consumer replacements;
    texture.images[0]=registry.upload({0xc800000000000300ull,0,0},{4,4,0},f.a.bytes);
    save(f.ru/(f.ka+".dds"),dds(0x71,6));replacements.configure(f.hd.string(),f.ru.string());
    const auto image=replacements.lookup_native(f.a.request,texture);
    const auto scaled=replacements.snapshot_native(f.a.request,texture,TextureRect{1,1,1,1},&status);
    check(scaled && status==SnapshotStatus::ready && scaled->source.layer==OverrideLayer::localization &&
          scaled->source_rect==TextureRect{0,0,2,2} && scaled->width==3 && scaled->height==3 &&
          scaled->pixels.front()==decode_texel(*image,0,0) && scaled->pixels.back()==decode_texel(*image,2,2),
          "native DDS crop changed fractional source grid or selected texels");
    save(f.ru/(f.ka+".dds"),Bytes{1,2,3});replacements.configure(f.hd.string(),f.ru.string());
    check(!replacements.snapshot_native(f.a.request,texture,&status) && status==SnapshotStatus::replacement_unavailable,
          "native snapshot fell through a selected corrupt localization file");
}
void localization_bank(const Path &root) {
    Fixture f(root);
    const auto bank=root/"packed"/"locale.at1dds";
    const auto original=mip_dds(8,8);
    const std::array<std::pair<std::string,Bytes>,2> rows=f.ka<f.kb ?
        std::array{std::pair{f.ka,original},std::pair{f.kb,dds(0x62)}} :
        std::array{std::pair{f.kb,dds(0x62)},std::pair{f.ka,original}};
    Bytes wire{'A','T','1','D','D','S','0','1'};
    wire.resize(16);put(wire,8,2);
    for (const auto &[key,bytes]:rows) {
        const auto pos=wire.size();
        wire.resize(pos+8);put(wire,pos,key.size());put(wire,pos+4,bytes.size());
        wire.insert(wire.end(),key.begin(),key.end());
    }
    const auto directory_end=wire.size();
    put(wire,12,directory_end-16);
    for (const auto &[key,bytes]:rows) wire.insert(wire.end(),bytes.begin(),bytes.end());
    save(bank,wire);
    Consumer c;
    c.configure(f.hd.string(),bank.parent_path().string());
    c.prepare_localization();
    verify(c,f.a,u32(original,128),OverrideLayer::localization);
    verify(c,f.b,0x62,OverrideLayer::localization);
    check(c.stats().dds_read_bytes==2*128+64+16,"packed texture intake read omitted mip levels");
    const auto retained=selected(c,f.b);
    const auto refused=[&](const Bytes &mutated,bool during_prepare) {
        c.configure({});
        save(bank,mutated);
        bool rejected=false;
        try {
            c.configure(f.hd.string(),bank.parent_path().string());
            if (during_prepare) c.prepare_localization();
        } catch (const std::runtime_error &) {rejected=true;}
        check(rejected && c.stats().load==0,"installed texture bank admitted partial or malformed input");
        check(retained->blocks[0]==0x62,"reconfiguration invalidated previously published image");
    };
    // The first member ends after DDS_HEADER. Its DX10 marker must not
    // cause demand intake to consume an extension from the next member.
    auto short_header = wire;
    put(short_header, 20, 128);
    put(short_header, directory_end + 84, 0x30315844);
    short_header.erase(short_header.begin() + directory_end + 128,
                       short_header.begin() + directory_end + rows.front().second.size());
    c.configure({});
    save(bank, short_header);
    c.configure({}, bank.parent_path().string());
    const auto &first = rows.front().first == f.ka ? f.a : f.b;
    check(!selected(c, first) && c.stats().bad_dds == 1 && c.stats().dds_read_bytes == 128,
          "DX10 intake read beyond the selected bank member");

    auto invalid=wire;
    put(invalid,16,0xffffffff);refused(invalid,false);
    invalid=wire;invalid.push_back(0);refused(invalid,false);
    invalid=wire;invalid[directory_end+rows[0].second.size()]^=1;refused(invalid,true);
    save(bank,wire);save(bank.parent_path()/(f.ka+".dds"),original);refused(wire,false);
}
void localization_startup(const Path &root) {
    Fixture f(root);
    constexpr auto locale=OverrideLayer::localization, hd=OverrideLayer::user_hd;
    Consumer c(32); // One pinned BC3 block; enough room to churn one HD block.
    c.configure(f.hd.string(),f.ru.string());

    c.prepare_localization();

    const auto ru_a=f.ru/(f.ka+".dds");
    save(ru_a,dds(0x61));
    verify(c,f.a,0x31,locale);bounded(c,32);
    verify(c,f.b,0x12,hd);
    verify(c,f.c,0x13,hd);
    c.reset();
    verify(c,f.a,0x31,locale);bounded(c,32);

    const auto ru_b=f.ru/(f.kb+".dds");
    save(ru_b,dds(0x62));
    c.configure(f.hd.string(),f.ru.string());
    c.prepare_localization();

    verify(c,f.a,0x61,locale);
    verify(c,f.b,0x62,locale);

    Consumer campaign(32,32);
    campaign.configure(f.hd.string(),f.ru.string());
    campaign.prepare_localization();

    verify(campaign,f.a,0x61,locale); verify(campaign,f.b,0x62,locale);

    verify(campaign,f.c,0x13,hd);
    bounded(campaign,64);
    campaign.configure(f.hd.string());
    verify(campaign,f.a,0x11,hd); verify(campaign,f.b,0x12,hd); verify(campaign,f.c,0x13,hd);bounded(campaign,32);

    Consumer larger(64);
    save(ru_b,Bytes(3));
    larger.configure(f.hd.string(),f.ru.string());
    larger.prepare_localization();


    check(!larger.lookup_native(f.b.request,f.b.texture),"corrupt locale must not select the lower HD layer");
    verify(larger,f.a,0x61,locale);

    c.configure(f.hd.string());
    c.prepare_localization();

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
    const auto digest=at1::identity::sha256({original.data()+128,base});
    std::string hex;
    for (auto byte:digest) {hex+="0123456789abcdef"[byte>>4];hex+="0123456789abcdef"[byte&15];}
    const auto profile=Path(pb.string()+".at1style");
    const auto style="AT1STYLE1 "+b+" 512 512 2 "+hex+" painted2d\n";
    save(profile,Bytes(style.begin(),style.end()));

    Consumer c(base,2*base);
    c.bind_sources(catalog);
    const auto configure=[&] {c.configure(f.hd.string(),ru.string());};
    configure();
    {
        intake_probe::Scope measure(base);
        c.prepare_localization();

        bounded(c,3*base);
    }

    const auto lookup=[&](const Source &source) {return c.lookup_native(source.request,source.texture);};
    const auto ia=lookup(f.a),ib=lookup(f.b);
    check(ia && ib && ia->blocks==ib->blocks,"alias changed immutable payload bytes");
    check(ia->key==a &&
          ib->key==b &&
          ia->source.key==a &&
          ib->source.key==b &&
          ia->source.path==pa &&
          ib->source.path==pb &&
          ia->source.layer==OverrideLayer::localization &&
          ib->source.layer==OverrideLayer::localization &&
          ia->format==3 &&
          ib->format==2 &&
          ia->art_profile==ArtProfile::original_filter &&
          ib->art_profile==ArtProfile::painted2d,"aliases lost their independently selected key, source, format or style");

    c.reset();
    check(equivalent(lookup(f.b),ib),"reset reused stale selector evidence or lost alias bytes");
    // An otherwise identical asset with a changed final byte must refuse the
    // whole warm set, never resolve to the previous generation's payload.
    std::filesystem::remove(profile);distinct.back()^=2;save(pb,distinct);configure();
    c.prepare_localization();

    const auto changed=lookup(f.b);
    check(changed &&
          changed->key==b &&
          changed->blocks.back()!=ib->blocks.back() &&
          changed->art_profile==ArtProfile::original_filter,"reconfigure reused previous alias bytes/style or wrong selector");

    // An equal payload does not authorize another key's style sidecar.
    save(pb,bc2);auto bad_style=style;bad_style.replace(bad_style.find(b),b.size(),a);
    save(profile,Bytes(bad_style.begin(),bad_style.end()));configure();c.prepare_localization();
    check(!lookup(f.b),"corrupt alias style warmed the pack or fell through to HD");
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
    const auto digest=at1::identity::sha256({correction.data()+128,base});
    std::string hex;
    for (auto byte:digest) {hex+="0123456789abcdef"[byte>>4];hex+="0123456789abcdef"[byte&15];}
    const auto style="AT1STYLE1 "+f.kb+" 128 32 2 "+hex+" painted2d\n";
    save(Path((f.fix/(f.kb+".dds")).string()+".at1style"),Bytes(style.begin(),style.end()));
    // This fourth source has exactly the same bytes but invalid own metadata.
    // A resident alias must never bypass its selected file's validation.
    Source invalid{211};
    Consumer keys;keys.configure(f.hd.string());
    const auto invalid_key=invalid.key(keys);
    save(f.fix/(invalid_key+".dds"),original);
    save(Path((f.fix/(invalid_key+".dds")).string()+".at1style"),Bytes{'b','a','d'});
    for (bool warm:{false,true}) {
        Consumer c(base,base);
        c.configure(f.hd.string(),f.ru.string(),f.fix.string(),
                    background?Consumer::UserHdLoading::background:Consumer::UserHdLoading::immediate);
        if (warm) c.prepare_localization();
        const auto lookup=[&](const Source &source) {return c.lookup_native(source.request,source.texture);};
        const auto a=lookup(f.a),b=lookup(f.b);
        check(a && b,"full budget rejected a native-fix alias of localized bytes");
        auto hd=lookup(f.c);
        if (background) {
            check(!hd,"optional HD did not retain frame-boundary publication");
            const auto deadline=std::chrono::steady_clock::now()+3s;
            while (!hd && std::chrono::steady_clock::now()<deadline) {
                c.publish_ready();std::this_thread::sleep_for(1ms);hd=lookup(f.c);
            }
        }
        check(hd && a->blocks==b->blocks && a->blocks==hd->blocks,"override layers changed equal immutable bytes");
        check(a->key==f.ka &&
              b->key==f.kb &&
              hd->key==f.kc &&
              a->source.layer==OverrideLayer::localization &&
              b->source.layer==OverrideLayer::native_fix &&
              hd->source.layer==OverrideLayer::user_hd &&
              a->source.path==f.ru/(f.ka+".dds") &&
              b->source.path==f.fix/(f.kb+".dds") &&
              hd->source.path==f.hd/(f.kc+".dds") &&
              a->width==64 &&
              a->height==64 &&
              b->width==128 &&
              b->height==32 &&
              a->format==3 &&
              b->format==2 &&
              hd->format==3 &&
              a->art_profile==ArtProfile::original_filter &&
              b->art_profile==ArtProfile::painted2d &&
              hd->art_profile==ArtProfile::original_filter,"equal payloads changed selected metadata");
        bounded(c,2*base);

        c.reset();
        check(equivalent(lookup(f.a),a) &&
              equivalent(lookup(f.b),b) &&
              equivalent(lookup(f.c),hd),"reset broke selector invalidation or retained alias data");
        check(!lookup(invalid),"payload alias bypassed selected style validation");
        // Reconfiguration may drop the cache, but returned immutable images
        // still own their bytes and keep independent interpretation.
        c.configure({});
        check(a->blocks==parse_dds(original).blocks &&
              b->blocks==parse_dds(correction).blocks &&
              decode_texel(*a,0,0)==decode_texel(parse_dds(original),0,0) &&
              decode_texel(*b,0,0)==decode_texel(parse_dds(correction),0,0),"cache retirement changed returned alias data or format");
    }
    const auto unchanged=[&](const Path &path,const Bytes &expected) {
        std::ifstream input(path,std::ios::binary);
        return Bytes(std::istreambuf_iterator<char>(input),{})==expected;
    };
    check(unchanged(f.ru/(f.ka+".dds"),original) &&
          unchanged(f.fix/(f.kb+".dds"),correction) &&
          unchanged(f.hd/(f.kc+".dds"),original),"runtime modified a source DDS");
}
void payload_eviction(const Path &root) {
    Fixture f(root);
    constexpr std::size_t base=16;
    for (const auto &key:{f.ka,f.kb,f.kc}) save(f.hd/(key+".dds"),dds(0x51));
    Source next{211};
    Consumer keys;keys.configure(f.hd.string());
    const auto next_key=next.key(keys);
    save(f.hd/(next_key+".dds"),dds(0x61));
    Consumer c(base);c.configure(f.hd.string());
    const auto lookup=[&](const Source &source) {return c.lookup_native(source.request,source.texture);};
    auto a=lookup(f.a),b=lookup(f.b),alias=lookup(f.c);
    check(a && b && alias && a->blocks==b->blocks && b->blocks==alias->blocks,"aliases lost their equal payload bytes");
    bounded(c,base);

    a.reset();alias.reset();
    check(!lookup(next),"a pinned alias allowed partial payload eviction");

    check(!lookup(next),"repeated pressure unexpectedly admitted another payload");
    b.reset();
    auto replacement=lookup(next);
    check(replacement && replacement->blocks[0]==0x61,"payload retirement did not release all logical aliases and charge the bytes once");
    replacement.reset();save(f.hd/(f.ka+".dds"),dds(0x71));
    const auto reloaded=lookup(f.a);
    check(reloaded && reloaded->blocks[0]==0x71,"retired payload index reused outdated bytes on reload");
    bounded(c,base);

    // C was refused while X filled the cache. B subsequently brings in Y,
    // then pins it: C must retry as Y's alias even though no free bytes exist.
    save(f.hd/(f.kb+".dds"),dds(0x81));save(f.hd/(f.kc+".dds"),dds(0x81));
    Consumer pending(base);pending.configure(f.hd.string());
    const auto get=[&](const Source &source) {return pending.lookup_native(source.request,source.texture);};
    auto x=get(f.a);
    check(x && !get(f.c),"waiting alias fixture did not encounter real pin pressure");
    x.reset();
    const auto y=get(f.b),retry=get(f.c);
    check(y && retry && y->blocks==retry->blocks && retry->blocks[0]==0x81,"new resident bytes did not unblock a previously refused alias");
    bounded(pending,base);
    check(!get(next),"different payload bypassed the shared group's live pins");

    check(equivalent(get(f.c),retry) && !get(next),"repeated pressure changed an available alias or admitted unrelated bytes");

    // One large admission must skip a pinned oldest group and reclaim four
    // colder groups before the two names of the most recently sampled bytes.
    Fixture batch(root/"batch");
    Source d(4),e(5),g(6),other_name(7),large(8);
    save(batch.hd/(d.key(keys)+".dds"),dds(0x14));
    save(batch.hd/(e.key(keys)+".dds"),dds(0x15));
    save(batch.hd/(g.key(keys)+".dds"),dds(0x16));
    save(batch.hd/(other_name.key(keys)+".dds"),dds(0x12));
    save(batch.hd/(large.key(keys)+".dds"),dds(0x17,8));
    Consumer groups(6*base);
    groups.configure(batch.hd.string());
    auto pinned=selected(groups,batch.a);
    check(pinned && pinned->blocks[0]==0x11,"batch pin missing");
    for (auto *source:{&batch.b,&other_name,&batch.c,&d,&e,&g})
        check(bool(selected(groups,*source)),"batch warmup failed");
    verify(groups,other_name,0x12,OverrideLayer::user_hd);
    const auto full=selected(groups,large);
    check(full && full->blocks[0]==0x17 && groups.stats().evict==4,"incorrect batch eviction");
    const auto reads=groups.stats().dds_read_bytes;
    verify(groups,batch.a,0x11,OverrideLayer::user_hd);
    verify(groups,batch.b,0x12,OverrideLayer::user_hd);
    verify(groups,other_name,0x12,OverrideLayer::user_hd);
    check(groups.stats().dds_read_bytes==reads,"admission evicted a pinned or recently sampled alias");
    bounded(groups,6*base);
    pinned.reset();
    verify(groups,batch.c,0x13,OverrideLayer::user_hd);
    check(groups.stats().evict==5,"oldest group did not retire after releasing the pin");
}
void background(const Path &root) {
    using namespace std::chrono_literals;
    Fixture f(root);Consumer c;
    save(f.hd/(f.kb+".dds"),dds(0x51,2048));
    save(f.hd/(f.kc+".dds"),dds(0x53,1024));
    c.configure(f.hd.string(),f.ru.string(),{},Consumer::UserHdLoading::background);
    for (const auto *source:{&f.b,&f.c}) check(!selected(c,*source),"cold background load blocked the draw");
    // Completion by the worker cannot change a draw until the owner publishes.
    for (unsigned poll=0;poll<8;++poll) {
        std::this_thread::sleep_for(1ms);
        c.publish_ready(0);
        for (const auto *source:{&f.b,&f.c})
            check(!selected(c,*source),"replacement appeared in the middle of a source frame");
    }
    const auto original=c.snapshot_native(f.c.request,f.c.texture);
    check(original && original->source.layer==OverrideLayer::none,"pending HD displaced coherent original pixels");
    verify(c,f.a,0x31,OverrideLayer::localization);
    const auto b=await_image(c,f.b),other=await_image(c,f.c);
    check(b->width==2048 && b->blocks[0]==0x51 && other->blocks[0]==0x53,"background load delivered wrong bytes");
    // An idle prefix can span any number of refreshes. Once the worker's
    // queue is drained it must finish independently of that span's length.
    c.publish_ready(std::uint64_t{1}<<32);
    bounded(c,Consumer::default_budget);

    // A queue of unlike images progresses without a fixed job/pass schedule.
    Source d(211);const auto kd=d.key(c);
    save(f.hd/(f.ka+".dds"),dds(0x54,2048));
    save(f.hd/(f.kc+".dds"),dds(0x55));save(f.hd/(kd+".dds"),dds(0x56,1024));
    c.configure(f.hd.string(),{},{},Consumer::UserHdLoading::background);
    for (const auto *source:{&f.a,&f.b,&f.c,&d}) check(!selected(c,*source),"old configuration leaked into a new source frame");
    for (const auto &[source,marker]:std::array<std::pair<const Source *,unsigned>,4>{{{&f.a,0x54},{&f.b,0x51},{&f.c,0x55},{&d,0x56}}}) {
        const auto ready=await_image(c,*source);
        check(ready->blocks[0]==marker,"queued image lost its source identity");bounded(c,Consumer::default_budget);
    }
    c.configure(f.hd.string(),{},{},Consumer::UserHdLoading::background);
    check(!selected(c,f.b),"new generation reused a previous image");
    save(f.fix/(f.kb+".dds"),dds(0x62));
    c.configure(f.hd.string(),{},f.fix.string(),Consumer::UserHdLoading::background);
    for (unsigned frame=0;frame<8;++frame) {c.publish_ready();verify(c,f.b,0x62,OverrideLayer::native_fix);}
    save(f.hd/(f.kc+".dds"),Bytes(3));check(!selected(c,f.c),"corrupt background image published");
    const auto deadline=std::chrono::steady_clock::now()+3s;
    while (!c.stats().bad_dds && std::chrono::steady_clock::now()<deadline) {
        c.publish_ready();std::this_thread::sleep_for(1ms);
    }
    check(c.stats().bad_dds>0 && !selected(c,f.c),"corrupt background input was not refused");
}
void background_pressure(const Path &root) {
    using namespace std::chrono_literals;
    Fixture f(root);constexpr std::size_t payload=256*256;
    save(f.hd/(f.ka+".dds"),dds(0x51,256));save(f.hd/(f.kb+".dds"),dds(0x52,256));
    Consumer c(payload);c.configure(f.hd.string(),{},{},Consumer::UserHdLoading::background);
    check(!selected(c,f.a),"cold image did not defer file intake");
    check(await_image(c,f.a)->blocks[0]==0x51,"initial visible image was lost");
    const auto visible=[&] {
        const auto image=selected(c,f.a);
        check(image && image->blocks[0]==0x51,"visible image flickered back to its original");
    };
    const auto deferred=[&] {
        check(!selected(c,f.b),"working set exceeded its configured byte budget");
        const auto original=c.snapshot_native(f.b.request,f.b.texture);
        check(original && original->source.layer==OverrideLayer::none,"deferred art lost coherent original pixels");
    };
    const auto deadline=std::chrono::steady_clock::now()+3s;
    do {
        visible();deferred();c.publish_ready();std::this_thread::sleep_for(1ms);
    } while (!c.stats().cache_pressure && std::chrono::steady_clock::now()<deadline);
    check(c.stats().cache_pressure>0,"pressure scenario did not reach background admission");
    for (unsigned frame=0;frame<16;++frame) {
        if (frame%2) {visible();deferred();} else {deferred();visible();}
        c.publish_ready();bounded(c,payload);
    }
    // Empty display turns retain the last visible scene too.
    for (unsigned blank=0;blank<8;++blank) c.publish_ready();
    visible();deferred();
    // Stop requesting A: B must eventually recover, without reconfiguration.
    const auto second=await_image(c,f.b);
    check(second->blocks[0]==0x52,"unused prior scene blocked replacement recovery");bounded(c,payload);
}
void retry_io(const Path &root) {
    using namespace std::chrono_literals;
    Fixture f(root);
    Consumer c;
    c.configure(f.hd.string(),f.ru.string(),f.fix.string());
    const auto locale=f.ru/(f.ka+".dds");
    std::filesystem::remove(locale);
    SnapshotStatus status{};
    for (unsigned i=0;i<8;++i) {
        check(!c.snapshot_native(f.a.request,f.a.texture,&status) &&
              status==SnapshotStatus::replacement_unavailable,"missing locale changed the selected layer");
        c.publish_ready(0);
    }
    check(c.stats().io_errors==1 && !c.stats().bad_dds,"open failure was repeated per draw or cached as corruption");
    c.publish_ready();
    check(!selected(c,f.a) && c.stats().io_errors==2,"missing locale did not retry on demand");
    save(locale,dds(0x71));
    c.publish_ready();
    check(!selected(c,f.a),"repeated I/O failure ignored its backoff");
    c.publish_ready();
    verify(c,f.a,0x71,OverrideLayer::localization);

    c.configure(f.hd.string(),{},{},Consumer::UserHdLoading::background);
    const auto hd=f.hd/(f.kb+".dds");
    std::filesystem::remove(hd);
    check(!selected(c,f.b),"unavailable HD texture was published");
    const auto deadline=std::chrono::steady_clock::now()+3s;
    while (!c.stats().io_errors && std::chrono::steady_clock::now()<deadline) {
        c.publish_ready();
        std::this_thread::sleep_for(1ms);
    }
    const auto original=c.snapshot_native(f.b.request,f.b.texture);
    check(c.stats().io_errors==1 && original && original->source.layer==OverrideLayer::none,
          "temporary optional HD failure displaced original artwork");
    save(hd,dds(0x72));
    const auto replacement=await_image(c,f.b);
    check(replacement->blocks[0]==0x72 && !c.stats().bad_dds,"background I/O failure poisoned a valid key");
}

void corrupt(const Path &root) {
    Fixture f(root);Consumer c;
    save(f.ru/(f.ka+".dds"),Bytes{1,2,3});
    c.configure(f.hd.string(),f.ru.string(),f.fix.string());

    check(!c.lookup_native(f.a.request,f.a.texture),"corrupt locale fell through to untranslated art");
    check(!c.lookup_native(f.a.request,f.a.texture),"repeated lookup admitted corrupt DDS");
    save(f.ru/(f.ka+".dds"),dds(0x32));
    check(!c.lookup_native(f.a.request,f.a.texture),"file mutation bypassed configured negative-cache lifetime");
    c.configure(f.hd.string(),f.ru.string(),f.fix.string());verify(c,f.a,0x32,OverrideLayer::localization);
    save(f.fix/(f.ka+".dds"),Bytes{});
    c.configure(f.hd.string(),"",f.fix.string());
    check(!c.lookup_native(f.a.request,f.a.texture),"corrupt native correction silently used lower layer");
    c.configure(f.hd.string());verify(c,f.a,0x11,OverrideLayer::user_hd);
}
void pressure(const Path &root) {
    Fixture f(root);Consumer c(16);
    c.configure(f.hd.string(),f.ru.string(),f.fix.string());
    auto pinned=c.lookup_native(f.c.request,f.c.texture);
    check(pinned && pinned->blocks[0]==0x13,"first compressed image not retained");bounded(c,16);
    check(!c.lookup_native(f.a.request,f.a.texture) && pinned->blocks[0]==0x13,"pinned cache exceeded budget or changed live bytes");bounded(c,16);

    // While blocked, metadata alone must reject without reopening/decoding.
    std::filesystem::remove(f.ru/(f.ka+".dds"));
    check(!c.lookup_native(f.a.request,f.a.texture),"same pin pressure retried file I/O or invalidated the selected layer");
    save(f.ru/(f.ka+".dds"),dds(0x31));pinned.reset();
    auto recovered=c.lookup_native(f.a.request,f.a.texture);
    check(recovered &&
          recovered->blocks[0]==0x31 &&
          recovered->source.layer==OverrideLayer::localization,"valid localized texture stayed blacklisted after pins released");bounded(c,16);

    recovered.reset();verify(c,f.c,0x13,OverrideLayer::user_hd);

    // Impossible admission must not evict anything before detecting live pins.
    Consumer d(32);d.configure(f.hd.string());
    auto held=d.lookup_native(f.a.request,f.a.texture);check(bool(d.lookup_native(f.b.request,f.b.texture)),"second cache slot did not load");
    save(f.hd/(f.kc+".dds"),dds(0x13,8)); // 64 bytes exceeds this fixed budget
    check(!d.lookup_native(f.c.request,f.c.texture) && held->blocks[0]==0x11,"over-budget DDS admitted or damaged a held image");bounded(d,32);

    check(!d.lookup_native(f.c.request,f.c.texture),"repeated lookup bypassed the byte budget");

    // Some images are reclaimable, but reclaiming them cannot admit this image
    // while one owner stays pinned. Do not evict them before checking feasibility.
    Consumer e(64);e.configure(f.hd.string());
    auto held_a=e.lookup_native(f.a.request,f.a.texture);
    check(bool(e.lookup_native(f.b.request,f.b.texture)),"reclaimable cache slot did not load");
    check(!e.lookup_native(f.c.request,f.c.texture) && held_a->blocks[0]==0x11,"partly pinned cache exceeded budget or damaged live bytes");bounded(e,64);

    held_a.reset();
    check(bool(e.lookup_native(f.c.request,f.c.texture)),"pin release did not admit the waiting image");bounded(e,64);
}
void palette(const Path &root) {
    const auto hd=root/"hd",ru=root/"ru",fix=root/"fixes";
    save(hd/"1-00000000.dds",dds(0));
    Consumer consumer;consumer.configure(hd.string());
    owned::Registry owner;
    Bytes indices(256);
    for (unsigned i=0;i<indices.size();++i) indices[i]=std::uint8_t(i);
    owned::Texture texture;texture.width=texture.height=16;
    texture.images[0]=owner.upload({1,0,0},{16,16,0x13},indices);
    const Request request{256u|(1ull<<14)|(0x13ull<<20)|(4ull<<26)|(4ull<<30),0,0,false};
    const auto set_palette=[&](unsigned seed) {
        std::array<std::uint32_t,512> entries{};std::bitset<512> valid;
        for (unsigned i=0;i<256;++i) {entries[i]=0x80000000u|((i+seed)&0xffffffu);valid.set(i);}
        texture.palette=owner.intern_palette(entries,valid);
    };
    set_palette(17);const auto first_material=texture;
    std::string ka,kb;consumer.lookup_native(request,texture,&ka);
    set_palette(81);consumer.lookup_native(request,texture,&kb);
    check(!ka.empty() && !kb.empty() && ka!=kb,"palette revision was missing from content identity");
    std::filesystem::remove(hd/"1-00000000.dds");
    save(hd/(ka+".dds"),dds(0x11,16));save(hd/(kb+".dds"),dds(0x12,16));
    save(fix/(ka+".dds"),dds(0x21,16));save(ru/(kb+".dds"),dds(0x31,16));
    consumer.configure(hd.string(),ru.string(),fix.string());
    const auto first=consumer.lookup_native(request,first_material),second=consumer.lookup_native(request,texture);
    check(first && first->key==ka && first->source.layer==OverrideLayer::native_fix,"T8 source selected override with wrong palette identity");
    check(second && second->key==kb && second->source.layer==OverrideLayer::localization,"palette change reused stale replacement or lost locale precedence");
    owner.clear();consumer.reset();
    check(equivalent(consumer.lookup_native(request,texture),second) &&
          equivalent(consumer.lookup_native(request,first_material),first),"retirement lost retained palette choices");
    auto valid=texture.palette->valid;valid.reset(0);
    texture.palette=owner.intern_palette(texture.palette->entries,valid);
    std::string unknown="stale-key";
    check(!consumer.lookup_native(request,texture,&unknown) && unknown.empty(),"unknown palette entry admitted stale HD artwork");
    check(first->key==ka && first->blocks[0]==0x21,"later palette choice mutated retained image");
}
void validation(const Path &root) {
    Fixture f(root);Consumer c;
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
    auto old=c.lookup_native(f.a.request,f.a.texture);const auto generation=c.generation();
    c.configure(f.hd.string());check(c.generation()!=generation,"layer switch failed to advance renderer generation");
    check(old && old->blocks[0]==0x31 && old->source.layer==OverrideLayer::localization,"reconfigure mutated retained image");
    verify(c,f.a,0x11,OverrideLayer::user_hd);
    check(old->blocks[0]==0x31,"new layer aliased retained image data");
}
void descriptors(const Path &root) {
    Fixture f(root);Consumer c;
    c.configure(f.hd.string());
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
    auto r=base;r.mipmapped=true;variants.push_back(r);
    // Compare a cache containing every descriptor against independently cold
    // consumers. Changes to layout, region and refusal fields cannot alias.
    std::vector<std::string> expected;
    for (const auto &request:variants) {
        Consumer oracle;oracle.configure(f.hd.string());
        std::string key;oracle.lookup_native(request,f.a.texture,&key);expected.push_back(key);
    }
    for (unsigned pass=0;pass<3;++pass) {
        for (std::size_t i=variants.size();i>0;--i) {
            std::string key;c.lookup_native(variants[i-1],f.a.texture,&key);
            check(key==expected[i-1],"memo descriptor aliased a different layout/region/request");
        }
    }
    c.configure(f.hd.string());r=base;r.mipmapped=true;
    for (const unsigned population:{127u,4099u,8193u}) {
        for (unsigned i=0;i<population;++i) {
            r.tex0=(base.tex0&~16383ull)|i;std::string key="stale";
            check(!c.lookup_native(r,f.a.texture,&key) && key.empty(),"unsupported descriptor leaked a cached replacement");
        }
        verify(c,f.a,0x11,OverrideLayer::user_hd);
    }

}
void filename_filter(const Path &root) {
    Fixture f(root);
    const auto pack=root/"unrelated-pack";
    // The fixture is CT32, TW=2, TH=2. Each admitted filename differs in
    // exactly one component; independent PSM/TW/TH sets would all match.
    save(pack/"replacements"/"1-2-00000893.dds",dds(0)); // T8
    save(pack/"replacements"/"1-000008c0.dds",dds(0));   // TW=3
    save(pack/"replacements"/"1-00000c80.dds",dds(0));   // TH=3
    Consumer c;
    c.configure(pack.string());
    check(c.indexed()==3,"unrelated external pack filenames were not indexed");
    for (const auto *s:{&f.a,&f.b}) {

        const auto image=c.lookup_native(s->request,s->texture);
        check(!image,"incompatible filename selected an unrelated replacement");
        std::string key="previous-key";
        check(!c.lookup_native(s->request,s->texture,&key) && key==(s==&f.a?f.ka:f.kb),"diagnostic lookup skipped or reused an incomplete/stale content key");
    }

    SnapshotStatus status;
    const auto original=c.snapshot_native(f.b.request,f.b.texture,&status);
    check(original &&
          status==SnapshotStatus::ready &&
          original->source.layer==OverrideLayer::none &&
          original->pixels.front()==0x5c5b5a59u,"filename miss did not leave the original native snapshot available");

    // Refresh the index without changing the owned source image. Old TCC and a
    // case-insensitive extension must not mask a real filename candidate.
    const auto old_name=f.kb.substr(0,f.kb.size()-8)+"00004880.DDS";
    const auto matching_pack=root/"matching-pack";
    save(matching_pack/"replacements"/old_name,dds(0x71));
    c.configure(matching_pack.string());
    const auto a=std::make_shared<const owned::Texture>(f.a.texture);
    const auto b=std::make_shared<const owned::Texture>(f.b.texture);
    check(!c.lookup_native(f.a.request,a) && !c.lookup_native(f.a.request,a),
          "same-shaped World texture must miss the unrelated DDS");
    const auto exact=c.lookup_native(f.b.request,b);
    check(exact && exact->key==f.kb && exact->blocks[0]==0x71,"matching normalized filename no longer selected its exact DDS");
    c.configure(f.hd.string());
    const auto refreshed=c.lookup_native(f.a.request,a);
    check(refreshed && refreshed->key==f.ka,"pack change retained a World texture miss");
    c.configure(pack.string());
    check(!c.lookup_native(f.b.request,f.b.texture),"reconfigure retained an obsolete candidate signature");
}
void dds_stream(const Path &root) {
    Fixture f(root);Consumer c;
    const auto path=f.hd/(f.ka+".dds");
    const auto file_image=[&](const Bytes &bytes) {
        save(path,bytes); c.configure(f.hd.string());
        return c.lookup_native(f.a.request,f.a.texture);
    };
    for (const bool dx10:{false,true}) for (const unsigned format:{1u,2u,3u}) {
        for (const auto dims:{std::array<unsigned,3>{1,1,1},
                             std::array<unsigned,3>{7,5,0},
                             std::array<unsigned,3>{7,5,3},
                             std::array<unsigned,3>{31,17,5}}) {
            const auto bytes=dds_levels(dims[0],dims[1],format,dims[2],dx10);
            const auto oracle=parse_dds(bytes);const auto actual=file_image(bytes);
            check(actual && actual->width==dims[0] && actual->height==dims[1] && actual->format==format,"streamed DDS changed base-level shape/format");
            const auto words=((dims[0]+3)/4)*((dims[1]+3)/4)*(format==1?2u:4u);
            check(actual->blocks.size()==words && actual->blocks==oracle.blocks,"streamed DDS did not preserve exactly the parsed base level");
            for (std::size_t i=0;i<words;++i)
                check(actual->blocks[i]==0x12340000u+i,"streamed DDS read the wrong payload offset/mip");
            check(actual->key==f.ka && actual->source.path==path,"streamed DDS lost exact key/provenance or successful cache admission");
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
                check(memory.blocks==oracle.blocks &&
                      file &&
                      file->blocks==oracle.blocks &&
                      file->width==oracle.width &&
                      file->height==oracle.height &&
                      file->format==oracle.format,"advisory DDS flags rejected or changed an otherwise exact payload");
            }
            auto omitted=bytes;
            put(omitted,8,0x80006);put(omitted,108,0);
            const auto file=file_image(omitted);
            check(parse_dds(omitted).blocks==oracle.blocks && file && file->blocks==oracle.blocks,"combined omitted DDS hints changed base-level admission");
        }
    }
    const auto rejected=[&](const Bytes &bytes) {
        bool memory_refused=false;
        try { (void)parse_dds(bytes); } catch (const std::exception &) { memory_refused=true; }
        check(memory_refused,"malformed fixture was accepted by memory parser");
        check(!file_image(bytes),"malformed/truncated streamed DDS published an image");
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
    save(path,dds(0x11));c.configure(f.hd.string());
    std::filesystem::resize_file(path,(128u<<20)+1u);
    check(!c.lookup_native(f.a.request,f.a.texture),"unbounded DDS intake accepted an oversize file");
    save(path,dds(0x11));c.configure(f.hd.string());
    std::filesystem::remove(path);
    check(!c.lookup_native(f.a.request,f.a.texture),"missing configured DDS published an image");
}
void intake(const Path &root) {
    Fixture f(root);Consumer c;
    const auto target=f.ru/(f.ka+".dds");
    for (const bool dx10:{false,true}) for (unsigned format:{1u,2u,3u}) {
        const auto bytes=mip_dds(17,9,format,dx10);
        save(target,bytes);c.configure(f.hd.string(),f.ru.string());
        const auto image=selected(c,f.a);
        check(image && image->width==17 && image->height==9 && image->format==format &&
              image->source.layer==OverrideLayer::localization,"file reader changed selected shape, format or layer");
        const std::size_t header=dx10?148:128,words=((17+3)/4)*((9+3)/4)*(format==1?2:4);
        check(image->blocks.size()==words,"file reader included mip tails in the base image");
        for (std::size_t i=0;i<words;++i) {
            std::uint32_t expected=0;
            for (unsigned byte=0;byte<4;++byte) expected|=std::uint32_t(bytes[header+4*i+byte])<<(8*byte);
            check(image->blocks[i]==expected,"file reader changed base payload bytes");
        }
        std::filesystem::remove(target);
        check(equivalent(selected(c,f.a),image),"resident image depended on a later file read");
    }
    const auto large=mip_dds(1024,1024);constexpr std::size_t base=1024u*1024u;
    save(target,large);c.configure(f.hd.string(),f.ru.string());
    std::shared_ptr<const Image> image;
    {
        intake_probe::Scope measure(base);image=c.lookup_native(f.a.request,f.a.texture);
        check(image && intake_probe::largest<=base+(64u<<10),"DDS intake allocated an unbounded whole mip chain");
    }
    check(image->blocks.size()*4==base && image->blocks==parse_dds(large).blocks,"large replacement changed its base payload");
    Consumer small(base-1);small.configure(f.hd.string(),f.ru.string());
    check(!selected(small,f.a),"oversized replacement exceeded the caller's budget");bounded(small,base-1);
    Consumer pinned(base);pinned.configure(f.hd.string(),f.ru.string());
    auto owner=selected(pinned,f.b);check(owner && owner->blocks[0]==0x12,"pin fixture did not load");
    check(!selected(pinned,f.a) && owner->blocks[0]==0x12,"failed admission damaged a live image");bounded(pinned,base);
    owner.reset();const auto recovered=selected(pinned,f.a);
    check(recovered && recovered->blocks==image->blocks,"pin release failed to admit the pending complete image");
    bounded(pinned,base);

    auto truncated=large;truncated.pop_back();auto trailing=large;trailing.push_back(0);
    auto no_count=large;put(no_count,28,0);auto bad_count=large;put(bad_count,28,12);
    auto bad_linear=large;put(bad_linear,20,1);
    auto bad_color=mip_dds(17,9,3,true);put(bad_color,128,78);
    auto bad_array=mip_dds(17,9,3,true);put(bad_array,140,2);
    auto short_dx10=mip_dds(17,9,3,true);short_dx10.resize(140);
    for (const auto &bytes:{Bytes{1,2,3},truncated,trailing,no_count,bad_count,bad_linear,bad_color,bad_array,short_dx10}) {
        bool refused=false;try {(void)parse_dds(bytes);} catch (const std::exception &) {refused=true;}
        check(refused,"memory reader accepted malformed DDS");
        save(target,bytes);c.configure(f.hd.string(),f.ru.string());
        check(!selected(c,f.a),"file reader accepted malformed data or selected a lower-priority layer");
    }
    save(target,large);std::filesystem::resize_file(target,(128u<<20)+1u);
    c.configure(f.hd.string(),f.ru.string());check(!selected(c,f.a),"oversized input bypassed bounded admission");

    // A changed input cannot invalidate an already returned image. Each
    // malformed future input is independently refused by the real file reader.
    for (const auto extent:{std::uintmax_t(128+base/2),std::uintmax_t(128+base),std::uintmax_t(large.size()+1)}) {
        save(target,large);c.configure(f.hd.string(),f.ru.string());
        const auto resident=selected(c,f.a);check(bool(resident),"intact admission control failed");
        std::filesystem::resize_file(target,extent);
        c.configure(f.hd.string(),f.ru.string());check(!selected(c,f.a),"changed extent published partial DDS bytes");
        check(resident->blocks==image->blocks,"source mutation changed a previously returned image");
    }
    save(target,large);c.configure(f.hd.string(),f.ru.string());
    check(equivalent(selected(c,f.a),image),"corrected input could not recover after reconfiguration");
}
void allocation(const Path &root) {
    Fixture f(root);save(f.ru/(f.kc+".dds"),dds(0x33,8));
    const auto prepare=[&](Consumer &consumer,bool populated) {
        save(f.ru/(f.ka+".dds"),dds(0x31));save(f.fix/(f.kb+".dds"),dds(0x22));
        consumer.configure(f.hd.string(),f.ru.string(),f.fix.string());
        if (populated) {
            verify(consumer,f.a,0x31,OverrideLayer::localization);
            verify(consumer,f.b,0x22,OverrideLayer::native_fix);
            // If a failed admission discards these images, re-reading their
            // absent inputs cannot conceal the lost usable results.
            std::filesystem::remove(f.ru/(f.ka+".dds"));std::filesystem::remove(f.fix/(f.kb+".dds"));
        }

    };
    for (const bool populated:{false,true}) {
        std::size_t allocations=0;
        {
            Consumer consumer(64);prepare(consumer,populated);
            std::shared_ptr<const Image> image;
            {cache_probe::Scope observe(0);image=consumer.lookup_native(f.c.request,f.c.texture);allocations=cache_probe::calls;}
            check(image && image->blocks[0]==0x33 && allocations>0,"allocation control did not produce the selected image");bounded(consumer,64);
        }
        for (std::size_t failure=1;failure<=allocations;++failure) {
            Consumer consumer(64);prepare(consumer,populated);
            std::shared_ptr<const Image> image;bool injected=false;
            {
                cache_probe::Scope inject(failure);
                try {image=consumer.lookup_native(f.c.request,f.c.texture);} catch (const std::bad_alloc &) {}
                injected=cache_probe::failed;
            }
            check(injected,"allocation failure sweep missed its controlled dependency");
            if (!image && populated) {
                verify(consumer,f.a,0x31,OverrideLayer::localization);
                verify(consumer,f.b,0x22,OverrideLayer::native_fix);
            }
            if (!image) image=selected(consumer,f.c);
            if (!image) std::fprintf(stderr,"failed allocation recovery: populated=%u point=%zu\n",unsigned(populated),failure);
            check(image && image->blocks[0]==0x33 && image->source.layer==OverrideLayer::localization,
                  "transient allocation failure poisoned later texture admission");
            bounded(consumer,64);
        }
        std::printf("DDS_CACHE_ALLOCATION populated=%u fault_points=%zu CPU_ONLY\n",unsigned(populated),allocations);
    }
}
}
int main(int argc,char **argv) {
    try {
        check(argc==3,"test case and isolated fixture root required");
        const std::string mode=argv[1];const Path root=argv[2];
        if (mode=="precedence") precedence(root);
        else if (mode=="source-publications") source_publications(root);
        else if (mode=="native-owned") native_owned(root);
        else if (mode=="native-working-set") native_working_set(root);
        else if (mode=="native-snapshots") native_snapshots(root);
        else if (mode=="localization-bank") localization_bank(root);
        else if (mode=="localization-startup") localization_startup(root);
        else if (mode=="localization-aliases") localization_aliases(root);
        else if (mode=="payload-layers") payload_layers(root,false);
        else if (mode=="payload-background") payload_layers(root,true);
        else if (mode=="payload-eviction") payload_eviction(root);
        else if (mode=="background") background(root);
        else if (mode=="background-pressure") background_pressure(root);
        else if (mode=="retry-io") retry_io(root);
        else if (mode=="corrupt") corrupt(root);
        else if (mode=="pressure") pressure(root);
        else if (mode=="palette") palette(root);
        else if (mode=="validation") validation(root);
        else if (mode=="descriptors") descriptors(root);
        else if (mode=="filename-filter") filename_filter(root);
        else if (mode=="dds-stream") dds_stream(root);
        else if (mode=="intake") intake(root);
        else if (mode=="allocation") allocation(root);
        else throw std::runtime_error("unknown test case");
        std::printf("TEXTURE_OVERRIDES PASS case=%s checks=%u real_gpu=NOT_RUN real_assets=NOT_RUN\n",mode.c_str(),checks);
        return 0;
    } catch (const std::exception &e) { std::fprintf(stderr,"TEXTURE_OVERRIDES FAIL: %s\n",e.what());return 1; }
}
