#include "at1_effect_author.hpp"
#include "at1_effect_recipe_binding.hpp"
#include "ps2/generated.hpp"

#include <cassert>
#include <fstream>
#include <iostream>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize], g_spr[kScratchpadSize];
}

namespace binding=ps2::at1_effect_recipe_binding;
namespace author=ps2::at1_effect_author;
namespace assets=ps2::at1_native_effect_assets;
namespace model=at1::effect_author;
using namespace ps2;
using binding::detail::read;

static void unit_001F(Cpu &, unsigned, unsigned) {
    std::abort(); // The original author is not needed to complete this binding.
}
static void call_site(Cpu &c,unsigned depth) {
#include "effect_binding_site.inc"
    std::abort(); // No execution after the suspended original call.
}

template<class T> static T next(std::ifstream &f) {
    T v{};
    assert(f.read(reinterpret_cast<char *>(&v),sizeof(v)));
    return v;
}
template<class T> static void store(std::uint32_t address,T value) {
    assert(address && address<=kRamSize-sizeof(T));
    std::memcpy(g_ram+address,&value,sizeof(T));
}

constexpr std::uint32_t effect=0x1e00000, stack=0x1f00000, tim_address=0x1e40000,owner=0x1e10000,context=0xd01850;
constexpr assets::ImageId id{3808};
struct Observed {
    binding::SceneClip clip;
    binding::Result result;
    unsigned calls{};
};

