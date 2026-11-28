#include "at1_hse_pose_binding.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on=false;
std::uint32_t g_watch_base{}, g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char *) { assert(false); }
std::uint8_t slow_ld8(std::uint32_t) { throw std::runtime_error("unexpected memory read"); }
std::uint16_t slow_ld16(std::uint32_t) { throw std::runtime_error("unexpected memory read"); }
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("unexpected memory read"); }
std::uint64_t slow_ld64(std::uint32_t) { throw std::runtime_error("unexpected memory read"); }
void slow_ld128(std::uint32_t,Reg128 &) { throw std::runtime_error("unexpected memory read"); }
void slow_st8(std::uint32_t,std::uint8_t) { throw std::runtime_error("unexpected memory write"); }
void slow_st16(std::uint32_t,std::uint16_t) { throw std::runtime_error("unexpected memory write"); }
void slow_st32(std::uint32_t,std::uint32_t) { throw std::runtime_error("unexpected memory write"); }
void slow_st64(std::uint32_t,std::uint64_t) { throw std::runtime_error("unexpected memory write"); }
void slow_st128(std::uint32_t,const Reg128 &) { throw std::runtime_error("unexpected memory write"); }
}

namespace {
using namespace ps2;
namespace b = at1_hse_pose_binding;
namespace geom = at1::hse_geometry;
namespace mat = at1::effect_author;
namespace assets = at1_native_effect_assets;
constexpr unsigned stack=0x1f00000, return_sentinel=0xdeadbeef, registry=0xc265e0;
constexpr unsigned writer=0xae0000-5696, tex_table=0xae0000-5408, sink=0x1800000, file_buffer=0x1700000;
std::filesystem::path asset_dir;
unsigned heap=0xd00000;
std::vector<std::uint8_t> file(const std::filesystem::path &path) {
    std::ifstream f(path,std::ios::binary);
    assert(f);
    return {std::istreambuf_iterator<char>(f),{}};
}
std::string retail_name(unsigned ptr) {
    assert(ptr>0x100000 && ptr<0xa00000);
    const auto *s=reinterpret_cast<const char *>(g_ram+ptr);
    assert(std::memchr(s,0,96));
    std::string name(s);
    assert(name.starts_with("anm/") && name.find("..") == std::string::npos);
    return name;
}
Cpu cpu(unsigned a0, unsigned ra=return_sentinel) {
    Cpu c{};
    c.pc=0x4343; // AOT c.pc is deliberately not the producer label.
    c.budget=1000000;
    c.r[4].d[0]=a0; c.r[29].d[0]=stack; c.r[31].d[0]=ra;
    return c;
}
}

