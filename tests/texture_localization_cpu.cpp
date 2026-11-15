// Controlled fixtures through the existing real upload/CLUT/hash/planner owner.
// Not real game keys, translated artwork, GPU execution or opening coverage.
#include "texture_localization_hd_helpers.hpp"

namespace localization_test {
using namespace hdtest;
void configure(const std::filesystem::path &hd, const std::filesystem::path &ru) {
    g_hd.configure(hd.empty()?"":hd.string(),ru.empty()?"":ru.string());
}
void fixture(const std::filesystem::path &root) {
    const auto hd=root/"external",ru=root/"localization/ru-opening/textures";
    std::filesystem::create_directories(hd);std::filesystem::create_directories(ru);
    save(ru/"1-2-00000893.dds",dds(16,16));
    // Learn only the ACTUAL upload+historical CLUT content key, with independent oracle.
    auto s=source(PSMT8,5,4);configure({},ru);feed_source(s);
    std::string key;g_hd.lookup(s.request,&key);check(key==expected(s),"real source/CLUT exact key changed");
    auto russian=dds(128,64),japanese=dds(128,64);put32(japanese,128,0x00000040);
    put32(russian,80,5); // legal legacy FOURCC | ALPHAPIXELS, unchanged 0x5 fix
    check(at1::hd::parse_dds(russian).format==3,"DDPF 0x5 regression");
    save(ru/(key+".dds"),russian);save(hd/(key+".dds"),japanese);
    auto image=[&]{return g_hd.lookup(s.request);};
    auto verify=[&](std::uint32_t first){auto im=image();check(im && im->blocks[0]==first,"wrong locale/HD bytes selected");};
    configure({},{});feed_source(s);check(!g_hd.enabled() && !image(),"JP/noHD lane activated replacement");
    configure(hd,{});feed_source(s);verify(0x40); // JP+HD unchanged
    configure({},ru);feed_source(s);verify(0x68880080); // RU works WITHOUT external HD
    auto im=image();check((at1::hd::decode_texel(*im,0,0)>>24)==128,"raw PS2 opaque alpha changed");im.reset();
    configure(hd,ru);feed_source(s);verify(0x68880080); // locale exact key has priority
    check(g_hd.indexed()==2,"cross-lane same key counted twice");
    // A different uploaded source cannot reuse the label at the same address.
    auto other=s;other.bytes[0]^=7;feed_source(other);std::string otherkey;g_hd.lookup(other.request,&otherkey);
    check(otherkey!=key && !g_hd.lookup(other.request),"TBP/source-byte alias selected Russian label");
    save(hd/(otherkey+".dds"),japanese);configure(hd,ru);feed_source(other);
    auto fallback=g_hd.lookup(other.request);check(fallback && fallback->blocks[0]==0x40,"unmapped locale key lost optional HD fallback");fallback.reset();
    // Malformed locale HIT goes native, not back to an untranslated HD label.
    save(ru/(key+".dds"),Bytes{0,1,2});configure(hd,ru);feed_source(s);
    check(!image() && g_hd.stats().bad_dds==1,"malformed locale hit used HD or corrupt data");
    check(!image() && g_hd.stats().bad_dds==1,"malformed DDS reread without bound");
    save(ru/(key+".dds"),russian);configure({},ru);feed_source(s);verify(0x68880080);
    // Palette history must remain part of the key, never latest-global-palette substitution.
    const auto old=s.request;
    auto pal=state(PSMCT32,1024,1,0,0,16,16);feed(pal,bytes(1024,118));load_clut(s.request.tex0,0);finish();
    auto newer=s.request;newer.slot=g_clut_slot;
    check(!g_hd.lookup(newer),"different CLUT reused Russian key");check(bool(g_hd.lookup(old)),"historical CLUT lost locale replacement");
    g_hd.invalidate(256ull*256,256ull*256+8192);check(!image(),"GPU-unknown source admitted locale");
    feed_source(s);verify(0x68880080);g_hd.reset();check(!image(),"state reset retained locale source validity");
    feed_source(s);
    auto mip=s.request;mip.mipmapped=true;check(!g_hd.lookup(mip),"unsupported game mip context used locale");

    // Real planner/immutable submit arena, same-key lane switch and lifetime.
    State st{};st.ctx[0].tex0=s.request.tex0;st.texa=s.request.texa;
    std::uint32_t w[kSetupWords];make_setup(st,0x110,w);
    reset_batch();g_batch.setups.assign(w,w+kSetupWords);g_batch.hd={s.request};
    g_batch.fbp=0;g_batch.fbw=1;g_batch.fpsm=0;g_batch.minx=g_batch.miny=0;g_batch.maxx=g_batch.maxy=7;
    std::uint32_t prim[kPrimWords]={};g_batch.prims.append(prim,kPrimWords);
    const auto first=plan_hd(1);check(first!=~0u,"RU noHD failed real planner");
    const auto at=g_arena.data()[first];const auto serial=g_serial;
    check(g_arena.data()[at]==0x68880080 && g_arena.data()[first+7]==3,"arena metadata/payload format changed");
    const auto before=g_hd_submit_bytes;const auto twice=plan_hd(1);
    check(g_arena.data()[twice]==at && before==g_hd_submit_bytes,"same generation did not dedup");
    configure(hd,{});check(plan_hd(1)==~0u,"reconfigure retained source certification");
    // Restore via the same upload path without submitting: plan old and new in one serial.
    const std::uint32_t tex[11]={256,2,PSMT8,0,0,32,0,512,0,0,8};
    const std::uint32_t p[11]={1024,1,PSMCT32,0,0,16,0,256,0,0,32};
    const std::uint32_t clut[10]={0,s.request.slot,1024,PSMCT32,0,0,1,0,0,0};
    g_hd.upload(tex,s.bytes);g_hd.upload(p,bytes(1024,17));g_hd.palette_load(clut);
    const auto switched=plan_hd(1);check(switched!=~0u && g_serial==serial,"same-submit reconfigure fixture invalid");
    const auto at2=g_arena.data()[switched];
    check(at2!=at && g_arena.data()[at2]==0x40 && g_arena.data()[at]==0x68880080,"same-key reconfigure aliased/rewrote in-flight locale payload");
    check(g_hd_submit_bytes==before+japanese.size()-128,"generation switch reset submit budget");
    configure({},{});check(plan_hd(1)==~0u && g_arena.data()[at]==0x68880080,"disable rewrote queued locale payload");
    reset_batch();

    auto rejected=[&](const std::filesystem::path &h,const std::filesystem::path &r){
        bool bad=false;try{configure(h,r);}catch(const std::exception&){bad=true;}
        check(bad && !g_hd.enabled() && !g_hd.indexed(),"bad config left half-config active");
    };
    rejected({},"relative");rejected(hd,root/"missing");
    const auto empty=root/"empty";std::filesystem::create_directories(empty);rejected({},empty);
    const auto dup=ru/"duplicate";std::filesystem::create_directories(dup);save(dup/(key+".DDS"),russian);
    rejected(hd,ru);std::filesystem::remove_all(dup);
    std::filesystem::create_directory_symlink(ru,root/"linked");rejected({},root/"linked");
    std::filesystem::create_symlink(hd/(key+".dds"),ru/"linked.dds");rejected({},ru);
    std::filesystem::remove(ru/"linked.dds");
    // Shared manifest may sit outside (or accidentally inside): never indexed as a key.
    save(ru/"texture-localization.json",Bytes{'{','}'});configure({},ru);check(g_hd.indexed()==2,"JSON treated as replacement");
    configure({},{});
    std::printf("TEXTURE_LOCALIZATION_CPU PASS checks=%d controlled_keys=2 real_gpu=NOT_RUN real_labels=NOT_RUN\n",fake::checks);
}
}
int main(int argc,char **argv) {
    try {fake::check(argc==2,"owned fixture path required");fake::init();localization_test::fixture(argv[1]);return 0;}
    catch(const std::exception &e){std::fprintf(stderr,"TEXTURE_LOCALIZATION_CPU FAIL %s\n",e.what());return 1;}
}
