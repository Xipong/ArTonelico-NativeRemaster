#include "at1_scene_geometry.hpp"
#define main former_side_clip_fixture
#include "native_scene_side_clip.cpp"
#undef main

// The fixture uses the real GIF/GS parser, but has no GS capture/readback
// owner. A transfer through that unrelated boundary must not be exercised.
namespace ps2::gs::gpu {
bool pull_native_capture_page(std::uint8_t *,std::uint32_t,std::uint32_t) { unexpected(); }
}

namespace {
namespace mesh=ps2::at1_scene_geometry;
struct Receiver {
    std::optional<mesh::Work> work;

    mesh::Target target{{11,3},22,33,44};
    mesh::Hooks hooks{this,bind,offer};
    static std::optional<mesh::Binding> bind(void *context,const mesh::Source &source) noexcept {
        auto &s=*static_cast<Receiver *>(context);
        const auto lease=mesh::assets::session().lookup(source.image);
        if (!lease) return {};
        auto material=mesh::author::Material::from_alpha128_tint(source.rgba,
            mesh::author::Material::Blend::source_over);
        material.depth_write=true; // the fixture opens a writable GEQUAL pair
        return mesh::Binding{*lease,s.target,1,{1728*16,1824*16,640,448},0xffffff,material,false};
    }
    static void offer(void *context,mesh::Work &&work) noexcept {
        static_cast<Receiver *>(context)->work=std::move(work);
    }
};
std::vector<std::uint8_t> file(const char *path) {
    std::ifstream f(path,std::ios::binary);
    return {std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>()};
}
std::vector<std::uint8_t> emit(unsigned descriptor,unsigned slot,const Quad &points,bool original_near=false) {
    auto c=cpu();
    auto chart=cpu(); chart.r[4].w[0]=camera;
    for (unsigned i=0;i<4;++i) { Reg128 row{}; row.w[i]=bits(1); st128(camera+80+16*i,row); }
    gen::unit_0015(chart,76u,0);
    check(ld32(camera+1152)==4,"retail clipping chart");
    st32(camera,display); st32(display,kScratchpadBase); st32(display+4,kScratchpadBase);
    st32(display+48,0); st32(display+64,0); st32(display+100,0);
    st32(gp-17172,1);
    st32(list,descriptor); st32(list+368,0);
    st16(list+4,1); st8(poly+336,4); st8(poly+337,0); st8(poly+338,0); st16(poly+340,slot);
    for (unsigned i=0;i<4;++i) {
        st32(poly+4*i,128);
        st128(poly+176+i*16,points[i]);
        const float u=ld16(descriptor+((i==1 || i==2)?6:2))/255.f;
        const float v=ld16(descriptor+(i>=2?8:4))/255.f;
        st128(poly+16+i*16,vec(u,v,1,0));
    }
    const auto texture=textures+320*slot;
    st32(texture,32); st32(texture+4,16); st16(texture+16,1); st16(texture+26,64); st64(texture+32,tex0);
    c.r[4].w[0]=camera; c.r[5].w[0]=list;
    c.vu0.vf[16]=vec(1,0,0,0); c.vu0.vf[17]=vec(0,1,0,0);
    c.vu0.vf[18]=vec(0,0,1,0); c.vu0.vf[19]=vec(0,0,0,1);
    const float k=original_near?64:1;
    c.vu0.vf[20]=vec(k,0,0,0); c.vu0.vf[21]=vec(0,k,0,0);
    c.vu0.vf[22]=vec(2*k,2*k,0,k/1024); c.vu0.vf[23]=vec(0,0,512*k,0);
    gen::unit_0016(c,163u,0);
    check(c.pc==0x100000 && c.r[29].w[0]==sp,"unchanged legacy return");
    return {g_spr,g_spr+(ld32(display)-kScratchpadBase)};
}
}

#ifdef AT1_SCENE_GEOMETRY_WGPU
#include "scene_geometry_wgpu.inc"
#endif