namespace gen {
using namespace ps2;
constexpr unsigned kMaxDepth=192;
void set32(Reg128 &r,std::uint32_t value) { r.sd[0]=static_cast<std::int32_t>(value); }
void fpu_compare(Cpu &c,bool compare) { c.fcr31=compare ? c.fcr31|kFpuCondition : c.fcr31&~kFpuCondition; }
bool preempt(Cpu &) { throw std::runtime_error("unexpected yield"); }
void unit_0009(Cpu &,unsigned,unsigned);
void unit_000A(Cpu &,unsigned,unsigned);
void unit_0003(Cpu &,unsigned,unsigned);
void unit_00B2(Cpu &,unsigned,unsigned);
void unit_00B3(Cpu &,unsigned,unsigned);
void unit_0001(Cpu &,unsigned,unsigned) { throw std::runtime_error("unexpected flush"); }
void unit_0000(Cpu &c,unsigned entry,unsigned) {
    if (entry==299) { // Read exact file named by the original loader from its ELF table.
        const auto hse=file(asset_dir/retail_name(c.r[4].w[0]));
        assert(!hse.empty() && hse.size()<=1u<<20);
        std::ranges::copy(hse,g_ram+file_buffer);
        st32(c.r[5].w[0],hse.size()); set32(c.r[2],file_buffer);
    } else if (entry==69) {
        assert(c.r[4].w[0]==16 && c.r[5].w[0]<1<<20 && heap+c.r[5].w[0]<file_buffer);
        set32(c.r[2],heap); heap+=(c.r[5].w[0]+15)&~15u;
    } else assert(entry==73); // dead fixture file-buffer release
    c.pc=c.r[31].w[0];
}
void unit_00B5(Cpu &c,unsigned entry,unsigned) {
    assert(entry==154 && c.r[4].w[0]+c.r[6].w[0]<=kRamSize && c.r[5].w[0]+c.r[6].w[0]<=kRamSize);
    std::memcpy(g_ram+c.r[4].w[0],g_ram+c.r[5].w[0],c.r[6].w[0]);
    c.pc=c.r[31].w[0];
}
struct Write { unsigned address,part,image; bool rotated; };
std::vector<Write> writes;
std::vector<std::uint32_t> alpha_writes;
unsigned clut_writes{};
void observe_entry(const Cpu &);
#include "hse_pose_retail_units.hpp"
void unit_0009(Cpu &c,unsigned entry,unsigned depth) {
    if (entry==119 || entry==126) actor_load(c,entry,depth);
    else throw std::runtime_error("outside controlled actor loader entry");
}
void unit_000A(Cpu &c,unsigned entry,unsigned depth) {
    if (entry==166) row_init(c,entry,depth);
    else if (entry==176) owner_init(c,entry,depth);
    else if (entry==225) hse_load(c,entry,depth);
    else owner_load(c,entry,depth);
}
void unit_00B3(Cpu &c,unsigned entry,unsigned depth) {
    if (entry==171) reduction(c,entry,depth);
    else if (entry==327) cosine(c,entry,depth);
    else if (entry==362) sine(c,entry,depth);
    else throw std::runtime_error("outside controlled trig reduction");
}
void unit_0003(Cpu &c,unsigned entry,unsigned depth) {
    if (entry==209) { ++clut_writes; texclut(c,entry,depth); }
    else if (entry==249) wrap_alpha(c,entry,depth);
    else if (entry==229) {
        const auto at=ld32(writer);
        assert(at>=sink && at+32<sink+8192);
        set_alpha(c,entry,depth);
        assert(ld64(at+24)==0x42 && ld32(at+20)==128 && ld32(writer)==at+32);
        alpha_writes.push_back(ld32(at+16));
    } else {
        assert(entry==92); // configured indexed image residency service only
        c.pc=c.r[31].w[0];
    }
}
}

