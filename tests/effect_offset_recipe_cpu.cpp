#include "at1/effect_offset_recipe.hpp"
#include "ps2/generated.hpp"
#include <cassert>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>

namespace gen {
void observe_offset_hse(const ps2::Cpu &);
void observe_offset_overlay(const ps2::Cpu &);
static bool offset_yield;
}
#include "effect_recipe_retail_harness.inc"

namespace recipe=at1::effect_recipe;
namespace model=at1::effect_author;
namespace hse=at1::hse_source;
#ifdef AT1_OFFSET_VULKAN
void offset_vulkan_check(const model::Group &,const std::string &);
void offset_vulkan_finish();
#endif
namespace gen {
static std::vector<std::array<std::uint8_t,160>> offset_hse;
static std::vector<std::array<std::int32_t,21>> offset_overlay;
void observe_offset_hse(const Cpu &c) {
    offset_hse.emplace_back();
    std::memcpy(offset_hse.back().data(),g_ram+c.r[4].w[0],160);
}
void observe_offset_overlay(const Cpu &c) {
    offset_overlay.emplace_back();
    std::memcpy(offset_overlay.back().data(),g_ram+c.r[5].w[0],84);
}
}
#ifdef AT1_OFFSET_RETIREMENT
#include "effect_offset_continuation.inc"
#endif

template<class T,std::size_t N> static void put(std::array<std::uint8_t,N> &bytes,unsigned at,T value) {
    std::memcpy(bytes.data()+at,&value,sizeof value);
}
template<class T> static T read(const std::uint8_t *bytes,unsigned at) {
    T value{};std::memcpy(&value,bytes+at,sizeof value);return value;
}
struct Resources {
    std::array<std::uint8_t,56> hse{};
    std::map<std::uint16_t,std::shared_ptr<hse::IndexedImage>> images;
};
static recipe::Source source(Resources &res) {
    return {{1728*16,1824*16,640,448},true,model::Scissor{31,19,610,411},
        at1::effect_projection::Matrix{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{2048,2048,0,1}}},
        &res,
        [](void *p,const recipe::Actor &a) -> std::optional<hse::Pose> {
            assert(a.animation_table==0x14000 && a.animation==0);
            return hse::pose(static_cast<Resources*>(p)->hse,a.cel,a.image_slots);
        },
        [](void *p,std::uint16_t id) -> std::shared_ptr<const hse::IndexedImage> {
            const auto &images=static_cast<Resources*>(p)->images;
            const auto it=images.find(id);return it==images.end() ? nullptr : it->second;
        }};
}

