#include "at1_battle_particle_binding.hpp"
#include "at1_battle_particle_ingress.hpp"
#include <cassert>
#include <iterator>

namespace binding=ps2::at1_battle_particle_binding;
namespace assets=ps2::at1_native_effect_assets;
namespace model=at1::effect_author;
namespace ps2 {
constexpr unsigned actor=0x148cfd0, ctx=0xade9c0, stack=0x1ff0000;
constexpr unsigned source=0x1200000, foreign_allocation=0x1400000;
constexpr unsigned table=0xadeae0, bank=kScratchpadBase, selector=0x00c26520+44, list=0x1500000;
unsigned resource{}, flushes{}, texture_touches{}, emitted{}, recipe_selects{};
unsigned backing() { return 0x1300000+0x10000*(resource-assets::eff1_id); }
bool poison_copy{}, capture_pair{};
std::optional<binding::AuthoredRotated> captured;
std::array<std::optional<binding::AuthoredRotated>,2> pair;
std::array<binding::source::Evaluation,2> pair_geometry;
unsigned pair_size{};
void run_particle(Cpu &,unsigned,unsigned);
void run_list(Cpu &,unsigned,unsigned);
void run_parser(Cpu &,unsigned,unsigned);
void run_unload(Cpu &,unsigned,unsigned);
void run_cos(Cpu &,unsigned,unsigned);
void run_math(Cpu &,unsigned,unsigned);

namespace at1_battle_particle_ingress {
void record_rotated(const Cpu &c) noexcept {
    assert(ld64(c.r[29].w[0]+104)==0x163658);
    assert(!binding::read_projected_call(c)); // do not broaden the old Hypnos cut
    auto typed=binding::author_rotated(c,assets::session());
    assert(typed);
    auto foreign=c;
    set32(foreign.r[20],233);
    assert(!binding::author_rotated(foreign,assets::session()));
    auto sp=c.r[29].w[0];
    const auto owner=ld64(sp+80);
    st64(sp+80,0);
    assert(!binding::author_rotated(c,assets::session()));
    st64(sp+80,owner);
    if (capture_pair) {
        assert(pair_size<pair.size());
        const auto call=binding::read_rotated_call(c);
        assert(call);
        pair_geometry[pair_size]={call->input.particle,call->cosine};
        pair[pair_size++]=std::move(typed);
    } else captured=std::move(typed);
    ++emitted;
}
}
void unit_0018(Cpu &c,unsigned entry,unsigned depth) {
    assert(entry==128); run_particle(c,entry,depth);
}
void unit_0001(Cpu &c,unsigned entry,unsigned) {
    assert(entry==259 && c.r[31].w[0]==0x16267c && c.r[4].w[0]==ctx);
    assert(!captured); // reserve and draw in the new bank after real flush edge
    st32(ctx,bank+0x2000); st32(ctx+4,bank+0x2000);
    ++flushes; c.pc=c.r[31].w[0];
}
void unit_0003(Cpu &c,unsigned entry,unsigned) {
    const auto ra=c.r[31].w[0];
    if (entry==249) {
        assert(ra==0x16364c || ra==0x163674 || ra==0x162340);
        recipe_selects+=ra==0x16364c;
        st32(selector,c.r[5].w[0]); st32(selector+4,c.r[6].w[0]);
    } else if (entry==175) {
        assert(ra==0x162604); ++texture_touches;
    } else if (entry==65) {
        assert(ra==0x10d0e0 && c.r[4].w[0]==resource);
    } else {
        assert(entry==253 && (ra==0x163620 || ra==0x163680));
    }
    c.pc=ra;
}
void unit_00B2(Cpu &c,unsigned entry,unsigned depth) { assert(entry==278); run_cos(c,entry,depth); }
void unit_00B3(Cpu &c,unsigned entry,unsigned depth) { assert(entry==327); run_math(c,entry,depth); }
void unit_0000(Cpu &c,unsigned entry,unsigned) {
    if (entry==69) {
        assert(c.r[31].w[0]==0x10d604 && c.r[5].w[0]==assets::effect_tim2_bytes);
        set32(c.r[2],backing());
    } else assert(entry==73 && c.r[31].w[0]==0x10d0f4 && c.r[4].w[0]==backing());
    c.pc=c.r[31].w[0];
}
void unit_0090(Cpu &c,unsigned entry,unsigned) {
    assert(entry==314 && c.r[31].w[0]==0x10d610); c.pc=c.r[31].w[0];
}
void unit_00B5(Cpu &c,unsigned entry,unsigned) {
    const auto ra=c.r[31].w[0];
    const auto allocation=backing();
    assert(entry==154 && ra==0x10d624 && c.r[4].w[0]==(0x20000000|allocation) &&
           c.r[5].w[0]==(0x20000000|source) && c.r[6].w[0]==assets::effect_tim2_bytes);
    std::copy_n(g_ram+source,assets::effect_tim2_bytes,g_ram+allocation);
    if (poison_copy) g_ram[allocation+0x40]^=1;
    c.pc=ra;
}
void unit_0002(Cpu &c,unsigned entry,unsigned) {
    assert(entry==217 || entry==236);
    assert(!assets::session().resident_tim2({static_cast<std::uint16_t>(resource)}));
    c.pc=c.r[31].w[0]; // external TIM2 descriptor setup/upload, not the parser's lease hooks
}

void check_packet(const binding::AuthoredRotated &typed, unsigned packet) {
    const auto d=table+320u*typed.original.key.id.value;
    assert(ld64(packet+16)==ld64(d+32));
    for (unsigned k=0;k<4;++k) {
        const auto pos=packet+64+32*k;
        const auto &v=typed.vertices[k];
        assert(v.x16==int(ld32(pos)) && v.y16==int(ld32(pos+4)) && v.z==int(ld32(pos+8)>>4));
        assert(v.u16==int(ld32(pos-16)) && v.v16==int(ld32(pos-12)));
        assert(typed.tint[k]==ld32(packet+32+4*k));
    }
}
}

