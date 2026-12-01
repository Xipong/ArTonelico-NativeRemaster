// CPU-only DDS differential: execute canonical parser/decoder and mechanically
// lowered canonical WGSL. Reuse the existing sampler shim, not a second decoder.
#define main hd_existing_sampling_main
#include "../../native_hd_sampling_cpu.cpp"
#include "../../native_hd_fixture.hpp"
#undef main
#include <bit>
#include <fstream>
#include <iterator>
// An immutable source and palette exercise the public replacement owner.
std::shared_ptr<const at1::hd::Image> consume(const std::vector<std::uint8_t>&bytes,
                                           const std::filesystem::path&root,bool fallback) {
    std::filesystem::create_directories(root);
    const auto save=[&](const auto&path) {
        std::ofstream f(path,std::ios::binary);
        f.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));
        if(!f) throw std::runtime_error("cannot write owned DDS fixture");
    };
    save(root/"1-2-0000001b.dds");
    at1::hd::Consumer c;
    const auto source=hdtest::source(hdtest::PSMT8H,0,0);
    c.configure(root.string());
    std::string key;
    c.lookup_native(source.request,source.texture,&key);
    if(key.empty()) throw std::runtime_error("coherent fixture failed to produce exact lookup key");
    save(root/(key+".dds"));c.configure(root.string());
    auto image=c.lookup_native(source.request,source.texture);
    if(fallback ? bool(image) : !image)
        throw std::runtime_error("public DDS replacement/original-fallback contract failed");
    const auto repeated=c.lookup_native(source.request,source.texture);
    if(bool(repeated)!=bool(image) || (image &&
       (repeated->width!=image->width || repeated->height!=image->height || repeated->format!=image->format || repeated->blocks!=image->blocks)))
        throw std::runtime_error("repeated DDS lookup changed replacement bytes");
    return image;
}
int main(int argc,char **argv) { try {
    if (argc!=4) throw std::runtime_error("DDS input and two owned RGBA output paths required");
    std::ifstream input(argv[1],std::ios::binary);
    if (!input) throw std::runtime_error("cannot open input DDS");
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(input)),{});
    const bool fallback=std::string(argv[3])=="--fallback";
    auto replacement=consume(bytes,std::filesystem::path(argv[2]).parent_path()/"consumer",fallback);
    if(fallback) { std::puts("HD_QUALITY_ORIGINAL_FALLBACK PASS");return 0; }
    const auto &im=*replacement;
    bind(im,im.width,im.height);
    setups[15]=std::bit_width(im.width-1)|(std::bit_width(im.height-1)<<8);
    const auto texture=pc_hd_texture(0);
    std::ofstream cpu(argv[2],std::ios::binary),shader(argv[3],std::ios::binary);
    for(u32 y=0;y<im.height;++y) for(u32 x=0;x<im.width;++x) {
        const auto a=at1::hd::decode_texel(im,x,y),b=pack(pc_hd_tap(texture,{i32(x),i32(y)}));
        cpu.write(reinterpret_cast<const char*>(&a),4);
        shader.write(reinterpret_cast<const char*>(&b),4);
    }
    if(!cpu || !shader) throw std::runtime_error("cannot write owned outputs");
    if(im.width%4==0 && im.height%4==0) {
        const auto sw=im.width/4,sh=im.height/4;
        bind(im,sw,sh);setups[15]=std::bit_width(sw-1)|(std::bit_width(sh-1)<<8);
        const float us[]={-0.125f,0.f,0.0625f,0.125f,0.1875f,0.25f,float(sw)-0.0625f,float(sw),float(sw)+0.125f};
        const float vs[]={-0.125f,0.f,0.0625f,0.125f,0.1875f,float(sh)-0.0625f,float(sh),float(sh)+0.125f};
        for(u32 mx:{0u,1u}) for(u32 my:{0u,1u}) for(u32 linear:{0u,1u}) for(u32 painted:{0u,1u}) {
            setups[7]=(mx<<24)|(my<<26);
            const auto profile=painted?at1::hd::ArtProfile::painted2d:at1::hd::ArtProfile::original_filter;
            setups[59]=at1::hd::art_descriptor_format(profile,im.format);
            for(float v:vs) for(float u:us)
                std::printf("HD_SAMPLE %u %u %u %u %.9g %.9g %u\n",mx,my,linear,painted,u,v,sample(u,v,linear!=0));
        }
    }
    std::printf("HD_QUALITY_DECODE %ux%u format=%u GPU=NOT_RUN\n",im.width,im.height,im.format);
    return 0;
} catch(const std::exception&e) { std::fprintf(stderr,"HD_QUALITY_REFUSED %s\n",e.what());return 1; } }