int main(int argc,char **argv) {
    assert(argc==3);
    std::ifstream data(argv[1],std::ios::binary);
    const auto sprite=next<std::uint32_t>(data), gp=next<std::uint32_t>(data), chunks=next<std::uint32_t>(data);
    static_assert(sizeof(Cpu)==1456);
    auto c=next<Cpu>(data);
    const auto flat=next<Cpu>(data);
    for (unsigned i=0;i<chunks;++i) {
        const auto address=next<std::uint32_t>(data), size=next<std::uint32_t>(data);
        assert(address && address<=kRamSize && size<=kRamSize-address);
        assert(data.read(reinterpret_cast<char *>(g_ram+address),size));
    }
    assert(data.peek()==EOF);
    std::ifstream tim(argv[2],std::ios::binary);
    assert(tim.read(reinterpret_cast<char *>(g_ram+tim_address),66080) && tim.peek()==EOF);
    // Actual source bytes go through the named-loader ingress before any TIM
    // parser/GIF observation. The parser and all GS memory are absent here.
    Cpu load{};
    load.r[4].d[0]=load.r[18].d[0]=tim_address;
    load.r[5].d[0]=load.r[17].d[0]=0xadeae0+0x140u*id.value;
    load.r[6].d[0]=3;
    load.r[29].d[0]=stack;
    load.r[31].d[0]=0x10cb10;
    store<std::uint32_t>(stack,66080);
    assets::pre_tim(load);
    auto &session=assets::session();
    const auto atlas=session.lookup(id);
    assert(atlas && atlas->image->indices[0]==g_ram[tim_address+544]);
    std::memset(g_ram+tim_address,0xcd,66080); // original source allocation is already gone

    store(effect+8,sprite);
    store<std::uint32_t>(effect+20,17);
    store<std::uint8_t>(effect+40,3);
    store<std::uint8_t>(effect+44,1);
    store<std::uint8_t>(effect+45,2);
    store<std::uint32_t>(effect+56,15);
    store<std::uint32_t>(effect+88,40);
    store(effect+120,1.f);
    store(effect+152,1.f);
    store<std::uint64_t>(effect+256,0x44460f80ull);
    store<std::uint64_t>(stack+8,0x1db8e8);
    store<std::uint8_t>(gp-26616,1); // 0x1db8d8 setter, not set at capture PC
    c.r[16].d[0]=effect;
    c.r[28].d[0]=gp;
    c.r[29].d[0]=stack;
    c.budget=1000;
    // The fixture gives each captured chart an explicit source camera and
    // world anchor. Production never derives these from projected corners.
    store(stack,owner);store(owner+180,effect);c.r[17].d[0]=context;
    at1::effect_projection::Matrix identity{};for(unsigned i=0;i<4;++i)identity[i][i]=1;
    std::memcpy(g_ram+context+80,&identity,sizeof identity);
    std::memcpy(g_ram+context+144,c.vu0.vf+20,64);
    std::memcpy(g_ram+context+208,c.vu0.vf+20,64);
    constexpr model::Scissor inherited{31,19,610,411};
    Observed observation{{{1728*16,1824*16,640,448},inherited},{},0};
    author::ScopedCapture hook({.context=&observation,.before_mode17=[](void *p,const Cpu &cpu) noexcept {
        auto &o=*static_cast<Observed *>(p);
        ++o.calls;
        assert(cpu.r[31].w[0]!=0x17f24c); // JAL has not executed, even its link is not written
        assert(read<std::uint32_t>(effect+88)==40 && read<std::uint8_t>(effect+256)==0x80);
        o.result=binding::bind_mode17(cpu,o.clip,assets::session());
    }});
    call_site(c,kMaxDepth);
    assert(c.pc==0x17e5f0 && c.r[31].w[0]==0x17f24c && c.budget==996);
    assert(observation.calls==1);
    assert(observation.result.value);
    const auto first_projection=std::get<model::SurfaceDraw>(observation.result.value->group.passes[2]).resident->transform.projection;
    for (unsigned i=20;i<24;++i) c.vu0.vf[i]=flat.vu0.vf[i];
    std::memcpy(g_ram+context+144,flat.vu0.vf+20,64);
    std::memcpy(g_ram+context+208,flat.vu0.vf+20,64);
    // The 28000 camera has W=Z; use a positive local depth, not a fit to GIF.
    store<std::int32_t>(sprite+16,1566);
    c.r[31].d[0]=0x1db8e8;
    c.budget=1000;
    call_site(c,kMaxDepth);
    assert(c.pc==0x17e5f0 && c.r[31].w[0]==0x17f24c && c.budget==996);
    assert(observation.calls==2);
    if (!observation.result.value) std::cerr<<"pre-call refusal "<<int(observation.result.refusal)<<'\n';
    assert(observation.result.value);
    const auto &bound=*observation.result.value;
    const auto &group=bound.group;
    assert(bound.effect_address==effect && bound.input.count==1);
    assert(bound.hse_texture_word==255 && bound.hse_resource_id==309);
    assert(group.surfaces.size()==4 && group.passes.size()==9 && group.images.size()==1);
    const auto &owned_image=std::get<model::Image::Indexed>(group.images[0].pixels);
    assert(group.images[0].ordinal==id.value && owned_image==atlas->image &&
           atlas->generation && group.images[0].generation==atlas->generation);
    assert(group.surfaces[0].clip.width==640 && group.surfaces[0].clip.y16==1824*16);
    for (unsigned i=0;i<3;++i) {
        assert(std::get<model::Clear>(group.passes[3*i]).target==i+1);
        const auto &paint=std::get<model::HseDraw>(group.passes[3*i+1]);
        assert(paint.pose->group==17 && paint.pose->duration==5 && paint.pose->parts.size()==3);
        assert(paint.pose->parts[0].x==-30 && paint.pose->parts[0].image==id.value);
        const auto &wave=std::get<model::SurfaceDraw>(group.passes[3*i+2]);
        assert(wave.wave->phase_degrees==40 && wave.wave->amplitude==15 && wave.resident && wave.resident->wave[3]==512);
        assert(wave.sprites.empty() && wave.quads.empty() && wave.resident->transform.projection!=first_projection);
        assert(wave.scissor && wave.scissor->left==inherited.left && wave.scissor->bottom==inherited.bottom);
        using Blend = model::Material::Blend;
        assert(wave.material.blend==(i==1 ? Blend::source_over : Blend::additive) &&
            wave.material.tint[3]==(i==0 ? 2 : i==1 ? 128 : 1)/128.f);
    }
    for (unsigned i=0;i<4;++i) for (unsigned j=0;j<4;++j)
        assert(std::bit_cast<std::uint32_t>(bound.projection[i][j])==read<std::uint32_t>(context+208+i*16+j*4));

    const auto bind=[&](const Cpu &cpu) {return binding::bind_mode17(cpu,observation.clip,session);};
    using enum binding::Refusal;
    auto foreign=c;
    foreign.r[5].d[0]=2;
    assert(bind(foreign).refusal==call);
    store<std::uint64_t>(stack+8,0x1b5240); // matrix owner not recovered on this path
    assert(bind(c).refusal==call);
    store<std::uint64_t>(stack+8,0x1db8e8);
    auto altered=c;
    altered.vu0.vf[23].w[0]=std::bit_cast<std::uint32_t>(bound.projection[3][0]+20000.f);
    altered.vu0.vf[21].w[1]=0x7fc00000u;
    auto shifted=bind(altered);
    assert(shifted.value);
    const auto camera=[](const model::Group &g){return std::get<model::SurfaceDraw>(g.passes[2]).resident->transform.projection;};
    assert(camera(shifted.value->group)==camera(group)); // obsolete VU scratch is not a source
    store(context+144+48,bound.projection[3][0]+20000.f);
    shifted=bind(altered);assert(shifted.value && camera(shifted.value->group)!=camera(group));
    store<std::uint32_t>(context+144+20,0x7fc00000u);
    assert(bind(altered).refusal==projection);
    std::memcpy(g_ram+context+144,flat.vu0.vf+20,64);
    store<std::uint8_t>(gp-26616,0);
    assert(bind(c).refusal==scene);
    store<std::uint8_t>(gp-26616,1);
    store<std::uint16_t>(gp-26614,128);
    assert(bind(c).refusal==surface_layout);
    store<std::uint16_t>(gp-26614,256);
    store<std::uint16_t>(gp-26608,1);
    store<std::int16_t>(gp-26606,41);
    store<std::int16_t>(gp-26604,29);
    store<std::int16_t>(gp-26602,600);
    store<std::int16_t>(gp-26600,401);
    const auto override=bind(c);
    assert(override.value && std::get<model::SurfaceDraw>(override.value->group.passes[2]).scissor->left==41);

    const auto table=read<std::uint32_t>(sprite+8), desc=table+4*20;
    const auto counts=read<std::uint32_t>(desc+12), parts=read<std::uint32_t>(desc+16);
    const auto p0=read<std::uint32_t>(parts);
    const auto count0=read<std::uint8_t>(counts);
    const auto groups=read<std::uint8_t>(desc+8);
    std::memcpy(g_ram+counts+648,g_ram+counts,groups);
    store(desc+12,counts+648); // identical bytes in another animation's row are not owned
    assert(bind(c).refusal==hse_owner);
    store(desc+12,counts);
    store(parts,p0+28); // an unselected group is still part of the authenticated row
    assert(bind(c).refusal==hse_payload);
    store(parts,p0);
    store<std::uint8_t>(counts,count0^1);
    assert(bind(c).refusal==hse_payload);
    store(counts,count0);
    store<std::int16_t>(sprite+124,11); // just beyond this resource's actual table count
    assert(bind(c).refusal==hse_owner);
    store<std::int16_t>(sprite+124,4);
    session.release(id);
    assert(bind(c).refusal==image);
    // The finished group can survive asset retirement and RAM reuse.
    g_ram[p0]=0;
    store<std::uint32_t>(sprite+8,0);
    assert(owned_image->indices[0]==atlas->image->indices[0] &&
           std::get<model::HseDraw>(group.passes[1]).pose->parts[0].x==-30);
    std::cout<<"mode17: pinned pre-author JAL; resident HSE + TIM8; 3 surfaces / 1536 GPU strip instances; raw camera and no author entry or GIF\n";
}