int main(int argc,char **argv) {
    check(argc==3,"retail ELF and extracted TIM args");
    const auto boot=file(argv[1]); check(boot.size()==9974324,"authenticated ELF bytes");
    std::memcpy(g_ram+0x100000,boot.data()+0x1000,9938616);
    const auto entry=ld32(0x887bf0+61*352+12), descriptor=ld32(entry);
    const auto slot=ld16(descriptor);
    const auto original=file(argv[2]);
    check(mesh::assets::session().acquire({slot},original),"real retail material accepted");
    const auto points=quad(-700,700);
    const auto stock=emit(descriptor,slot,points);
    check(stock.size()==48+4*48,"authored classic floor emits one ordinary fan");
    Receiver receiver;
    std::vector<std::uint8_t> bytes;
    {
        mesh::Scope scope(receiver.hooks);
        bytes=emit(descriptor,slot,points);
        check(bytes==stock && receiver.work.has_value(),"hook reads without changing legacy bytes");
    }
    auto &work=*receiver.work;
    check(work.source.image.value==slot && work.source.rgba==std::array<std::uint8_t,4>{128,128,128,128},"live slot and tint");
    const auto &image=work.group.images.at(0);
    auto leased=std::get<mesh::author::Image::Indexed>(image.pixels);
    check(leased->indices.front()==original.at(544) && leased->palette[1]==(original[22]|(original[23]<<8)),"typed lease retains original index and CLUT");
    const auto &draw=std::get<mesh::author::MeshDraw>(work.group.passes.at(0));
    const auto &v=draw.geometry->vertices;
    check(v.size()==4 && draw.count==6 && v[0].clip[0]<-1.f/.75f && v[1].clip[0]>1.f/.75f &&
          v[0].uv[0]==0 && v[2].uv[0]==1 && v[2].uv[1]==1,"uncropped source position/ST cover wide viewport");
    const auto offset=32u;
    const auto fan=std::span<const std::uint8_t>(stock).subspan(offset);
    check(work.old.bank==kScratchpadBase && work.old.offset==offset && work.old.size==fan.size(),
          "real writer bound the exact original fan byte range");
    const mesh::Position pos{work.target,7,15,23,kScratchpadBase,offset,std::uint32_t(fan.size())};
    auto edited=stock;
    auto native=[&](const auto &target,const auto &g){return target==receiver.target &&
        std::get<mesh::author::MeshDraw>(g.passes.at(0)).geometry==draw.geometry;};
    auto legacy=[&](auto data,auto regs) {
        check(data.data()==fan.data(),"original packed data remains authoritative");
        if (regs) std::memcpy(edited.data()+offset+8,&*regs,8);
    };
    auto wrong=pos; ++wrong.target.depth;
    check(!mesh::replace_at(work,pos,wrong,fan,native,legacy) && edited==stock,"foreign depth refuses");
    wrong=pos; ++wrong.write_revision;
    check(!mesh::replace_at(work,pos,wrong,fan,native,legacy) && edited==stock,"rewritten bytes refuse even unchanged");
    check(!mesh::replace_at(work,pos,pos,fan,[](const auto &,const auto &){return false;},legacy) &&
          edited==stock,"renderer refusal retains the real fan");
#ifdef AT1_SCENE_GEOMETRY_WGPU
    verify_wgpu(work,pos,fan,legacy);
#else
    check(mesh::replace_at(work,pos,pos,fan,native,legacy),"certified owner admits actual packet suffix");
#endif
    const auto render=[&](const auto &packet) {
        triangles.clear(); gif::render_reset(); gs::g_state={}; gs::g_state.prmodecont=1;
        gif::render(3,packet.data(),packet.size()/16);
        return triangles.size();
    };
    check(render(stock)==2 && render(edited)==0 && gs::g_state.ctx[0].tex0==tex0,"old draws removed without removing texture setup");
    mesh::assets::session().release({slot});
    check(!mesh::assets::session().lookup(mesh::assets::ImageId{slot}) && leased->indices.front()==original.at(544),"queued image survives owner release");
    receiver.work.reset();
    {
        mesh::Scope scope(receiver.hooks);
        check(emit(descriptor,slot,points)==stock && !receiver.work,"no stale slot fallback");
    }
    std::cout << "retail list/CLUT + exact legacy writer/GIF + typed native geometry + ordered no-kick control\n";
}