int main(int argc,char **argv) {
    assert(argc==4);
    std::ifstream elf(argv[1],std::ios::binary);
    elf.seekg(0x1000);
    assert(elf.read(reinterpret_cast<char*>(g_ram+0x100000),9938616));
    const auto setf=[](unsigned offset,float f){st32(actor+offset,std::bit_cast<unsigned>(f));};
    std::array<std::optional<binding::AuthoredRotated>,2> holds;
    for (const auto id : {assets::eff1_id,assets::eff2_id}) {
        const unsigned i=id-assets::eff1_id, d=table+320u*id;
        resource=id;
        const auto allocation=backing();
        const assets::ImageId image_id{id};
        std::ifstream f(argv[2+i],std::ios::binary);
        const std::vector<std::uint8_t> tim{std::istreambuf_iterator<char>(f),{}};
        assert(tim.size()==assets::effect_tim2_bytes);
        std::copy(tim.begin(),tim.end(),g_ram+source);
        st32(stack,tim.size());
        st32(0x00ad0000-10648,source+16); // retain the real parser's private-copy branch
        const auto parse=[&] {
            Cpu c{}; c.budget=10000;
            set32(c.r[4],source); set32(c.r[5],d); set32(c.r[6],3);
            set32(c.r[17],d); set32(c.r[18],source);
            set32(c.r[29],stack); set32(c.r[31],0x10cafc);
            run_parser(c,153,0);
            assert(c.pc==0x10cafc && c.r[29].w[0]==stack && c.r[2].d[0]==1);
        };
        parse();
        auto atlas=assets::session().resident_tim2(image_id);
        assert(atlas && ld32(d+0x54)==allocation);
        const auto first=atlas->material.generation;
        poison_copy=true; parse(); // parser returns OK but the private copy is not the authored image
        assert(!assets::session().resident_tim2(image_id) && !assets::session().lookup_rgba(image_id));
        poison_copy=false; parse();
        atlas=assets::session().resident_tim2(image_id);
        assert(atlas && atlas->material.generation>first);
        const auto pixels=std::get<model::Image::Rgba>(atlas->material.pixels);
        assert(pixels && pixels->width==128 && pixels->height==128 && atlas->material.linear &&
               atlas->material.sampling==model::Image::Sampling::straight_alpha128);
        unsigned max_alpha=0;
        for (unsigned j=0;j<128*128;++j) {
            const auto index=tim[0x40+j];
            const unsigned slot=(index/32)*32+(index%8)+((index/8)%2)*16+((index/16)%2)*8;
            const auto &p=pixels->pixels[j];
            assert(std::equal(p.begin(),p.end(),tim.begin()+0x4040+4*slot));
            max_alpha=std::max(max_alpha,unsigned(p[3]));
        }
        assert(max_alpha==(id==231 ? 255u : 128u));
        std::fill_n(g_ram+source,tim.size(),0xcc); // decompressor buffer is no longer owned
        st32(d+0x54,foreign_allocation);
        assert(!assets::session().resident_tim2(image_id));
        st32(d+0x54,allocation);
        st32(d,0); st16(d+16,0);
        // Deliberately use different page addresses: the typed author must
        // bind by descriptor + allocation lineage, not by the live TEX0 pair.
        st64(d+32,0x20059605dd30b640ULL+i);
        st16(actor+8,id); st8(actor+12,2+i);
        setf(0x10,i ? .412f : -.312f); setf(0x70,108.f); setf(0x74,91.f);
        setf(0xb0,2083.51f); setf(0xb4,2031.93f); setf(0xb8,2293.51f); setf(0xbc,3.33f);
        st32(actor+0x40,70); st32(actor+0x44,20); st32(actor+0x48,150); st32(actor+0x4c,67+i);
        st32(actor+0x60,24); st32(actor+0x64,776); st32(actor+0x68,264); st32(actor+0x6c,1016);
        st32(list+0x10000+48,actor); st32(actor,0); st32(actor+4,1);
        st32(ctx,bank); st32(ctx+4,bank); st32(ctx+48,i ? 501 : 0);
        st32(ctx+100,0);
        Cpu c{}; c.vu0.vf[0].f[3]=1.f; c.budget=10000;
        set32(c.r[4],ctx); set32(c.r[5],list); set32(c.r[29],stack); set32(c.r[31],0x100000);
        captured.reset(); run_list(c,161,0);
        assert(c.pc==0x100000 && c.r[29].w[0]==stack);
        assert(captured);
        assert(captured->original.material.generation==atlas->material.generation && captured->original.key.id==image_id &&
               captured->owner==binding::DrawOwner::particle_list && captured->draw_mode==2+i && captured->fog==255);
        check_packet(*captured,ld32(ctx+4));
        holds[i]=std::exchange(captured,{});
    }
    assert(emitted==2 && texture_touches==2 && flushes==1);
    assert(holds[0]->original.material.generation!=holds[1]->original.material.generation);
    const auto a=std::get<model::Image::Rgba>(holds[0]->original.material.pixels);
    const auto b=std::get<model::Image::Rgba>(holds[1]->original.material.pixels);
    assert(a!=b && a->pixels!=b->pixels);

    // The retail direct list can author both leases under one source recipe
    // selection and one DMA prefix. This proves the source join, not the
    // inherited GS register values or the live decoded/latch contents.
    constexpr unsigned second=actor+192;
    std::copy_n(g_ram+actor,192,g_ram+second);
    st32(actor,second); st16(actor+8,assets::eff1_id); st8(actor+12,3);
    st16(second+8,assets::eff2_id); st8(second+12,3); st32(second+0x4c,99);
    st32(ctx,bank); st32(ctx+4,bank); st32(ctx+48,0);
    Cpu c{}; c.vu0.vf[0].f[3]=1.f; c.budget=10000;
    set32(c.r[4],ctx); set32(c.r[5],list); set32(c.r[29],stack); set32(c.r[31],0x100000);
    recipe_selects=0; capture_pair=true; run_list(c,161,0);
    assert(c.pc==0x100000 && c.r[29].w[0]==stack && pair_size==2 && recipe_selects==1);
    assert(ld32(ctx+48)==22 && ld32(ctx)==bank+22*16 && flushes==1 && texture_touches==4);
    for (unsigned i=0;i<pair.size();++i) {
        unsigned at=bank+i*11*16;
        assert(ld64(at)==0xa0ba400000008001ULL && ld64(at+8)==0xffffff4343434316ULL);
        assert(pair[i]->original.key==holds[i]->original.key && pair[i]->draw_mode==3 && pair[i]->fog==255 &&
               pair[i]->original.material.generation==holds[i]->original.material.generation);
        check_packet(*pair[i],at);
        resource=pair[i]->original.key.id.value;
        set32(c.r[4],resource); set32(c.r[31],0x100000);
        run_unload(c,125,0);
        assert(!assets::session().resident_tim2({static_cast<std::uint16_t>(resource)}));
        std::fill_n(g_ram+backing(),assets::effect_tim2_bytes,0xdd);
        assert(std::get<model::Image::Rgba>(pair[i]->original.material.pixels)->pixels.size()==16384);
    }
    namespace source_author=binding::source;
    const model::ClipTransform chart{1728*16,1824*16,640,448};
    // Use the actual typed instances in their original order. Both retired
    // guest allocations have already been overwritten; only the leases remain.
    auto a0=source_author::BoundEvaluation{&pair_geometry[0],&pair[0]->original.material};
    auto a1=source_author::BoundEvaluation{&pair_geometry[1],&pair[1]->original.material};
    const std::array draws{a0,a1,a0};
    const auto group=source_author::author_ordered(chart,{},draws);
    assert(group && group->images.size()==2 && group->passes.size()==3);
    for (unsigned i=0;i<draws.size();++i) {
        const auto &pass=std::get<model::ImageQuad>(group->passes[i]);
        const auto &authored=*pair[i==1];
        assert(pass.image==authored.original.material.ordinal && pass.material.rgb_weight==255);
        for (unsigned v=0;v<pass.vertices.size();++v) {
            const auto &x=pass.vertices[v], &y=authored.vertices[v];
            assert(x.x16==y.x16 && x.y16==y.y16 && x.z==y.z && x.u16==y.u16 && x.v16==y.v16);
            assert(pass.material.tint[v]*128.f==authored.tint[v]);
        }
    }
    auto changed=pair[0]->original.material;
    ++changed.generation;
    const std::array conflict{a0,a1,source_author::BoundEvaluation{&pair_geometry[0],&changed}};
    assert(!source_author::author_ordered(chart,{},conflict));
    std::cout << "2 retail TIM2 lifetimes, 32768 exact RGBA samples, mixed 231/232 AOT list: one recipe, two contiguous 11-QWC EOPs\n";
}
