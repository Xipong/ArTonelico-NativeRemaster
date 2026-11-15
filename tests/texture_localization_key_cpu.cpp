// CPU-only source-upload witness through the actual native shadow/CLUT/hash.
// This executes no game/GPU. A full-level/header upload is not draw-state proof:
// unknown current CLAMP, alternate CLUT banks or caller modifications stay open.
#define main upload_fixture_main
#include "gpu_upload_batch_cpu.cpp"
#undef main
#include "at1_hd_textures.hpp"
#include <fstream>
#include <iostream>
int main(int argc,char **argv) {
    using namespace fake;
    using namespace ps2::gs::gpu;
    try {
        check(argc==3 || (argc==4 && std::string(argv[3])=="--locale"),"source TIM2 and exact-key directory required");
        const bool locale=argc==4;
        std::ifstream f(argv[1],std::ios::binary);
        std::vector<std::uint8_t>b((std::istreambuf_iterator<char>(f)),{});
        auto u16=[&](unsigned o){check(o+2<=b.size(),"source bounds");return unsigned(b[o])|(unsigned(b[o+1])<<8);};
        auto u32=[&](unsigned o){check(o+4<=b.size(),"source bounds");return unsigned(b[o])|(unsigned(b[o+1])<<8)|(unsigned(b[o+2])<<16)|(unsigned(b[o+3])<<24);};
        check(b.size()>=64 && u32(0)==0x324d4954 && b[5]==0 && u16(6)==1,"single TIM2 required");
        const unsigned hs=u16(28),cs=u32(20),ims=u32(24),w=u16(36),h=u16(38);
        check(b[33]==1 && b[34]==3 && b[35]==4 && cs==64 && u16(30)==16,"one linear RGBA32 CLUT / PSMT4 required");
        check(16u+hs+ims+cs==b.size() && ims==w*h/2,"exact TIM2 extents");
        std::uint64_t tex0=std::uint64_t(u32(40))|(std::uint64_t(u32(44))<<32);
        check(((tex0>>20)&63)==PSMT4 && (1u<<((tex0>>26)&15))==w && (1u<<((tex0>>30)&15))==h,"source TEX0 dimensions/PSM");
        const unsigned bp=256,bw=(tex0>>14)&63,cbp=4096;
        // Relocation modifies only physical addresses; key is pixel/CLUT based.
        tex0=(tex0&~(16383ull|(16383ull<<37)))|bp|(std::uint64_t(cbp)<<37);
        check(((tex0>>51)&63)==0 && ((tex0>>56)&31)==0,"source CPSM/CSA must be explicit zero");
        fake::init();
        if(locale)g_hd.configure("",argv[2]);else g_hd.configure(argv[2]);
        std::vector<std::uint8_t>raw(b.begin()+16+hs,b.begin()+16+hs+ims);
        std::vector<std::uint8_t>pal(b.begin()+16+hs+ims,b.end());
        feed(state(PSMT4,bp,bw,0,0,w,h),raw,true);
        feed(state(PSMCT32,cbp,1,0,0,8,2),pal,true);
        load_clut(tex0,0);finish();
        at1::hd::Request req;req.tex0=tex0;req.texa=0x8000000080ull;req.clamp=0;req.slot=g_clut_slot;
        std::string key;auto im=g_hd.lookup(req,&key);
        check(!key.empty(),"actual native source key is empty");
        std::cout<<"SOURCE_UPLOAD_KEY "<<key<<" indexed_match="<<bool(im)<<" source="<<w<<'x'<<h<<"\n";
        if(im)std::cout<<"DDS_READBACK "<<im->width<<'x'<<im->height<<" format="<<im->format<<"\n";
        if(locale) {
            check(bool(im) && im->width==w*4 && im->height==h*4,"authored locale DDS did not load at exact native source key");
            unsigned amin=255,amax=0;
            for(unsigned y=0;y<im->height;++y)for(unsigned x=0;x<im->width;++x) {
                const auto a=at1::hd::decode_texel(*im,x,y)>>24;amin=std::min(amin,a);amax=std::max(amax,a);
            }
            check(amax<=128,"authored DDS alpha exceeded raw GS opacity");
            std::cout<<"LOCALE_NO_HD_READBACK PASS alpha="<<amin<<','<<amax<<"\n";
        }
        std::cout<<"draw_state=NOT_OBSERVED clamp=full-level fixture-only real_gpu=NOT_RUN checks="<<checks<<"\n";
        return 0;
    } catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
}