int main(int argc,char **argv) {
    using namespace ps2;
    assert(argc==3 || argc==4);
    std::ifstream elf(argv[1],std::ios::binary);elf.seekg(0x1000);
    assert(elf.read(reinterpret_cast<char*>(g_ram+0x100000),9938616));
    constexpr unsigned effect=0x18000,actor=0x13000,table=0x14000,start=0x15000,parts=0x16000;
    constexpr unsigned gp=0x40000,sp=0x1000000,buffer=0x200000,caller=0x1db8e8,page=gen::target>>5;
    Resources res;
    std::memcpy(res.hse.data(),"HSE",3);res.hse[3]=res.hse[4]=1;put(res.hse,8,std::uint16_t{1});
    put(res.hse,14,std::uint16_t{9});res.hse[24]=1;
    put(res.hse,40,std::uint16_t{32});put(res.hse,42,std::uint16_t{32});
    put(res.hse,52,std::int16_t{4096});put(res.hse,54,std::int16_t{4096});
    for (const std::uint16_t id:{11,817,818,819}) {
        auto image=std::make_shared<hse::IndexedImage>();image->indices.resize(65536);
        image->palette[7]=0x801f;image->palette[8]=0xfc00;
        const unsigned shift=id==11 ? 0 : 7*(id-817);
        for (unsigned y=0;y<256;++y) for (unsigned x=0;x<256;++x) {
            const auto u=(x+shift)&255;
            image->indices[y*256+x]=(u+y)%5 ? 7+((u/2+y/2)&1) : 0;
        }
        res.images.emplace(id,std::move(image));
    }
    std::memcpy(g_ram+start,res.hse.data(),res.hse.size());
    st8(table,1);st32(table+4,start+12);st32(table+12,table+32);st32(table+16,parts);
    st8(table+32,1);st32(parts,start+28);
    auto src=source(res);src.scene_encoding=model::Surface::Encoding::rgb5a1;
    unsigned cases=0,empty=0,saved=0;
    for (const bool projected:{false,true}) for (const bool half:{false,true})
    for (const unsigned filtering:{0u,1u,2u})
    for (const unsigned alpha:{0u,1u,83u,128u}) for (const unsigned blend:{1u,3u})
    for (const unsigned image:{817u,818u,819u})
    for (const std::int32_t offset:{0,1,255,-1,256,257,std::numeric_limits<std::int32_t>::min(),
                                  std::numeric_limits<std::int32_t>::max()}) {
        const bool middle=filtering==1;
        src.linear=filtering==2;
        put(res.hse,48,std::uint32_t{alpha==1 ? 64u<<3 : 0u});
        std::memcpy(g_ram+start,res.hse.data(),res.hse.size());
        std::array<std::uint8_t,264> effect_bytes{};
        std::array<std::uint8_t,160> actor_bytes{};
        put(effect_bytes,8,actor);put(effect_bytes,20,37u);put(effect_bytes,88,image);
        put(effect_bytes,92,offset);put(effect_bytes,96,std::bit_cast<std::int32_t>(0u-std::bit_cast<std::uint32_t>(offset)));
        put(effect_bytes,256,std::uint64_t{0x100} | (half ? 0x200 : 0) | (middle ? 0x4400 : 0));
        put(actor_bytes,8,table);put(actor_bytes,12,std::int16_t{230});put(actor_bytes,14,std::int16_t{240});
        put(actor_bytes,16,std::int32_t{2532});put(actor_bytes,52,std::int16_t{11});
        put(actor_bytes,116,std::uint32_t{0x00755b49}|alpha<<24);
        put(actor_bytes,131,static_cast<std::uint8_t>(blend));put(actor_bytes,140,.75f);put(actor_bytes,144,1.25f);
        put(actor_bytes,148,projected ? 0x21u : 1u);
        const auto input=recipe::read_offset(effect_bytes,actor_bytes);assert(input);
        const auto plan=recipe::plan_offset(*input,true);assert(plan && bool(plan->paint)==bool(alpha));
        const auto compiled=recipe::compile_offset(*input,src);assert(compiled);
        std::memcpy(g_ram+effect,effect_bytes.data(),effect_bytes.size());
        std::memcpy(g_ram+actor,actor_bytes.data(),actor_bytes.size());
        st32(0xc26520,128);st32(0xc26524,128);st32(0xc26528,1);
        st32(gen::queue,buffer);st32(gen::queue+32,0);st32(gen::queue+48,0);st32(0xd01850,gen::queue);
        st8(gp-26616,1);st8(gp-26615,half);st16(gp-26614,256);st16(gp-26612,256);
        st8(gp-26610,8);st8(gp-26609,8);st16(gp-26608,1);
        st16(gp-26606,31);st16(gp-26604,19);st16(gp-26602,610);st16(gp-26600,411);
        st32(gen::arena_head-4,0x100000);st32(gen::arena_head+4,page*2048);st32(gen::arena_head+8,0);
        st32(gen::arena_head+12,0);st32(gen::arena_head+16,gen::arena_head);
        st32(gp-17204,0);st32(gp-17208,page);st32(gp-17192,gen::target);
        st16(0xacd010+2*page,0);st32(0xacc810+4*page,0x1234);st32(0xa7ca50+4*page,0);
        for (const unsigned id:{11u,image}) {
            const unsigned descriptor=0xadeae0+320*id,tbp=id==11 ? 0xa00 : 0x1000+0x400*(id-817);
            st32(descriptor,tbp);st16(descriptor+26,64);st16(descriptor+16,0);
            st64(descriptor+32,0x2000000621310000ull|tbp);
            st16(0xc26120+2*(tbp>>5),0);st16(0xc26120+2*((tbp>>5)+1),0);
        }
        st32(gp-17172,35);
        gen::typed=true;gen::heap_live=false;gen::heap_allocations=gen::heap_releases=0;
        gen::fixture_staged=false;gen::offset_hse.clear();gen::offset_overlay.clear();
        Cpu c{};c.budget=1000000;
        // The scene owner initializes these two saved ZBUF values at
        // 0x1067a0: +824 clears MASK and +832 sets MASK. Their base address
        // is an explicit fixture input; the actual state setters below
        // produce the inherited material and its source-owned shadow.
        st64(0xade9a8,0x02000028ull);st64(0xade9b0,0x102000028ull);
        st32(gp-32088,0);st32(gp-32084,0);st32(gp-32080,0);
        st32(gp-32076,0);st32(gp-32072,0);st32(gp-32068,639);st32(gp-32064,447);
        set32(c.r[28],gp);set32(c.r[29],sp);set32(c.r[31],caller);
        // The source scene initializer builds this cached environment with
        // depth selector 2. 0x17b348 copies its eight real A+D pairs back
        // after scratch rendering; an uninitialized cache would accidentally
        // leave the scratch FRAME/XYOFFSET/TEST active at the final consume.
        std::memset(g_ram+0xade840,0,128);
        set32(c.r[4],0xade840);set32(c.r[5],2);set32(c.r[6],640);set32(c.r[7],448);
        set32(c.r[8],2);set32(c.r[9],2);gen::unit_008F(c,115,0);
        assert(c.pc==caller && c.r[29].w[0]==sp && ld64(0xade840+112)==0x50000);
        st16(0xade9c0+60,2);
        const auto state=[&](unsigned entry,std::initializer_list<unsigned> args) {
            unsigned reg=4;for (const auto value:args) set32(c.r[reg++],value);
            gen::unit_0003(c,entry,0);assert(c.pc==caller && c.r[29].w[0]==sp);
        };
        state(203,{gen::queue,128,128,1}); // original palette alpha policy
        state(229,{gen::queue,0,1,128});  // original normal source-over
        state(225,{gen::queue,0,0,0,0,0,0,0}); // original repeating U/V
        state(227,{gen::queue,0,unsigned(src.linear)}); // inherited or dispatcher-selected linear
        state(231,{gen::queue,0,0}); // no alpha test; masked depth writes
        std::memcpy(c.vu0.vf+20,&*src.projection,sizeof(*src.projection));
        c.vu0.vf[0].w[3]=std::bit_cast<std::uint32_t>(1.f);
        set32(c.r[4],effect);set32(c.r[16],effect);set32(c.r[28],gp);set32(c.r[29],sp);set32(c.r[31],caller);
#ifdef AT1_OFFSET_RETIREMENT
        const bool continuation=alpha==83 && image==817 && offset==255;
        const auto entry=c;
        const auto before=continuation ? std::vector<std::uint8_t>(g_ram,g_ram+kRamSize) : std::vector<std::uint8_t>{};
#endif
        gen::unit_001F(c,183,0);
        assert(c.pc==caller && c.r[29].w[0]==sp);
        assert(std::memcmp(g_ram+effect,effect_bytes.data(),effect_bytes.size())==0);
        assert(std::memcmp(g_ram+actor,actor_bytes.data(),actor_bytes.size())==0);
        assert(!gen::heap_live && gen::heap_allocations==unsigned(alpha!=0) && gen::heap_releases==gen::heap_allocations);
        ++cases;
        if (!alpha) {
            assert(compiled->passes.empty() && gen::offset_hse.empty() && gen::offset_overlay.empty());++empty;continue;
        }
        assert(gen::offset_hse.size()==1 && gen::offset_overlay.size()==1);
        assert(compiled->surfaces.size()==2 && compiled->passes.size()==4);
        const auto &paint=std::get<model::HseDraw>(compiled->passes[1]);
        const auto &snapshot=gen::offset_hse.front();
        assert(paint.transform.origin.x16==(read<std::int16_t>(snapshot.data(),12)+1728)*16);
        assert(paint.transform.origin.y16==(read<std::int16_t>(snapshot.data(),14)+1824)*16);
        assert(paint.transform.x_scale==read<float>(snapshot.data(),140));
        assert(paint.transform.y_scale==read<float>(snapshot.data(),144));
        assert(read<std::uint32_t>(snapshot.data(),116)==0x80808080u && snapshot[131]==1);
        const auto &overlay=std::get<model::ImageQuad>(compiled->passes[2]);
        const auto &original=gen::offset_overlay.front();
        assert(overlay.image==image && original[20]==std::int32_t(image));
        assert(overlay.material.destination_alpha==model::Material::DestinationAlpha::one);
        for (unsigned i=0;i<4;++i) assert(original[i]==128);
        for (unsigned corner=0;corner<2;++corner) {
            const auto &v=overlay.vertices[corner?3:0];
            const auto at=4+corner*8;
            assert(std::uint32_t(v.u16)==(std::uint32_t(original[at])&0x3fff));
            assert(std::uint32_t(v.v16)==(std::uint32_t(original[at+1])&0x3fff));
            assert(v.x16==original[at+4] && v.y16==original[at+5] && v.z==original[at+6]);
        }
        const auto &draw=std::get<model::SurfaceDraw>(compiled->passes[3]);
        assert(draw.sprites.size()==1);
        assert(draw.material.blend==(blend==3 ? model::Material::Blend::additive_replace_alpha :
            model::Material::Blend::source_over_replace_alpha));
        assert(draw.material.depth_compare==model::Material::DepthCompare::near_equal && !draw.material.depth_write);
        const auto end=ld32(gen::queue);assert(end>buffer && end<buffer+0x80000);
        bool found=false;
        for (unsigned ptr=buffer;ptr+112<=end;ptr+=16) {
            if (ld64(ptr)!=0x60ab400000008001ull || (ld64(ptr+32)&0x3fff)!=gen::target) continue;
            found=true;
            for (unsigned i=0;i<2;++i) {
                const auto &v=draw.sprites[0].vertices[i];const auto at=ptr+32*i;
                assert(v.u16==std::int32_t(ld32(at+48)) && v.v16==std::int32_t(ld32(at+52)));
                assert(v.x16==std::int32_t(ld32(at+64)) && v.y16==std::int32_t(ld32(at+68)));
                assert(v.z==std::int32_t(ld32(at+72)));
            }
        }
        assert(found);
        if ((alpha==83 && (offset==0 || offset==255 || offset==-1)) ||
            (alpha==1 && image==817 && offset==255)) {
            const auto path=std::string(argv[2])+"/offset-"+std::to_string(cases)+"-original.gif.bin";
            std::ofstream out(path,std::ios::binary);
            assert(out.write(reinterpret_cast<const char*>(g_ram+buffer),end-buffer));out.close();assert(out);++saved;
#ifdef AT1_OFFSET_VULKAN
            if (argc==4) offset_vulkan_check(*compiled,path);
#endif
#ifdef AT1_OFFSET_RETIREMENT
            if (continuation) offset_continuation(entry,c,before,buffer,end,path);
#endif
        }
        auto bad=*input;bad.image=0x1055;assert(!recipe::compile_offset(bad,src));
        bad=*input;bad.image=816;assert(!recipe::compile_offset(bad,src));
        auto missing=src;missing.image=nullptr;assert(!recipe::compile_offset(*input,missing));
        bad=*input;bad.image=11;
        const auto aliased=recipe::compile_offset(bad,src);assert(aliased && aliased->images.size()==2);
        assert(aliased->images[0].ordinal!=aliased->images[1].ordinal);
        assert(aliased->images[0].address==model::Image::Address::repeat && aliased->images[1].address==model::Image::Address::repeat);
    }
    assert(cases==2304 && empty==576 && saved==240);
    std::printf("offset source recipe: %u cases, %u empty, %u original packet witnesses\n",cases,empty,saved);
#ifdef AT1_OFFSET_VULKAN
    if (argc==4) offset_vulkan_finish();
#endif
}
