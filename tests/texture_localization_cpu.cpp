// Controlled immutable source materials through the production HD consumer.
// This proves layer priority and retained payloads, not translated artwork.
#include "native_hd_fixture.hpp"

namespace {
using namespace hdtest;
void fixture(const std::filesystem::path &root) {
    const auto hd=root/"external",ru=root/"localization/ru-opening/textures";
    std::filesystem::create_directories(hd);std::filesystem::create_directories(ru);
    save(ru/"1-2-00000893.dds",dds(16,16));
    at1::hd::Consumer consumer;owned::Registry registry;
    const auto configure=[&](const std::filesystem::path &external,const std::filesystem::path &locale) {
        consumer.configure(external.empty()?"":external.string(),locale.empty()?"":locale.string());
    };
    auto source=hdtest::source(PSMT8,5,4);configure({},ru);
    std::string key;consumer.lookup_native(source.request,source.texture,&key);
    check(!key.empty(),"source-owned image/palette key missing");
    auto russian=dds(128,64),japanese=dds(128,64);put32(japanese,128,0x00000040);
    put32(russian,80,5);
    check(at1::hd::parse_dds(russian).format==3,"DDS alpha-pixel flag regression");
    save(ru/(key+".dds"),russian);save(hd/(key+".dds"),japanese);
    const auto image=[&]{return consumer.lookup_native(source.request,source.texture);};
    const auto verify=[&](std::uint32_t first){const auto selected=image();check(selected && selected->blocks[0]==first,"wrong locale/HD bytes selected");};
    configure({},{});check(!consumer.enabled() && !image(),"unconfigured consumer selected a replacement");
    configure(hd,{});verify(0x40);
    configure({},ru);verify(0x68880080);
    auto selected=image();check((at1::hd::decode_texel(*selected,0,0)>>24)==128,"raw opaque alpha changed");
    configure(hd,ru);verify(0x68880080);check(consumer.indexed()==2,"cross-layer same key counted twice");
    auto other=source;other.bytes[0]^=7;
    other.texture.images[0]=registry.upload({1,0,0},{32,16,PSMT8},other.bytes);
    std::string otherkey;consumer.lookup_native(other.request,other.texture,&otherkey);
    check(otherkey!=key && !consumer.lookup_native(other.request,other.texture),"new source image reused previous localized label");
    save(hd/(otherkey+".dds"),japanese);configure(hd,ru);
    auto external=consumer.lookup_native(other.request,other.texture);
    check(external && external->blocks[0]==0x40,"unmapped locale key lost optional user replacement");
    save(ru/(key+".dds"),Bytes{0,1,2});configure(hd,ru);
    check(!image() && !image(),"malformed selected locale used another layer or reread without bounds");
    save(ru/(key+".dds"),russian);configure({},ru);verify(0x68880080);
    auto recolored=source.texture;auto entries=recolored.palette->entries;entries[0]^=0x40;
    recolored.palette=registry.intern_palette(entries,recolored.palette->valid);
    check(!consumer.lookup_native(source.request,recolored) && bool(image()),"new palette damaged retained localized material");
    registry.clear();consumer.reset();verify(0x68880080);
    check(!consumer.lookup_native(source.request,hdtest::owned::Texture{}),"missing source borrowed an unrelated image");
    auto mip=source.request;mip.mipmapped=true;
    check(!consumer.lookup_native(mip,source.texture),"unsupported mip chain selected base-only locale");

    // Both replacement owners can remain live across a same-key layer switch.
    const auto localized=image();configure(hd,{});const auto original=image();
    check(localized && original && localized->blocks[0]==0x68880080 && original->blocks[0]==0x40,
          "configuration switch rewrote a retained locale payload");
    configure({},{});
    check(!image() && localized->blocks[0]==0x68880080 && original->blocks[0]==0x40,
          "disable changed an already retained replacement");
    const auto rejected=[&](const std::filesystem::path &external_root,const std::filesystem::path &locale_root) {
        bool bad=false;try {configure(external_root,locale_root);}catch(const std::exception &) {bad=true;}
        check(bad && !consumer.enabled() && !consumer.indexed(),"bad config left a partial selection active");
    };
    rejected({},"relative");rejected(hd,root/"missing");
    const auto empty=root/"empty";std::filesystem::create_directories(empty);rejected({},empty);
    const auto duplicate=ru/"duplicate";std::filesystem::create_directories(duplicate);save(duplicate/(key+".DDS"),russian);
    rejected(hd,ru);std::filesystem::remove_all(duplicate);
    std::filesystem::create_directory_symlink(ru,root/"linked");rejected({},root/"linked");
    std::filesystem::create_symlink(hd/(key+".dds"),ru/"linked.dds");rejected({},ru);
    std::filesystem::remove(ru/"linked.dds");
    save(ru/"texture-localization.json",Bytes{'{','}'});configure({},ru);
    check(consumer.indexed()==2,"manifest indexed as replacement");
    std::printf("TEXTURE_LOCALIZATION_CPU PASS checks=%u controlled_keys=2 real_gpu=NOT_RUN real_labels=NOT_RUN\n",checks);
}
}
int main(int argc,char **argv) {
    try {check(argc==2,"owned fixture path required");fixture(argv[1]);return 0;}
    catch(const std::exception &error) {std::fprintf(stderr,"TEXTURE_LOCALIZATION_CPU FAIL %s\n",error.what());return 1;}
}
