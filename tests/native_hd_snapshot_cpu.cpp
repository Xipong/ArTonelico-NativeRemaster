// Actual Consumer and production GS address tables; fake C API only supplies
// the existing CPU fixture's table initialization. No GPU/window/game/readback.
#define AT1_HD_HELPERS_ONLY
#include "native_hd_cpu.cpp"

namespace snapshot_test {
using namespace hdtest;
using at1::hd::Consumer;
using at1::hd::SnapshotStatus;
using at1::hd::TextureSnapshot;
using Request=at1::hd::Request;
using Pixels=std::vector<std::uint32_t>;

Request request(unsigned psm,unsigned tw,unsigned th,unsigned cpsm=0,unsigned csa=0,unsigned csm=0) {
    return source(psm,tw,th,0,cpsm,csa,csm).request;
}
void upload(Consumer &c,unsigned psm,unsigned bp,unsigned bw,unsigned x,unsigned y,
            unsigned width,const Pixels &pixels) {
    const auto bpp=ps2::gs::gpu::bits_per_pixel(psm);
    Bytes data((pixels.size()*bpp+7)/8);
    for (std::size_t i=0;i<pixels.size();++i) for (unsigned bit=0;bit<bpp;++bit)
        data[(i*bpp+bit)/8]|=std::uint8_t(((pixels[i]>>bit)&1u)<<((i*bpp+bit)%8));
    const std::uint32_t rec[11]={bp,bw,psm,x,y,width,0,unsigned(pixels.size()),0,0,bpp};
    c.upload(rec,data);
}
void texture(Consumer &c,const Request &r,const Pixels &pixels) {
    upload(c,unsigned((r.tex0>>20)&63),unsigned(r.tex0&16383),unsigned((r.tex0>>14)&63),
           0,0,1u<<((r.tex0>>26)&15),pixels);
}
std::shared_ptr<const TextureSnapshot> snap(Consumer &c,const Request &r) {
    SnapshotStatus status=SnapshotStatus::tracking_disabled;
    auto result=c.snapshot(r,&status);
    check(bool(result) && status==SnapshotStatus::ready,"expected a ready owned texture snapshot");
    check(result->pixels.size()==std::size_t(result->width)*result->height,"snapshot extent/payload mismatch");
    return result;
}
void refuses(Consumer &c,const Request &r,SnapshotStatus expected) {
    SnapshotStatus status=SnapshotStatus::ready;
    check(!c.snapshot(r,&status) && status==expected,"wrong texture snapshot refusal");
}
void load_palette(Consumer &c,const Request &r,unsigned before,unsigned after) {
    const auto cpsm=unsigned((r.tex0>>51)&15), csm=unsigned((r.tex0>>55)&1), csa=unsigned((r.tex0>>56)&31);
    const auto psm=unsigned((r.tex0>>20)&63);
    const bool eight=psm==PSMT8 || psm==PSMT8H;
    const std::uint32_t rec[10]={before,after,1024,cpsm,csm,csa,unsigned(eight),8,2,3};
    c.palette_load(rec);
}
void palette(Consumer &c,const Request &r,const Pixels &values) {
    const auto cpsm=unsigned((r.tex0>>51)&15), csm=unsigned((r.tex0>>55)&1);
    if (csm) upload(c,cpsm,1024,8,32,3,unsigned(values.size()),values);
    else if (values.size()==16) upload(c,cpsm,1024,1,0,0,8,values);
    else {
        Pixels swizzled(256);
        for (unsigned k=0;k<256;++k) swizzled[(k&~24u)|((k&8u)<<1)|((k&16u)>>1)]=values[k];
        upload(c,cpsm,1024,1,0,0,16,swizzled);
    }
}
std::uint32_t color16(std::uint32_t value) {
    // Fixture TEXA: TA0=0x55, TA1=0xA1, AEM=1. The GS expands 5 bits with
    // <<3 (248 maximum), and preserves alpha above 0x80.
    const auto alpha=(value&0x8000)?0xa1u:!(value&0x7fff)?0u:0x55u;
    return ((value&31)<<3)|(((value>>5)&31)<<11)|(((value>>10)&31)<<19)|(alpha<<24);
}
void direct() {
    Consumer c(hd_locate);
    auto r=request(PSMCT32,1,1);
    refuses(c,r,SnapshotStatus::tracking_disabled);
    c.enable_original_tracking(true);
    check(c.tracking() && !c.enabled(),"original tracking depends on an HD pack");
    refuses(c,r,SnapshotStatus::unknown_texel);
    const Pixels rgba{0x80808080,0x00112233,0xffeeddcc,0x40abcdef};
    texture(c,r,rgba);
    const auto saved=snap(c,r);
    check(saved->pixels==rgba && saved->source.layer==at1::hd::OverrideLayer::none &&
          saved->source_rect==at1::hd::TextureRect{0,0,2,2},"CT32/raw alpha changed");
    auto draw=r; draw.tex0|=7ull<<34; // TCC and TFX do not own a material's pixels.
    check(snap(c,draw)->pixels==rgba,"material applied draw TCC/TFX");
    texture(c,r,Pixels(4,0x12345678));
    check(saved->pixels==rgba && snap(c,r)->pixels[0]==0x12345678,"snapshot aliases mutable VRAM");
    c.reset(); refuses(c,r,SnapshotStatus::unknown_texel);
    check(saved->pixels==rgba && c.tracking(),"reset lost original tracking or owned history");

    r=request(PSMCT24,1,1); r.texa=0x8055;
    texture(c,r,{0,0x112233,0xabcdef,0xffffff});
    check(snap(c,r)->pixels==Pixels({0,0x55112233,0x55abcdef,0x55ffffff}),"CT24 TEXA/AEM mismatch");
    c.invalidate(0,4ull*Consumer::memory_words,0xff000000);
    check(snap(c,r)->pixels[1]==0x55112233,"CT24 depended on unknown high8 bits");
    r.texa=0x55;
    check(snap(c,r)->pixels[0]==0x55000000,"CT24 zero texel ignored disabled AEM");

    const Pixels words{0,0x8000,0x7fff,0xffff,0x1f,0x3e0,0x7c00,0x8001};
    const Pixels expected{0,0xa1000000,0x55f8f8f8,0xa1f8f8f8,0x550000f8,0x5500f800,0x55f80000,0xa1000008};
    for (auto psm:{PSMCT16,PSMCT16S}) {
        c.reset(); r=request(psm,2,1); r.texa=(0xa1ull<<32)|0x8055;
        texture(c,r,words);
        check(snap(c,r)->pixels==expected,"CT16/TEXA raw expansion differs from GS");
        r.texa&=~0x8000ull;
        check(snap(c,r)->pixels[0]==0x55000000,"CT16 AEM mismatch");
    }
    auto invalid=r; invalid.tex0=(invalid.tex0&~(63ull<<20))|(0x3full<<20);
    refuses(c,invalid,SnapshotStatus::unsupported_format);
    invalid=r; invalid.mipmapped=true; refuses(c,invalid,SnapshotStatus::unsupported_mipmap);
    invalid=r; invalid.tex0=(invalid.tex0&~(15ull<<26))|(11ull<<26);
    refuses(c,invalid,SnapshotStatus::invalid_dimensions);
    // An unknown transfer must revoke old evidence, not guess a format alias.
    const std::uint32_t unknown[11]={256,2,0x3f,0,0,1,0,1,0,0,32};
    c.upload(unknown,Bytes(4)); refuses(c,r,SnapshotStatus::unknown_texel);
}
void indexed() {
    unsigned cases=0;
    for (auto psm:{PSMT4,PSMT8,PSMT4HL,PSMT4HH,PSMT8H})
        for (auto cpsm:{PSMCT32,PSMCT24,PSMCT16,PSMCT16S}) for (unsigned csm:{0u,1u}) {
            Consumer c(hd_locate); c.enable_original_tracking(true);
            const bool eight=psm==PSMT8 || psm==PSMT8H;
            const auto count=eight?256u:16u;
            auto r=request(psm,eight?4:3,eight?4:1,cpsm,eight?0:3,csm);
            r.texa=(0xa1ull<<32)|0x8055; r.slot=1;
            Pixels indices(count), colors(count), expected(count);
            for (unsigned i=0;i<count;++i) {
                indices[i]=i;
                if (cpsm==PSMCT16 || cpsm==PSMCT16S) colors[i]=(i*0x421u)&65535u,expected[i]=color16(colors[i]);
                else colors[i]=(i*0x11030507u)^0x80abcdefu,expected[i]=colors[i]&(cpsm==PSMCT24?0xffffffu:~0u);
            }
            texture(c,r,indices);
            refuses(c,r,SnapshotStatus::unknown_palette);
            palette(c,r,colors); load_palette(c,r,0,1);
            check(snap(c,r)->pixels==expected,"indexed PSM/CSA/CSM/latched CLUT expansion mismatch");
            // Writes to palette storage do not mutate already latched slots.
            c.invalidate(1024ull*256,1024ull*256+65536);
            check(snap(c,r)->pixels==expected,"VRAM invalidation retroactively changed latched CLUT");
            load_palette(c,r,1,2); auto next=r; next.slot=2;
            refuses(c,next,SnapshotStatus::unknown_palette);
            check(snap(c,r)->pixels==expected,"unknown reload damaged historical slot");
            std::reverse(colors.begin(),colors.end()); std::reverse(expected.begin(),expected.end());
            palette(c,r,colors); load_palette(c,r,2,3); next.slot=3;
            check(snap(c,next)->pixels==expected,"CLUT reload reused previous material");
            auto bad=next; bad.slot=Consumer::slots; refuses(c,bad,SnapshotStatus::invalid_palette);
            bad=next; bad.tex0=(bad.tex0&~(15ull<<51))|(9ull<<51); refuses(c,bad,SnapshotStatus::unsupported_format);
            c.reset(); texture(c,r,indices); refuses(c,r,SnapshotStatus::unknown_palette);
            ++cases;
        }
    check(cases==40,"indexed coverage lost a source or palette format");
}
void planes() {
    Consumer c(hd_locate); c.enable_original_tracking(true);
    auto hi=request(PSMT4HH,3,1), lo=request(PSMT4HL,3,1), byte=request(PSMT8H,3,1);
    Pixels indices(16), colors(256);
    for (unsigned i=0;i<16;++i) indices[i]=i;
    for (unsigned i=0;i<256;++i) colors[i]=0x80000000u|i;
    palette(c,byte,colors); load_palette(c,byte,0,1); hi.slot=lo.slot=byte.slot=1;
    texture(c,hi,indices);
    const auto previous=snap(c,hi);
    refuses(c,byte,SnapshotStatus::unknown_texel);
    texture(c,lo,indices);
    check(snap(c,byte)->pixels[15]==colors[255],"independent high nibbles did not certify T8H");
    auto low24=request(PSMCT24,3,1); texture(c,low24,Pixels(16,0xabcdef));
    check(snap(c,hi)->pixels==previous->pixels,"CT24 upload overwrote T4HH bits");
    c.invalidate(0,4ull*Consumer::memory_words,0x00ffffff);
    check(snap(c,hi)->pixels==previous->pixels,"low24 rendering invalidated T4HH");
    refuses(c,low24,SnapshotStatus::unknown_texel);
    c.invalidate(0,4ull*Consumer::memory_words,0xf0000000);
    refuses(c,hi,SnapshotStatus::unknown_texel); refuses(c,byte,SnapshotStatus::unknown_texel);
    check(snap(c,lo)->pixels==previous->pixels,"high nibble invalidation crossed bit planes");
    // CLUT loads from an unsupported layout revoke the destination slot.
    const std::uint32_t bad_palette[10]={1,2,1024,0x3f,0,0,1,0,0,0};
    c.palette_load(bad_palette); lo.slot=2; refuses(c,lo,SnapshotStatus::unknown_palette);
}
void lifecycle_and_replacements(const std::filesystem::path &root) {
    const auto hd=root/"hd", locale=root/"locale";
    std::filesystem::create_directories(hd); std::filesystem::create_directories(locale);
    save(hd/"1-2-00000893.dds",dds(4,4));
    Consumer c(hd_locate); c.configure(hd.string());
    auto r=request(PSMCT32,1,1);
    const Pixels original{0x80808080,0x80112233,0x80eeddcc,0x40abcdef};
    texture(c,r,original);
    c.enable_original_tracking(true); // Must keep evidence already gathered for HD.
    check(snap(c,r)->pixels==original,"late HUD enable discarded existing uploaded pixels");
    auto catalog=std::make_shared<at1::resources::SourceCatalog>();
    c.bind_sources(catalog); c.bind_sources(nullptr); c.configure("");
    check(!c.enabled() && snap(c,r)->pixels==original,"configure/bind_sources dropped active HUD shadow");
    c.configure(hd.string());
    std::string key; c.lookup(r,&key); check(!key.empty(),"replacement fixture has no coherent key");
    save(hd/(key+".dds"),dds(8,8)); c.configure(hd.string());
    const auto selected=snap(c,r);
    const auto image=c.lookup(r);
    check(selected->source.layer==at1::hd::OverrideLayer::user_hd && selected->width==8 &&
          selected->height==8 && selected->source_width==2 && selected->source_height==2 &&
          selected->source_rect==at1::hd::TextureRect{0,0,2,2},"selected DDS lost source geometry");
    for (unsigned y=0;y<8;++y) for (unsigned x=0;x<8;++x)
        check(selected->pixels[y*8+x]==at1::hd::decode_texel(*image,x,y),"snapshot bypassed existing DDS decoder");
    check((selected->pixels[0]>>24)==0x80,"DDS raw GS alpha was normalized");
    save(locale/(key+".dds"),Bytes{1,2,3}); c.configure(hd.string(),locale.string());
    refuses(c,r,SnapshotStatus::replacement_unavailable);
    check(!c.stats().load && c.stats().bad_dds==1,"corrupt selected locale fell through to user HD/original");
    c.configure(""); c.enable_original_tracking(false);
    check(!c.tracking(),"unneeded original shadow was retained");
    c.enable_original_tracking(true); refuses(c,r,SnapshotStatus::unknown_texel);
    texture(c,r,original); c.bind_sources(catalog); c.enable_original_tracking(false);
    check(c.tracking() && snap(c,r)->pixels==original,"HUD disable dropped source-catalogue tracking");
    c.bind_sources(nullptr); check(!c.tracking(),"last consumer did not release the shadow");
    check(selected->pixels[0]==0x800000ff,"selection/reset mutated an owned DDS snapshot");

    // The legacy region key hashes shifted bytes. It can remain valid even if
    // the texel actually used by this draw became unknown. Snapshot must check
    // the real source rectangle instead of trusting a cached replacement.
    c.enable_original_tracking(true); c.configure(hd.string());
    r=request(PSMCT32,3,0); r.clamp=2ull|(3ull<<4)|(3ull<<14);
    texture(c,r,Pixels(8,0x80aabbcc)); c.lookup(r,&key);
    check(!key.empty(),"region key fixture failed");
    save(hd/(key+".dds"),dds(4,4)); c.configure(hd.string());
    const auto region=snap(c,r);
    check(region->source_rect==at1::hd::TextureRect{3,0,1,1} && region->source_width==8,
          "DDS region confused replacement dimensions with GS UV space");
    const auto address=hd_locate(PSMCT32,256,2,3,0).word;
    c.invalidate(std::uint64_t(address)*4,std::uint64_t(address+1)*4);
    check(bool(c.lookup(r)),"fixture did not retain independently known legacy key bytes");
    refuses(c,r,SnapshotStatus::unknown_texel);
    check(region->pixels.size()==16,"unknown new source mutated an owned previous material");
}
}
int main(int argc,char **argv) {
    try {
        fake::check(argc==2,"owned fixture directory required"); fake::init();
        snapshot_test::direct(); snapshot_test::indexed(); snapshot_test::planes();
        snapshot_test::lifecycle_and_replacements(argv[1]);
        std::printf("NATIVE_HD_SNAPSHOT PASS checks=%d indexed_cases=40 real_gpu=NOT_RUN readback=NONE\n",fake::checks);
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr,"NATIVE_HD_SNAPSHOT FAIL %s\n",e.what()); return 1;
    }
}