namespace {
auto trig(void *, float radians) noexcept -> std::optional<geom::SinCos> {
    // Oracle only. Separate CPU and stack; live ingress cannot enter EE.
    auto c=cpu(0);
    gen::set32(c.r[29],stack-0x10000);
    const auto sample=[&](unsigned entry) {
        gen::set32(c.r[31],return_sentinel);
        c.f[12]=std::bit_cast<std::uint32_t>(radians);
        gen::unit_00B2(c,entry,0);
        assert(c.pc==return_sentinel && c.r[29].w[0]==stack-0x10000);
        return std::bit_cast<float>(c.f[0]);
    };
    return geom::SinCos{sample(287),sample(278)};
}

at1::hse_pose_2d::Scene scene{{1728*16,1824*16,640,448},mat::Scissor{23,17,610,433},0xffffff,
    9,mat::Material::Blend::source_over,{mat::Material::AlphaCompare::greater,0},{0,255,255},true,false};
b::Result observed;

void load_actor(unsigned actor,unsigned id) {
    auto c=cpu(actor);
    gen::actor_load(c,119,0);
    assert(c.pc==return_sentinel);
    gen::set32(c.r[5],id);
    gen::actor_load(c,126,0);
    assert(c.pc==return_sentinel && ld16(actor+122)==id && ld32(actor+8));
    for (unsigned i=0;i<32;++i) {
        const unsigned image=ld16(actor+52+2*i);
        if (image==65535 || assets::session().lookup(assets::ImageId{static_cast<std::uint16_t>(image)})) continue;
        const auto desc=tex_table+320*image;
        const auto name=retail_name(ld32(0x561698+12*image+8));
        const auto tim=file(asset_dir/name);
        assert(tim.size()==66080);
        std::ranges::copy(tim,g_ram+file_buffer);
        auto t=cpu(file_buffer,0x10cb10);
        gen::set32(t.r[5],desc); gen::set32(t.r[6],3);
        t.r[18]=t.r[4]; t.r[17]=t.r[5];
        st32(stack,tim.size());
        assets::pre_tim(t); // shared production decoder and provenance lease
        assert(assets::session().lookup(assets::ImageId{static_cast<std::uint16_t>(image)}));
        st32(desc,0xffffffff); // stubbed residency check, never used to look up art
    }
}

unsigned cases{}, records{}, rotated{}, axis{};
b::Bound compare(unsigned actor,unsigned anim,unsigned cel,unsigned ra,int x,int y,int z,
                 float sx,float sy,int turn,unsigned flags,unsigned style) {
    st16(actor+124,anim); st16(actor+126,cel); st16(actor+128,11);
    st16(actor+12,x); st16(actor+14,y); st32(actor+16,z);
    st32(actor+116,0x697f3e55);
    st8(actor+131,style); st16(actor+132,turn);
    st32(actor+140,std::bit_cast<std::uint32_t>(sx)); st32(actor+144,std::bit_cast<std::uint32_t>(sy));
    st32(actor+148,flags); st32(writer,sink); st32(writer+48,0);
    scene.draw_order=9+cases;
    const std::vector<std::uint8_t> actor_before(g_ram+actor,g_ram+actor+152);
    auto c=cpu(actor,ra);
    gen::writes.clear(); gen::alpha_writes.clear(); gen::clut_writes=0;
    gen::draw(c,146,0);
    assert(observed.value && observed.refusal==b::Refusal::none);
    assert(c.pc==ra && c.r[29].w[0]==stack && std::ranges::equal(actor_before,std::span{g_ram+actor,152u}));
    auto out=std::move(*observed.value);
    assert(out.actor==actor && out.caller==ra && out.animation==anim && out.cel==cel &&
        out.actor_depth==z && out.draw_order==scene.draw_order && out.fog==255 && !out.clut_selector);
    assert(out.group.surfaces.size()==1 && out.group.surfaces[0].clip.x16==scene.chart.x16 &&
        out.group.surfaces[0].clip.y16==scene.chart.y16 && out.group.surfaces[0].clip.width==scene.chart.width &&
        out.group.surfaces[0].clip.height==scene.chart.height);
    assert(out.image_keys.size()==out.group.images.size());
    assert(out.group.passes.size()==gen::writes.size() && !gen::writes.empty() &&
           out.pose.parts.size()==gen::writes.size() && gen::clut_writes==1);
    assert(gen::alpha_writes==(style==1 ? std::vector<std::uint32_t>{} : std::vector<std::uint32_t>{0x48,0x44}));
    const auto start=ld32(ld32(actor+8)+20*anim+4)-12;
    for (unsigned i=0;i<gen::writes.size();++i) {
        const auto &w=gen::writes[i];
        const auto &q=std::get<mat::ImageQuad>(out.group.passes[i]);
        auto word=[&](unsigned at){ return ld32(w.address+at); };
        assert(w.address>=sink && w.address+(w.rotated?176:112)<=ld32(writer));
        assert(q.target==0 && q.image==w.image && out.pose.parts[i].offset==w.part-start);
        assert(q.scissor && q.scissor->left==23 && q.scissor->top==17 && q.scissor->right==610 && q.scissor->bottom==433);
        for (unsigned chan=0;chan<4;++chan) assert(q.material.tint[chan]==word(32+4*chan)/128.f);
        assert(q.material.alpha==scene.alpha_test && q.material.depth_write==scene.depth_write);
        assert(q.material.blend==(style==3 ? mat::Material::Blend::additive : *scene.inherited_blend));
        for (unsigned j=0;j<4;++j) {
            const auto xp=w.rotated?j:j%2, yp=w.rotated?j:j/2;
            const auto &v=q.vertices[j];
            assert(v.x16==static_cast<int>(word(64+32*xp)) && v.y16==static_cast<int>(word(68+32*yp)));
            assert(v.u16==static_cast<int>(word(48+32*xp)) && v.v16==static_cast<int>(word(52+32*yp)));
            assert(v.z==static_cast<int>(word(72+32*xp)) && v.z==out.authored_depth);
        }
        w.rotated ? ++rotated : ++axis;
    }
    for (unsigned i=0;i<out.image_keys.size();++i) {
        const auto &im=out.group.images[i];
        const auto lease=assets::session().lookup(assets::ImageId{im.ordinal});
        assert(lease && lease->key==out.image_keys[i] && lease->image==std::get<mat::Image::Indexed>(im.pixels));
    }
    records+=gen::writes.size(); ++cases;
    return out;
}
}

void gen::observe_entry(const Cpu &c) {
    // Binding may be installed here only after compile-time pin and duplicate
    // label checks. It observes the original call and never controls it.
    observed=b::bind_entry(c,g_ram,scene,assets::session(),{nullptr,trig});
}

