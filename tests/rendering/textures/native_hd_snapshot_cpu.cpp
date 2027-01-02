// Native image owners and production Consumer. Pixel and crop expectations
// are independent, with no graphics memory or GPU facade in the fixture.
#include "native_hd_fixture.hpp"

namespace {
using namespace hdtest;
using at1::hd::Consumer;
using at1::hd::SnapshotStatus;
using at1::hd::TextureSnapshot;
using at1::hd::TextureRect;
using at1::hd::Request;
std::shared_ptr<const TextureSnapshot> snap(Consumer &consumer,const Request &request,
                                           const owned::Texture &texture) {
    SnapshotStatus status=SnapshotStatus::unknown_texel;
    auto result=consumer.snapshot_native(request,texture,&status);
    check(result && status==SnapshotStatus::ready,"expected ready native snapshot");
    check(result->pixels.size()==std::size_t(result->width)*result->height,"snapshot extent mismatch");
    return result;
}
std::shared_ptr<const TextureSnapshot> snap(Consumer &consumer,const Request &request,
                                           const owned::Texture &texture,TextureRect required) {
    SnapshotStatus status=SnapshotStatus::unknown_texel;
    auto result=consumer.snapshot_native(request,texture,required,&status);
    check(result && status==SnapshotStatus::ready,"expected ready native region snapshot");
    check(result->pixels.size()==std::size_t(result->width)*result->height,"region extent mismatch");
    return result;
}
void refuses(Consumer &consumer,const Request &request,const owned::Texture &texture,
             SnapshotStatus expected) {
    SnapshotStatus status=SnapshotStatus::ready;
    check(!consumer.snapshot_native(request,texture,&status) && status==expected,"wrong snapshot refusal");
}
void refuses(Consumer &consumer,const Request &request,const owned::Texture &texture,
             TextureRect required,SnapshotStatus expected) {
    SnapshotStatus status=SnapshotStatus::ready;
    check(!consumer.snapshot_native(request,texture,required,&status) && status==expected,"wrong region refusal");
}
std::uint32_t color16(std::uint32_t value) {
    const auto alpha=(value&0x8000)?0xa1u:!(value&0x7fff)?0u:0x55u;
    return ((value&31)<<3)|(((value>>5)&31)<<11)|(((value>>10)&31)<<19)|(alpha<<24);
}
void direct() {
    Consumer consumer;owned::Registry registry;
    auto r=request(PSMCT32,1,1);
    refuses(consumer,r,{},SnapshotStatus::unknown_texel);
    const Pixels rgba{0x80808080,0x00112233,0xffeeddcc,0x40abcdef};
    const auto texture=image(registry,r,rgba);
    const auto saved=snap(consumer,r,texture);
    check(saved->pixels==rgba && saved->source.layer==at1::hd::OverrideLayer::none &&
          saved->source_rect==TextureRect{0,0,2,2},"CT32 raw color or alpha changed");
    auto draw=r;draw.tex0|=7ull<<34;
    check(snap(consumer,draw,texture)->pixels==rgba,"material applied draw TCC/TFX");
    const auto next=image(registry,r,Pixels(4,0x12345678));
    registry.clear();consumer.reset();
    check(saved->pixels==rgba && snap(consumer,r,texture)->pixels==rgba &&
          snap(consumer,r,next)->pixels[0]==0x12345678,"retained snapshot changed with owner revision/reset");

    r=request(PSMCT24,1,1);r.texa=0x8055;
    auto direct=image(registry,r,Pixels{0,0x112233,0xabcdef,0xffffff});
    check(snap(consumer,r,direct)->pixels==Pixels({0,0x55112233,0x55abcdef,0x55ffffff}),"CT24 TEXA/AEM mismatch");
    direct.aem=false;
    check(snap(consumer,r,direct)->pixels[0]==0x55000000,"CT24 zero texel ignored disabled AEM");
    const Pixels words{0,0x8000,0x7fff,0xffff,0x1f,0x3e0,0x7c00,0x8001};
    const Pixels expected{0,0xa1000000,0x55f8f8f8,0xa1f8f8f8,0x550000f8,0x5500f800,0x55f80000,0xa1000008};
    for (const auto format:{PSMCT16,PSMCT16S}) {
        r=request(format,2,1);r.texa=(0xa1ull<<32)|0x8055;
        direct=image(registry,r,words);
        check(snap(consumer,r,direct)->pixels==expected,"CT16 raw expansion/TEXA mismatch");
        direct.aem=false;
        check(snap(consumer,r,direct)->pixels[0]==0x55000000,"CT16 AEM mismatch");
    }
    auto invalid=r;invalid.tex0=(invalid.tex0&~(63ull<<20))|(0x3full<<20);
    refuses(consumer,invalid,direct,SnapshotStatus::unsupported_format);
    invalid=r;invalid.mipmapped=true;refuses(consumer,invalid,direct,SnapshotStatus::unsupported_mipmap);
    invalid=r;invalid.tex0=(invalid.tex0&~(15ull<<26))|(11ull<<26);
    refuses(consumer,invalid,direct,SnapshotStatus::invalid_dimensions);
}
void latch(owned::Registry &registry,owned::Texture &texture,unsigned cpsm,
           const Pixels &colors,unsigned first,unsigned csm) {
    const auto count=unsigned(colors.size());
    const unsigned width=csm?count:count==16?8:16,height=csm?1:count==16?2:16;
    Pixels rows(count);
    for (unsigned index=0;index<count;++index)
        rows[csm || count==16?index:(index&~24u)|((index&8u)<<1)|((index&16u)>>1)]=colors[index];
    const auto source=registry.upload({2,0,0},{width,height,cpsm},packed(cpsm,rows));
    texture.palette_format=cpsm;
    texture.palette=registry.load_palette(*source,{{},first,count,0,0,
        csm?owned::PaletteOrder::linear:count==16?owned::PaletteOrder::index4:owned::PaletteOrder::index8});
}
void indexed() {
    unsigned cases=0;
    for (auto format:{PSMT4,PSMT8,PSMT4HL,PSMT4HH,PSMT8H})
        for (auto cpsm:{PSMCT32,PSMCT24,PSMCT16,PSMCT16S}) for (unsigned csm:{0u,1u}) {
            Consumer consumer;owned::Registry registry;
            const bool eight=format==PSMT8 || format==PSMT8H;
            const auto count=eight?256u:16u,first=eight?0u:48u;
            auto r=request(format,eight?4:3,eight?4:1,cpsm,eight?0:3,csm);
            r.texa=(0xa1ull<<32)|0x8055;
            Pixels indices(count),colors(count),expected(count);
            for (unsigned i=0;i<count;++i) {
                indices[i]=i;
                if (cpsm==PSMCT16 || cpsm==PSMCT16S) colors[i]=(i*0x421u)&65535u,expected[i]=color16(colors[i]);
                else colors[i]=(i*0x11030507u)^0x80abcdefu,expected[i]=colors[i]&(cpsm==PSMCT24?0xffffffu:~0u);
            }
            auto texture=image(registry,r,indices);
            refuses(consumer,r,texture,SnapshotStatus::invalid_palette);
            latch(registry,texture,cpsm,colors,first,csm);
            const auto previous=texture;const auto saved=snap(consumer,r,texture);
            check(saved->pixels==expected,"indexed PSM/CSA/CSM palette colors changed");
            std::reverse(colors.begin(),colors.end());std::reverse(expected.begin(),expected.end());
            latch(registry,texture,cpsm,colors,first,csm);
            check(snap(consumer,r,texture)->pixels==expected,"new palette retained old colors");
            registry.clear();consumer.reset();
            check(snap(consumer,r,previous)->pixels==saved->pixels,"palette reload/reset changed retained material");
            auto missing=texture;auto valid=texture.palette->valid;valid.reset(0);
            missing.palette=registry.intern_palette(texture.palette->entries,valid);
            refuses(consumer,r,missing,SnapshotStatus::unknown_palette);
            missing=texture;missing.palette.reset();refuses(consumer,r,missing,SnapshotStatus::invalid_palette);
            missing=texture;missing.palette_format=9;refuses(consumer,r,missing,SnapshotStatus::unsupported_format);
            ++cases;
        }
    check(cases==40,"indexed format coverage incomplete");
}
void original_regions() {
    Consumer consumer;owned::Registry registry;
    auto r=request(PSMCT32,3,3);
    const TextureRect required{2,3,3,2};
    const Pixels values{0x80aabbcc,0x40ddeeff,0xff102030,0x00112233,0x80567890,0x80987654};
    Pixels atlas(64,0);
    for (unsigned y=0;y<2;++y)for (unsigned x=0;x<3;++x)atlas[(y+3)*8+x+2]=values[y*3+x];
    const auto texture=image(registry,r,atlas);const auto first=snap(consumer,r,texture,required);
    check(first->source_rect==required && first->width==3 && first->height==2 &&
          first->source_width==8 && first->source_height==8 && first->pixels==values,"atlas crop changed pixels/UV origin");
    atlas[0]=0x80ffffff;const auto changed=image(registry,r,atlas);
    check(snap(consumer,r,changed,required)->pixels==values,"unused source change altered crop");
    for (const auto invalid:{TextureRect{2,3,0,2},TextureRect{7,7,2,1},TextureRect{0,8,1,1},TextureRect{~0u,0,2,1}})
        refuses(consumer,r,texture,invalid,SnapshotStatus::invalid_region);
    r=request(PSMT4,3,3);Pixels indices(64,2);
    for (unsigned y=0;y<2;++y)for (unsigned x=0;x<3;++x)indices[(y+3)*8+x+2]=(y*3+x)&1;
    auto indexed=image(registry,r,indices);palette(registry,indexed,PSMCT32,{0x80abcdef,0x40010203});
    check(snap(consumer,r,indexed,required)->pixels==Pixels({0x80abcdef,0x40010203,0x80abcdef,0x40010203,0x80abcdef,0x40010203}),
          "unused undefined palette entries blocked a known atlas slot");
    refuses(consumer,r,indexed,SnapshotStatus::unknown_palette);
}
void lifecycle_and_regions(const std::filesystem::path &root) {
    const auto hd=root/"hd",locale=root/"locale";
    std::filesystem::create_directories(hd);std::filesystem::create_directories(locale);
    save(hd/"1-00000000.dds",dds(4,4));
    Consumer consumer;owned::Registry registry;consumer.configure(hd.string());
    auto r=request(PSMCT32,4,3);auto texture=image(registry,r,Pixels(128,0x80aabbcc));
    std::string key;consumer.lookup_native(r,texture,&key);check(!key.empty(),"replacement source key missing");
    const auto select=[&](unsigned width,unsigned height) {
        save(hd/(key+".dds"),dds(width,height));consumer.configure(hd.string());
        auto selected=consumer.lookup_native(r,texture);check(bool(selected),"selected DDS unavailable");return selected;
    };
    const auto check_crop=[&](const TextureSnapshot &snapshot,const at1::hd::Image &selected,
                              TextureRect source,unsigned x,unsigned y,unsigned width,unsigned height) {
        check(snapshot.source.layer==at1::hd::OverrideLayer::user_hd && snapshot.source_rect==source &&
              snapshot.width==width && snapshot.height==height,"DDS crop changed source origin/density");
        for (unsigned row=0;row<height;++row)for (unsigned col=0;col<width;++col)
            check(snapshot.pixels[row*width+col]==at1::hd::decode_texel(selected,x+col,y+row),"DDS crop pixel mismatch");
    };
    auto selected=select(64,32);auto cropped=snap(consumer,r,texture,{3,2,2,3});
    check_crop(*cropped,*selected,{3,2,2,3},12,8,8,12);
    check(snap(consumer,r,texture)->width==64,"crop API changed full snapshot");
    selected=select(20,12);cropped=snap(consumer,r,texture,{3,1,2,2});
    check_crop(*cropped,*selected,{0,0,8,4},0,0,10,6);
    cropped=snap(consumer,r,texture,{15,7,1,1});check_crop(*cropped,*selected,{12,6,4,2},15,9,5,3);
    refuses(consumer,r,texture,{16,0,1,1},SnapshotStatus::invalid_region);
    selected=select(8192,4);cropped=snap(consumer,r,texture,{1,0,1,1});
    check_crop(*cropped,*selected,{1,0,1,2},512,0,512,1);
    refuses(consumer,r,texture,SnapshotStatus::invalid_dimensions);
    r.clamp=2ull|(4ull<<4)|(11ull<<14)|(2ull<<2)|(2ull<<24)|(5ull<<34);
    consumer.lookup_native(r,texture,&key);check(!key.empty(),"clamped source key missing");
    // Fractional alignment is relative to the selected chart, not atlas zero.
    selected=select(12,5);cropped=snap(consumer,r,texture,{7,3,2,1});
    check_crop(*cropped,*selected,{6,2,4,4},3,0,6,5);
    selected=select(64,32);cropped=snap(consumer,r,texture,{5,3,2,1});
    check_crop(*cropped,*selected,{5,3,2,1},8,8,16,8);
    check(snap(consumer,r,texture)->source_rect==TextureRect{4,2,8,4},"full selected source rectangle changed");
    refuses(consumer,r,texture,{3,3,2,1},SnapshotStatus::invalid_region);
    refuses(consumer,r,texture,{12,5,1,1},SnapshotStatus::invalid_region);
    save(locale/(key+".dds"),Bytes{1,2,3});consumer.configure(hd.string(),locale.string());
    refuses(consumer,r,texture,{5,3,2,1},SnapshotStatus::replacement_unavailable);
    check(!consumer.stats().load && consumer.stats().bad_dds==1,"bad selected locale fell through to another source");
    registry.clear();consumer.configure("");consumer.reset();
    check(snap(consumer,r,texture)->pixels==Pixels(128,0x80aabbcc) && cropped->pixels.size()==128,
          "disable/reset mutated retained source or DDS snapshot");
}
}
int main(int argc,char **argv) {
    try {
        check(argc==2,"owned fixture directory required");
        direct();indexed();original_regions();lifecycle_and_regions(argv[1]);
        std::printf("NATIVE_HD_SNAPSHOT PASS checks=%u indexed_cases=40 real_gpu=NOT_RUN\n",checks);return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr,"NATIVE_HD_SNAPSHOT FAIL %s\n",error.what());return 1;
    }
}
