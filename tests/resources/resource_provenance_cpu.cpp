// Real Package/Session -> real native upload/CLUT -> real draw planner.
// The allocator completion and WGPU API are controlled CPU boundaries. Original
// game GIF producer, raster pixels and a live scene are deliberately NOT claimed.
#define main upload_fixture_main
#include "../gpu_upload_batch_cpu.cpp"
#undef main
#include "at1_native_resources.hpp"
#include "ps2/memory.hpp"
#include <fstream>
#include <iostream>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false; std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char *) { fake::forbidden(); }
std::uint32_t slow_ld32(std::uint32_t) { fake::forbidden(); return 0; }
void slow_st32(std::uint32_t,std::uint32_t) { fake::forbidden(); }
}
using namespace ps2::at1_native_resources;
#include "source_provenance_cases.hpp"
namespace {
using namespace fake;
using namespace ps2::gs::gpu;
using Status=at1::hd::SourceMatch::Status;
using Bytes=std::vector<std::uint8_t>;
Bytes read(const std::filesystem::path &path) {
    std::ifstream f(path,std::ios::binary);
    check(bool(f),"missing package"); return {(std::istreambuf_iterator<char>(f)),{}};
}
std::uint32_t u16(const Bytes &b,std::size_t p) { return b.at(p)|(std::uint32_t(b.at(p+1))<<8); }
std::uint32_t u32(const Bytes &b,std::size_t p) { return u16(b,p)|(u16(b,p+2)<<16); }
Bytes guest_copy(Session &session,const Asset &asset) {
    constexpr std::uint32_t name=0x200000,out=0x200100,sp=0x1800000,dest=0x1000000,caller=0x102000;
    std::memcpy(ps2::g_ram+name,asset.logical_name.c_str(),asset.logical_name.size()+1);
    for (const auto &w:kResourceLoader.words) ps2::st32(w.address,w.instruction);
    ps2::Cpu cpu{}; cpu.r[4].w[0]=name;cpu.r[5].w[0]=out;cpu.r[29].w[0]=sp;cpu.r[31].w[0]=caller;
    check(session.prepare(cpu)==asset.decoded_size,"source loader prepare");
    cpu.r[29].w[0]-=kResourceLoader.frame_bytes;
    cpu.r[17].w[0]=name;cpu.r[18].w[0]=out;cpu.r[2].w[0]=dest;
    ps2::st32(cpu.r[29].w[0]+kResourceLoader.saved_caller_offset,caller);
    check(session.finish(cpu),"source loader finish");
    return {ps2::g_ram+dest,ps2::g_ram+dest+asset.decoded_size};
}
at1::hd::Request upload(const Bytes &b,unsigned bp=256,unsigned cbp=4096) {
    const auto header=u16(b,28), image=u32(b,24), clut=u32(b,20), w=u16(b,36),h=u16(b,38);
    auto tex0=std::uint64_t(u32(b,40))|(std::uint64_t(u32(b,44))<<32);
    tex0=(tex0&~(16383ull|(16383ull<<37)))|bp|(std::uint64_t(cbp)<<37);
    const auto psm=unsigned((tex0>>20)&63),bw=(w+63)/64;
    // Fixture chooses a non-aliasing pitch. In particular HYM source TEX0 has
    // TBW=0; its actual guest upload pitch has NOT been observed here.
    tex0=(tex0&~(63ull<<14))|(std::uint64_t(bw)<<14);
    feed(state(psm,bp,bw,0,0,w,h),{b.begin()+16+header,b.begin()+16+header+image},true);
    if (clut) {
        const bool eight=psm==PSMT8;
        feed(state(PSMCT32,cbp,1,0,0,eight?16:8,eight?16:2),
             {b.begin()+16+header+image,b.begin()+16+header+image+clut},true);
        load_clut(tex0,0);
    }
    finish();
    return {tex0,0x8000000080ull,0,g_clut_slot,false};
}
void plan(const at1::hd::Request &r,bool matched,bool replaced=false,bool feedback=false) {
    reset_batch();
    ps2::gs::State st{};st.ctx[0].tex0=r.tex0;st.texa=r.texa;
    std::uint32_t setup[kSetupWords];make_setup(st,0x110,setup);
    g_batch.setups.assign(setup,setup+kSetupWords);g_batch.hd={r};
    g_batch.fbp=feedback?unsigned(r.tex0&16383):0;g_batch.fbw=1;g_batch.fpsm=0;g_batch.zwrite=false;
    g_batch.minx=g_batch.miny=0;g_batch.maxx=g_batch.maxy=7;
    std::uint32_t prim[kPrimWords]={};g_batch.prims.append(prim,kPrimWords);
    const auto before=g_source_draws;
    const auto hd_draws=g_hd.stats().draw;
    const auto at=plan_hd(1);
    check((at!=~0u)==replaced,"real planner source replacement/fallback mismatch");
    check(g_source_draws[matched?1:0]==before[matched?1:0]+1,"real planner did not consume source result");
    check(g_hd.stats().draw==hd_draws+(replaced?1:0),"source diagnostics changed replacement draw count");
    if (replaced) check(g_arena.data()[at+1]==(1u<<((r.tex0>>26)&15)),"source DDS never reached immutable arena draw");
    reset_batch();
}
void save(const std::filesystem::path &path,const Bytes &bytes) {
    std::ofstream f(path,std::ios::binary);f.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    check(bool(f),"private DDS fixture write");
}
Bytes dds(unsigned width,unsigned height) {
    Bytes b(128+((width+3)/4)*((height+3)/4)*8);
    const auto put=[&](unsigned at,std::uint32_t v) { for (unsigned k=0;k<4;++k) b[at+k]=std::uint8_t(v>>(k*8)); };
    put(0,0x20534444);put(4,124);put(8,0x81007);put(12,height);put(16,width);put(20,unsigned(b.size()-128));
    put(76,32);put(80,4);put(84,0x31545844);put(108,0x1000);
    for (unsigned at=128;at<b.size();at+=8) put(at,0x07e0f800);
    return b;
}
void source_override(const std::filesystem::path &dir,const Bytes &bytes,const at1::hd::Request &request,
                     const std::shared_ptr<const at1::resources::SourceCatalog> &catalog) {
    const auto source=g_hd.source_match(request);
    check(source.asset,"missing source for stable-key fixture");
    const auto key="asset-"+source.asset->asset_id.substr(4);
    const auto payload=dds(u16(bytes,36),u16(bytes,38));
    auto hd=dir/"hd",locale=dir/"locale",only=dir/"source-only",fixes=dir/"fixes";
    std::filesystem::create_directories(hd);std::filesystem::create_directories(locale);std::filesystem::create_directories(only);
    std::filesystem::create_directories(fixes);save(fixes/(key+".dds"),payload);
    check(at1::hd::normalize_name(key+".DDS")==key && at1::hd::normalize_name(key+"0.dds").empty(),"source filename bounds/normalization");
    save(hd/"1-00000000.dds",payload);
    g_hd.configure(hd.string());const auto coherent=upload(bytes);
    std::string gskey;g_hd.lookup(coherent,&gskey);check(!gskey.empty(),"missing GS key for dual-key priority test");
    save(hd/(gskey+".dds"),payload);save(locale/(key+".dds"),payload);save(only/(key+".dds"),payload);
    g_hd.configure(hd.string(),locale.string());auto r=upload(bytes);
    auto image=g_hd.lookup(r);
    check(image && image->key==key && image->source.layer==at1::hd::OverrideLayer::localization,
          "GS-key HD displaced source-key Russian artwork");
    plan(r,true,true);
    plan(r,false,false,true); // same-batch framebuffer feedback keeps original GS
    // Higher-priority corrupt source entry must not become lower-priority HD.
    save(locale/(key+".dds"),Bytes(128));g_hd.configure(hd.string(),locale.string());r=upload(bytes);
    check(!g_hd.lookup(r) && g_hd.stats().bad_dds==1,"corrupt source-key locale fell through to GS-key HD");
    plan(r,true,false);
    save(locale/(key+".dds"),payload);save(locale/(gskey+".dds"),payload);
    g_hd.configure(only.string(),locale.string());r=upload(bytes);image=g_hd.lookup(r);
    check(image && image->key==gskey && image->source.layer==at1::hd::OverrideLayer::localization,
          "source-key HD displaced Russian exact-key/tie selection");
    g_hd.configure(hd.string(),{},fixes.string());r=upload(bytes);image=g_hd.lookup(r);
    check(image && image->source.layer==at1::hd::OverrideLayer::native_fix,"source-key fix lost to GS-key HD");
    g_hd.configure(only.string());r=upload(bytes);image=g_hd.lookup(r);
    check(image && image->key==key && image->source.layer==at1::hd::OverrideLayer::user_hd,"source-key standalone lookup failed");
    // A different VRAM allocation and transfer pitch retain source identity and
    // reuse immutable DDS bytes. No TBP/CBP/texture-number aliases are authored.
    const auto relocated=upload(bytes,768,5120);
    at1::hd::SourceMatch observed;
    check(g_hd.lookup_observed(relocated,observed)==image && observed.status==at1::hd::SourceMatch::Status::unique_package_content,
          "combined draw lookup lost source identity or immutable DDS");
    auto duplicate=std::make_shared<at1::resources::SourceCatalog>(*catalog);
    duplicate->assets.push_back(*source.asset);duplicate->assets.back().asset_id="at1:"+std::string(64,'0');
    g_hd.bind_sources(duplicate);
    check(!g_hd.lookup_observed(relocated,observed) && observed.status==at1::hd::SourceMatch::Status::ambiguous,
          "ambiguous source used a cached source-id replacement");
    g_hd.bind_sources(catalog);
    const std::uint32_t unknown[11]={0,1,0x3f,0,0,1,0,1,0,0,32};
    g_hd.upload(unknown,Bytes(4));
    check(!g_hd.lookup(relocated),"unknown GS upload certified original source content");
    auto restored=upload(bytes);
    const std::uint32_t unknown_copy[8]={256,1,0x3f,0,0,1,1,0},destination[8]={256,1,0,0,0,1,1,0};
    g_hd.local_copy(unknown_copy,destination);
    check(!g_hd.lookup(restored),"unknown local copy certified original content");
    restored=upload(bytes);
    const std::uint32_t unknown_clut[10]={restored.slot,restored.slot,4096,0x3f,0,0,0,0,0,0};
    g_hd.palette_load(unknown_clut);
    check(!g_hd.lookup(restored),"unknown CLUT load certified original content");
    auto changed=bytes;changed[64]^=1;r=upload(changed);
    check(!g_hd.lookup(r),"different original pixels reused source-id replacement");
    g_hd.configure("");upload(bytes); // no HD file is left active for remaining cases
    std::cout<<"SOURCE_OVERRIDE PASS source_key="<<key<<" relocation=exact locale_priority=preserved corrupt=GS_fallback\n";
}
void automatic_source_key(const std::filesystem::path &dir) {
    const auto &test=source_cases[0];
    Package package;Session session;std::string error;
    check(package.load(read(dir/test.file),error,test.binding),"automatic fixture package");
    check(session.configure(dir/test.file,kElfSha256,error,test.binding),"automatic fixture session");
    g_hd.configure("");hd_bind_sources();
    check(!g_hd.tracking(),"ordinary no-pack run created a source shadow");
    const auto &asset=package.assets().front();const auto bytes=guest_copy(session,asset);
    const auto only=dir/"automatic-source-key";std::filesystem::create_directories(only);
    const auto key="asset-"+asset.asset_id.substr(4);
    save(only/(key+".dds"),dds(u16(bytes,36),u16(bytes,38)));
    g_hd.configure(only.string());const auto request=upload(bytes);
    const auto image=g_hd.lookup(request);
    check(image && image->key==key,"source naming required diagnostic trace environment");
    plan(request,true,true);
    g_hd.configure("");hd_bind_sources();
    check(!g_hd.tracking(),"disabled source-key configuration retained active tracking");
    std::cout<<"SOURCE_AUTOMATIC PASS checks="<<fake::checks<<" trace=0 default_no_pack_shadow=0\n";
}
void battle_material_arming() {
    namespace material = at1::battle_materials;
    const auto sources = std::make_shared<const at1::resources::SourceCatalog>();
    check(!g_hd.tracking(), "battle-only fixture has an external texture observer");
    for (bool localized : {false, true}) {
        material::active = localized;
        std::atomic_store(&material::sources, sources);
        material::battle_resource_served = false;
        hd_bind_sources();
        check(!g_battle_probe.tracking() && !hd_material_tracking(),
              "battle observer armed before resource delivery");

        // Stock native battle numbers authenticate the same image and palette
        // uploads in either language. Localized materials have their own gate.
        material::battle_resource_served = true;
        hd_bind_sources();
        check(g_battle_probe.tracking() && hd_tracking(),
              "delivered battle resource did not arm the stock upload observer");
        check(hd_material_tracking() == localized,
              "battle upload observer changed localized material planning policy");
        hd_bind_sources();
        check(g_battle_probe.tracking(), "subsequent battle draws lost the upload observer");

        std::atomic_store(&material::sources, std::shared_ptr<const at1::resources::SourceCatalog>{});
        hd_bind_sources();
        check(!g_battle_probe.tracking() && !hd_material_tracking(),
              "missing authenticated resources retained battle tracking");
    }
    material::active = false;
    material::battle_resource_served = false;
}
void direct_color(const std::filesystem::path &dir) {
    const auto &test=source_cases[0];
    auto blob=read(dir/test.file);
    Package package;Session session;std::string error;
    check(package.load_owned(std::move(blob),error,test.binding),"owned package load");
    const auto catalog=package.source_catalog();
    check(catalog && catalog->assets.size()==package.assets().size(),"admitted resource catalog missing assets");
    check(session.configure(dir/test.file,kElfSha256,error,test.binding),"direct-color source session");
    for (const auto &asset:package.assets()) {
        const auto bytes=guest_copy(session,asset);
        const auto psm=unsigned((u32(bytes,40)>>20)&63);
        const auto key="asset-"+asset.asset_id.substr(4);
        const auto home=dir/("direct-"+std::to_string(psm));
        const auto hd=home/"hd",locale=home/"locale",fixes=home/"fixes";
        for (const auto &root:{hd,locale,fixes}) {
            std::filesystem::create_directories(root);
            save(root/(key+".dds"),dds(u16(bytes,36),u16(bytes,38)));
        }
        g_hd.configure(hd.string(),locale.string(),fixes.string());
        auto request=upload(bytes);
        check(g_hd.source_match(request).status==Status::unique_package_content,"direct-color source not matched");
        std::string gskey;
        auto image=g_hd.lookup(request,&gskey);
        check((psm==0)==!gskey.empty(),"direct-color intake invented a compatible GS key");
        check(image && image->key==key && image->source.layer==at1::hd::OverrideLayer::localization,
              "source-only direct color failed locale priority");
        plan(request,true,true);
        plan(request,false,false,true);
        const auto reads=g_hd.stats().dds_read_bytes;
        request=upload(bytes,768,5120);
        check(g_hd.lookup(request)==image && g_hd.stats().load==1 && g_hd.stats().dds_read_bytes==reads,
              "relocated direct-color source reread DDS");
        if (psm==2 || psm==10) {
            auto remapped=bytes;
            const auto tex0=u32(bytes,40)^(8u<<20); // CT16 <-> CT16S physical layout
            for (unsigned k=0;k<4;++k) remapped[40+k]=std::uint8_t(tex0>>(k*8));
            const auto alternate=upload(remapped,1024,5120);
            check(g_hd.lookup(alternate)==image && g_hd.stats().dds_read_bytes==reads,
                  "CT16/CT16S remapping changed logical source identity or reread DDS");
        }
        // CT24 may share VRAM with independent high-byte uploads. Their value
        // and validity cannot become an invented part of its source identity.
        if (psm==1) {
            feed(state(PSMT8H,768,1,0,0,32,16),Bytes(32*16,0xa7),true);finish();
            check(g_hd.lookup(request)==image,"CT24 source consumed unrelated high8 upload");
            const auto first=hd_locate(psm,768,1,0,0);
            g_hd.invalidate(std::uint64_t(first.word)*4,std::uint64_t(first.word)*4+4,0xff000000u);
            check(g_hd.lookup(request)==image,"CT24 source required high8 validity");
        }
        auto duplicate=std::make_shared<at1::resources::SourceCatalog>(*std::atomic_load(&at1::resources::source_catalog));
        duplicate->assets.push_back(*g_hd.source_match(request).asset);
        duplicate->assets.back().asset_id="at1:"+std::string(64,'0');
        // Disable trace rebinding only by checking Consumer directly; the real
        // planner receives the authoritative boot snapshot again at its seam.
        g_hd.bind_sources(duplicate);
        check(g_hd.source_match(request).status==Status::ambiguous && !g_hd.lookup(request),
              "ambiguous direct-color content used cached replacement");
        hd_bind_sources();
        auto changed=bytes;changed.back()^=0x80;request=upload(changed);
        check(!g_hd.lookup(request),"changed direct-color bits retained replacement");
        request=upload(bytes);
        auto mip=request;mip.mipmapped=true;
        auto crop=request;crop.clamp=2ull|(1ull<<4)|(2ull<<14);
        check(!g_hd.lookup(mip) && !g_hd.lookup(crop),"direct-color source bypassed crop/mip refusal");
        const auto last=hd_locate(psm,256,1,31,15);
        g_hd.invalidate(std::uint64_t(last.word)*4,std::uint64_t(last.word)*4+4,last.mask<<last.shift);
        check(!g_hd.lookup(request),"unknown direct-color last pixel retained cached source replacement");
        g_hd.reset();
        check(!g_hd.lookup(request),"reset retained direct-color source evidence");
        request=upload(bytes);check(g_hd.lookup(request)==image,"reset destroyed reusable immutable DDS");
        // Corrupt selected RU must return GS, never valid fix/HD underneath.
        save(locale/(key+".dds"),Bytes(128));
        g_hd.configure(hd.string(),locale.string(),fixes.string());request=upload(bytes);
        check(!g_hd.lookup(request) && g_hd.stats().bad_dds==1,"corrupt direct-color locale fell through");
        plan(request,true,false);
        g_hd.configure(hd.string(),{},fixes.string());request=upload(bytes);image=g_hd.lookup(request);
        check(image && image->source.layer==at1::hd::OverrideLayer::native_fix,"direct-color fix priority lost");
        g_hd.configure(hd.string());request=upload(bytes);image=g_hd.lookup(request);
        check(image && image->source.layer==at1::hd::OverrideLayer::user_hd,"direct-color HD fallback lost");
        std::cout<<"DIRECT_COLOR psm="<<psm<<" source_key=exact legacy_hash="<<(psm==0?"supported":"unsupported")<<'\n';
    }
    auto bad=read(dir/test.file);bad.back()^=1;
    check(!package.load_owned(std::move(bad),error,test.binding) && !package.ready() && !package.source_catalog(),
          "failed owned admission retained catalog");
    check(catalog->assets[0].tim2.size()>64,"old immutable snapshot did not survive package reload");
    std::cout<<"DIRECT_COLOR_SOURCE PASS checks="<<fake::checks<<" gpu=FAKE_API live_draw=NOT_OBSERVED\n";
}
void cases(const std::filesystem::path &dir,const std::filesystem::path &font) {
    std::string error;
    for (const auto &test:source_cases) {
        const auto path=test.file[0]=='/'?std::filesystem::path(test.file):dir/test.file;
        Package package;
        check(package.load(read(path),error,test.binding),error.c_str());
        auto catalog=package.source_catalog();
        check(catalog && catalog->assets.size()==package.assets().size(),"source metadata lost in package");
        check(catalog->root_ordinal==test.binding.root_ordinal && catalog->root_sector==test.binding.root_sector &&
              catalog->member_table_offset==test.binding.member_table_offset,"source coordinates lost in catalog");
        for (std::size_t i=0;i<catalog->assets.size();++i) {
            check(catalog->assets[i].asset_id==test.ids[i],"C++ source identity differs from Python canonical source coordinates");
            check(catalog->assets[i].container==test.binding.root_name,"source container lost");
        }
        Session session;
        check(session.configure(path,kElfSha256,error,test.binding),"session source publication failed");
        g_hd.configure("");
        unsigned resolved=0,unknown=0;
        bool override_checked=false;
        for (const auto &asset:package.assets()) {
            auto bytes=guest_copy(session,asset);
            auto request=upload(bytes);
            const auto result=g_hd.source_match(request);
            // AT_FONT3 is a compound 32-colour CLUT; do not guess its palette bank.
            const bool supported=u16(bytes,30)==(bytes[35]==5?256u:bytes[35]==4?16u:0u);
            check(result.status==(supported?Status::unique_package_content:Status::unresolved),"wrong source content evidence");
            if (!supported) { ++unknown;plan(request,false);continue; }
            ++resolved;
            check(result.asset && result.asset->asset_id==asset.asset_id,"wrong original source identity");
            plan(request,true);
            if (!override_checked) {
                source_override(dir/("replacement-"+std::to_string(test.binding.root_ordinal)),bytes,request,catalog);
                request=upload(bytes); // configure intentionally invalidated the earlier CLUT slot
                override_checked=true;
            }
            const auto same=g_hd.source_match(request);
            check(same.asset==result.asset,"memo lost source match");
            auto mip=request;mip.mipmapped=true;
            check(g_hd.source_match(mip).status==Status::unresolved,"unsupported mip inferred");
            auto crop=request;crop.clamp=2ull|(1ull<<4)|(2ull<<14);
            check(g_hd.source_match(crop).status==Status::unresolved,"partial crop inferred");
            // Byte-identical candidates are ambiguous, never first-match wins.
            auto duplicate=std::make_shared<at1::resources::SourceCatalog>(*catalog);
            duplicate->assets.push_back(*result.asset);duplicate->assets.back().asset_id="another-source";
            g_hd.bind_sources(duplicate);
            check(g_hd.source_match(request).status==Status::ambiguous,"duplicate bytes invented an original identity");
            g_hd.bind_sources(catalog);
            // Unknown writes invalidate content evidence; copying unknown data cannot restore it.
            const auto pixel=hd_locate(unsigned((request.tex0>>20)&63),256,unsigned((request.tex0>>14)&63),0,0);
            g_hd.invalidate(std::uint64_t(pixel.word)*4,std::uint64_t(pixel.word)*4+4);
            check(g_hd.source_match(request).status==Status::unresolved,"GPU-unknown write retained identity");
            plan(request,false);
            const auto restored=upload(bytes);
            check(g_hd.source_match(restored).status==Status::unique_package_content,"upload did not restore content proof");
            if (u32(bytes,20)) {
                // CLUT bytes can change in VRAM while an older loaded slot stays valid.
                feed(state(PSMCT32,4096,1,0,0,8,2),Bytes(64,0xa7));finish();
                check(g_hd.source_match(restored).status==Status::unique_package_content,"historical CLUT lost on VRAM write");
                load_clut(restored.tex0,0);finish();auto changed=restored;changed.slot=g_clut_slot;
                check(g_hd.source_match(changed).status==Status::unresolved,"changed CLUT retained original identity");
            }
            g_hd.reset();
            check(g_hd.source_match(request).status==Status::unresolved,"state reset retained source proof");
        }
        std::cout<<"SOURCE_PACKAGE "<<test.file<<" resolved="<<resolved<<" unsupported="<<unknown<<'\n';
        auto missing=test.binding;missing.root_name={};
        Package old;check(old.load(read(path),error,missing) && !old.source_catalog(),"unknown ancestry invented identity");
        check(!session.configure(path,"wrong-elf",error,test.binding) && !std::atomic_load(&at1::resources::source_catalog),"failed boot retained catalog");
    }
    check(!font.empty(),"real font package input missing");
}
}
int main(int argc,char **argv) {
    try { fake::check(argc==3 || argc==4,"fixture dir and font required");fake::init();
        battle_material_arming();
        if (argc==4) {
            if (std::string_view(argv[3])=="--direct-color") direct_color(argv[1]);
            else automatic_source_key(argv[1]);
            return 0;
        }
        cases(argv[1],argv[2]);
        std::cout<<"RESOURCE_PROVENANCE PASS checks="<<fake::checks<<" gpu=FAKE_API pointer_lineage=UNRESOLVED direct2d=NOT_IMPLEMENTED\n";return 0;
    } catch (const std::exception &e) { std::cerr<<e.what()<<'\n';return 1; }
}