int main(int argc,char **argv) {
    assert(argc==3);
    asset_dir=argv[2];
    const auto elf=file(argv[1]);
    assert(elf.size()>=0x1000+9938616);
    std::copy_n(elf.begin()+0x1000,9938616,g_ram+0x100000);
    for (const auto ra:b::direct_returns) assert(ld32(ra-8)==b::jal_word);
    for (unsigned i=0;i<32;++i) st16(registry+20*i,0xffff); // empty runtime registry
    constexpr unsigned boss=0x13000, person=0x13200;
    load_actor(boss,0); load_actor(person,309);
    const auto b01=compare(boss,0,0,0x1db7f0,320,224,1000,1,1,0,0,1);
    assert(b01.pose.parts.size()==13 && b01.image_keys.size()==2);
    compare(boss,0,0,0x1253bc,330,218,2000,.75f,1.25f,137,2,3);
    // Same actual producer, another resource, several cels and both writers.
    for (unsigned cel=19;cel<=22;++cel)
        assert(compare(person,0,cel,0x1db7f0,320,220,3300,.5f,.5f,0,0,1).pose.parts.size()==19);
    scene.inherited_blend=mat::Material::Blend::additive;
    assert(compare(person,4,31,0x12f990,32700,31600,6410,.625f,1.25f,-213,16|4,1).pose.parts.size()==3);
    assert(rotated && axis);

    // Disable a real image slot in a controlled record: only its parts are
    // skipped (the others must still match writer order); fade one live part.
    const auto slot=b01.pose.parts.front().flags>>14&31;
    const auto old_slot=ld16(boss+52+2*slot);
    st16(boss+52+2*slot,0xffff);
    const auto wanted=std::ranges::find_if(b01.pose.parts,[&](auto &p){return ((p.flags>>14)&31)!=slot;});
    assert(wanted!=b01.pose.parts.end());
    const auto blob=ld32(ld32(boss+8)+4)-12;
    st32(blob+wanted->offset+20,(wanted->flags&~1023u)|512); // very visible per-part alpha loss
    const auto filtered=compare(boss,0,0,0x1253bc,330,218,2000,.75f,1.25f,0,4,3);
    assert(filtered.pose.parts.size()<13);
    st16(boss+52+2*slot,old_slot);
    st32(blob+wanted->offset+20,wanted->flags);

    auto c=cpu(boss,0x1253bc);
    const auto bind=[&]{return b::bind_entry(c,g_ram,scene,assets::session(),{nullptr,trig});};
    const auto refused=[&](b::Refusal expected){ const auto r=bind(); assert(!r.value && r.refusal==expected); };
    c.r[31].d[0]|=1ull<<32; refused(b::Refusal::entry); c=cpu(boss,0x1253bc);
    gen::set32(c.r[31],0x17ad90); refused(b::Refusal::entry); c=cpu(boss,0x1253bc);
    st32(0x1253bc-8,0); refused(b::Refusal::entry); st32(0x1253bc-8,b::jal_word);
    st8(boss+130,1); refused(b::Refusal::style); st8(boss+130,0);
    st16(boss+120,254); refused(b::Refusal::style); st16(boss+120,255);
    st8(boss+131,1); scene.inherited_blend.reset(); refused(b::Refusal::style);
    st8(boss+131,0); refused(b::Refusal::style); st8(boss+131,3);
    st8(boss+119,0); refused(b::Refusal::inactive); st8(boss+119,105);
    st16(boss+126,65535); refused(b::Refusal::actor); st16(boss+126,0);
    st16(registry,4); refused(b::Refusal::hse_owner); st16(registry,0);
    const auto row=ld32(registry+8), ptr=ld32(row+4);
    st32(row+4,ptr+28); refused(b::Refusal::hse_payload); st32(row+4,ptr);
    scene.scissor=mat::Scissor{30,0,10,100}; refused(b::Refusal::scene);
    scene.scissor.reset();
    const auto depth=scene.depth_max;
    scene.depth_max=1; refused(b::Refusal::geometry); scene.depth_max=depth;
    st16(boss+132,137);
    const auto without_trig=b::bind_entry(c,g_ram,scene,assets::session());
    assert(!without_trig.value && without_trig.refusal==b::Refusal::geometry);
    st16(boss+132,0);
    const auto retained=bind();
    assert(retained.value && !std::get<mat::ImageQuad>(retained.value->group.passes[0]).scissor);
    assets::session().release(retained.value->image_keys.back().id); refused(b::Refusal::image);
    assets::session().reset();
    assert(std::get<mat::Image::Indexed>(retained.value->group.images.back().pixels)->indices.size()==256*256);
    std::cout << "HSE source: " << cases << " pose calls, " << records << " parts (" << axis << " axis / "
              << rotated << " rotated); two retail owners with original AOT loaders and writer\n";
}
