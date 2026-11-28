#define main original_overrides_fixture_main
#include "native_texture_overrides_test.cpp"
#undef main
#include "at1_model_sha256.hpp"
#include <iostream>
std::string style(const std::string &key,const Bytes &payload,const std::string &profile) {
    const auto hash=at1::model_resource::detail::sha256({payload.data()+128,payload.size()-128});
    const char *hex="0123456789abcdef";std::string digest;
    for(auto v:hash){digest+=hex[v>>4];digest+=hex[v&15];}
    return "AT1STYLE1 "+key+" 4 4 3 "+digest+" "+profile+"\n";
}
void text_file(const Path &path,const std::string &text){save(path,Bytes(text.begin(),text.end()));}
int main(int argc,char **argv) {try {
    check(argc==2,"root required");Fixture f(argv[1]);Consumer c(locate);
    const auto file=f.hd/(f.ka+".dds");const auto side=Path(file.string()+".at1style");
    const auto payload=dds(0x11);const auto expected=parse_dds(payload).blocks;
    const auto load=[&]{c.configure(f.hd.string());f.a.feed(c);return c.lookup(f.a.request);};
    auto im=load();check(im&&im->art_profile==ArtProfile::original_filter,"absent style changed default");
    text_file(side,style(f.ka,payload,"painted2d"));im=load();
    check(im&&im->art_profile==ArtProfile::painted2d&&im->blocks==expected,"painted profile changed bytes/alpha");
    constexpr unsigned format=3;
    check(art_descriptor_format(im->art_profile,format)==(format|0x100u),"painted taps not nearest");
    auto pinned=im;
    text_file(side,style(f.ka,payload,"model"));im=load();
    check(im&&im->art_profile==ArtProfile::model&&im->blocks==expected,"model changed bytes");
    check(art_descriptor_format(im->art_profile,format)==format,"model globally sharpened/smoothed");
    check(pinned->art_profile==ArtProfile::painted2d,"reconfigure changed pinned snapshot");
    std::vector<std::string> invalid={"",std::string(513,'x'),style(f.kb,payload,"painted2d"),style(f.ka,payload,"unknown"),style(f.ka,payload,"model")+"extra",style(f.ka,dds(0x22),"painted2d")};
    auto wrongsize=style(f.ka,payload,"painted2d");wrongsize.replace(wrongsize.find(" 4 4 3 "),7," 8 4 3 ");invalid.push_back(wrongsize);
    auto wrongformat=style(f.ka,payload,"painted2d");wrongformat.replace(wrongformat.find(" 4 4 3 "),7," 4 4 4 ");invalid.push_back(wrongformat);
    for(const auto &bad:invalid){text_file(side,bad);check(!load(),"malformed/stale style was admitted");check(c.stats().cachebytes==0&&c.stats().load==0&&c.stats().bad_dds==1,"failed profile published cache");}
    text_file(side,style(f.ka,payload,"painted2d"));
    c.configure(f.hd.string(),f.ru.string());f.a.feed(c);im=c.lookup(f.a.request);
    check(im&&im->source.layer==OverrideLayer::localization&&im->art_profile==ArtProfile::original_filter,"lower-layer profile leaked into localization");
    // Repeated hot lookups retain the immutable admitted profile; no file I/O.
    c.configure(f.hd.string());f.a.feed(c);im=c.lookup(f.a.request);auto bytes=c.stats().dds_read_bytes;
    text_file(side,"broken");check(c.lookup(f.a.request)==im&&c.stats().dds_read_bytes==bytes,"hot cache reread/reinterpreted profile");
    std::cout<<"TEXTURE_STYLE PASS checks="<<checks<<"\n";
    return 0;
 }catch(const std::exception &e){std::fprintf(stderr,"%s\n",e.what());return 1;}}
