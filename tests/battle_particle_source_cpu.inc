#include "at1_battle_particle_binding.hpp"
#include "at1_battle_particle_ingress.hpp"
#include "at1_native_effect_assets.hpp"
#include "authored_scene.hpp"
#include "battle_particle_ordered.hpp"
#include <cassert>
#include <iterator>

namespace binding=ps2::at1_battle_particle_binding;
namespace source=at1::battle_particle_source;
namespace model=at1::effect_author;
namespace assets=ps2::at1_native_effect_assets;
namespace ingress=ps2::at1_battle_particle_ingress;
namespace scene=ps2::gs::authored_scene;
namespace ps2 {
constexpr unsigned actor=0x1000000, context=0x1100000, packet=kScratchpadBase, stack=0x1ff0000;
constexpr unsigned tim_address=0x1200000, table=0xadeae0+320*binding::eff1_id;
constexpr std::uint64_t material=0x20059705dd30b740;
constexpr assets::ImageId image_id{binding::eff1_id};
bool render_admits=true, wrong_layout=false, handler=false;
std::uint64_t frame_number=42;
std::uint64_t frame_count() { return frame_number; }
namespace kernel { int current_thread() {return 1;} bool in_handler() {return handler;} }
#ifndef AT1_ORDERED_PARTICLE_FIXTURE
bool batch_author=false;
unsigned posted{};
std::optional<model::Group> staged;
std::vector<unsigned> order;
std::vector<std::uint8_t> delivered;
void legacy(const std::uint8_t *bytes,std::uint32_t count) {
    if (!batch_author) return;
    order.push_back(count);
    delivered.insert(delivered.end(),bytes,bytes+16*count);
}
namespace gif { bool native_ui_transfer_ready() {return true;} }
namespace gs::battle_particle_ordered {
bool offer(transport::Stamp,::at1::effect_author::Group &&,std::span<const std::uint8_t>) { std::abort(); }
}
namespace gs::queue {
Role &role() {static Role result=Role::Emulation; return result;}
bool active() {return true;}
bool vu_active() {return false;}
Ring &outbox() {static Ring result; return result;}
void Ring::publish() {assert(false);}
void wait(std::atomic<std::uint32_t> &,std::uint32_t) {assert(false);}
void notify(std::atomic<std::uint32_t> &) {}
bool Ring::try_post(Type type,std::uint32_t a,std::uint32_t b,const void *data,std::uint32_t bytes) noexcept {
    assert(type==kAuthoredScene && !a && !b && bytes==sizeof(scene::Command));
    const auto cmd=*static_cast<const scene::Command *>(data);
    auto stamp=scene::source_stamp(frame_count());
    if (wrong_layout) ++stamp.layout;
    assert(cmd.requires_receipt && cmd.cutover==scene::Cutover::battle_particle);
    ++posted;
    if (batch_author) order.push_back(0);
    scene::receive(cmd,stamp,[](const auto &work) {
        if (render_admits) staged=work.group;
        return render_admits;
    });
    return true;
}
}
#endif
void unit_0018(Cpu &,unsigned);
void unit_0018(Cpu &c,unsigned entry,unsigned depth) { assert(entry==128); unit_0018(c,depth); }
void run_particle_list(Cpu &,unsigned);
void run_sorter_rotated(Cpu &,unsigned);
void spawn_particle(Cpu &);
void advance_particle(Cpu &);
void link_particle(Cpu &);
void clear_particles(Cpu &);
void unit_00B2(Cpu &,unsigned,unsigned);
void unit_00B3(Cpu &,unsigned,unsigned);
void unit_0001(Cpu &,unsigned,unsigned) { assert(false && "unexpected scratch flush"); }
void unit_0003(Cpu &c,unsigned entry,unsigned) {
    // These are opaque legacy state/texture-use edges for the geometry oracle.
    const auto ra=c.r[31].w[0];
    if (entry==249) {
        assert(((ra==0x162340 || ra==0x16364c) && c.r[5].w[0]==3 && c.r[6].w[0]>0) ||
               (ra==0x163674 && c.r[5].w[0]==1 && c.r[6].w[0]==128));
        st32(0xc26520+44,c.r[5].w[0]);
    } else {
        assert((entry==175 && ra==0x162604) || (entry==253 && (ra==0x163620 || ra==0x163680)));
    }
    c.pc=c.r[31].w[0];
}
}

static void check_staging(const Cpu &c) {
    const auto call=binding::read_rotated_call(c);
    assert(call && (call->owner==binding::DrawOwner::particle_list ||
                    (call->input.image==binding::eff1_id && binding::read_projected_call(c))));
    auto bad=c; set32(bad.r[31],0x163658); assert(!binding::read_projected_call(bad));
    if (!handler) ingress::record_rotated(c);
}

#ifdef AT1_ORDERED_PARTICLE_FIXTURE
#include "battle_particle_ordered_cpu.inc"
#endif

int main(int argc,char **argv) {
#ifdef AT1_ORDERED_PARTICLE_FIXTURE
    assert(argc==4);
#else
    assert(argc==3);
#endif
    std::ifstream elf(argv[1],std::ios::binary), tex(argv[2],std::ios::binary);
    elf.seekg(0x1000);
    assert(elf.read(reinterpret_cast<char*>(g_ram+0x100000),9938616));
    const std::vector<std::uint8_t> tim2{std::istreambuf_iterator<char>(tex),{}};
    // Exercise both authenticated loader entry ABIs, not the TIM2 format alone.
    std::copy(tim2.begin(),tim2.end(),g_ram+tim_address);
    st32(stack,tim2.size()); st16(table+0x50,1);
    const auto loaded=[&](unsigned ra) {
        Cpu parser{};
        const auto sp=stack-80;
        st64(sp+72,ra); st32(table+0x54,tim_address); st16(table+0x52,1);
        set32(parser.r[29],sp); set32(parser.r[2],1);
        set32(parser.r[16],table+320); set32(parser.r[19],tim_address);
        set32(parser.r[21],1); set32(parser.r[22],3);
        assets::finish_tim2(parser);
    };
    Cpu loader{};
    set32(loader.r[4],tim_address); set32(loader.r[5],table); set32(loader.r[6],3);
    set32(loader.r[16],table); set32(loader.r[17],tim_address);
    set32(loader.r[29],stack); set32(loader.r[31],0x19edf4);
    assets::foreign_tim(loader);
    const auto first=assets::session().lookup_rgba(image_id);
    assert(first && !assets::session().resident_tim2(image_id));
    loaded(0x19edf4);
    assert(assets::session().resident_tim2(image_id));
    auto named=loader;
    set32(named.r[17],table); set32(named.r[18],tim_address); set32(named.r[31],0x10cafc);
    assets::foreign_tim(named);
    assert(!assets::session().resident_tim2(image_id));
    loaded(0x10cafc);
    assert(assets::session().resident_tim2(image_id)->material.generation>first->material.generation);
    st32(stack,tim2.size()-1); assets::foreign_tim(named);
    assert(!assets::session().lookup_rgba(image_id));
    st32(stack,tim2.size()); g_ram[tim_address+65]^=1; assets::foreign_tim(loader);
    assert(!assets::session().lookup_rgba(image_id));
    g_ram[tim_address+65]^=1; assets::foreign_tim(loader);
    loaded(0x19edf4);
    const auto current=assets::session().resident_tim2(image_id);
    assert(current && current->material.generation!=first->material.generation);
    const auto atlas=std::get<model::Image::Rgba>(current->material.pixels);
    assert(atlas!=std::get<model::Image::Rgba>(first->material.pixels));
    std::fill_n(g_ram+tim_address,tim2.size(),0xcd); // poison the legacy allocation
    assert(atlas && atlas->width==128 && atlas->height==128);
    assert(std::ranges::any_of(atlas->pixels,[](const auto &v){return v[3]==255 && v[0]>200;}));
    assert(std::ranges::any_of(atlas->pixels,[](const auto &v){return v[3]==0 && v[0]!=0;}));

    st32(0xc26aa0,0); st32(table,0); st16(table+16,0); st64(table+32,material);
    st32(context,packet); st32(context+4,packet); st64(stack,0x12f230);
    st16(table+0x52,1); st16(actor+8,binding::eff1_id); st8(actor+12,3);
    scene::layout.store(1);
    const auto setf=[](unsigned at,float f) { st32(actor+at,std::bit_cast<unsigned>(f)); };
    const std::array<unsigned,4> uv{24,776,264,1016};
    st32(actor+0x60,uv[0]); st32(actor+0x64,uv[1]); st32(actor+0x68,uv[2]); st32(actor+0x6c,uv[3]);
#ifdef AT1_ORDERED_PARTICLE_FIXTURE
    std::ifstream tex2(argv[3],std::ios::binary);
    const std::vector<std::uint8_t> tim2_second{std::istreambuf_iterator<char>(tex2),{}};
    return run_ordered(tim2_second);
#else
    std::vector<source::Evaluation> particles;
    for (const float angle:{-.78f,-.432f,-.08f,.0003f,.29f,.512f,.758f}) {
        for (const float w:{1.f,3.33f,7.f}) {
            st32(context,packet); st32(context+48,0);
            setf(0x10,angle); setf(0x70,173.91f+w); setf(0x74,115.71f-w);
            setf(0xb0,2083.511f+w); setf(0xb4,2031.927f-w); setf(0xb8,2293.51f); setf(0xbc,w);
            st32(actor+0x40,70); st32(actor+0x44,20); st32(actor+0x48,150);
            st32(actor+0x4c,66+particles.size());
            Cpu c{};
            c.vu0.vf[0].f[3]=1.f; c.budget=10000;
            set32(c.r[4],context); set32(c.r[5],actor);
            set32(c.r[16],actor); set32(c.r[17],context); // sorter s0 / s1
            set32(c.r[29],stack); set32(c.r[31],0x12f950);
            const auto p=binding::read(c);
            assert(p && ld32(context)==packet);
            unit_0018(c,0);
            assert(c.pc==0x12f950 && c.r[29].w[0]==stack && ld32(context)==packet+176);
            assert(ld64(packet)==0xa0ba400000008001ULL && ld64(packet+8)==0xffffff4343434316ULL && ld64(packet+16)==material);
            assert(ingress::deliver_ordered(0x80000000,{g_spr,176},legacy));
            ingress::retire_transfer(0x80000000,176);
            assert(staged && staged->passes.size()==1);
            const auto &draw=std::get<model::ImageQuad>(staged->passes[0]);
            assert(draw.image==binding::eff1_id && draw.material.rgb_weight==255 &&
                   draw.material.blend==model::Material::Blend::modulated_add_rgb && !draw.material.depth_write);
            assert(!draw.scissor && "battle particle projected a second 4:3 scissor over the world");
            for (unsigned i=0;i<4;++i) {
                const auto &v=draw.vertices[i];
                const auto pos=packet+64+32*i;
                assert(v.x16==int(ld32(pos)) && v.y16==int(ld32(pos+4)) && v.z==int(ld32(pos+8)>>4));
                assert(ld32(pos+12)==4080);
                assert(v.u16==int(ld32(pos-16)) && v.v16==int(ld32(pos-12)));
                assert(draw.material.tint[i]*128.f==ld32(packet+32+4*i));
            }
            particles.push_back({p->particle,std::cos(angle)}); // geometry admission controls below only
        }
    }
    // A complete unrelated GIF packet precedes two contiguous native sources;
    // the old tag/address state is copied only after the native work is owned.
    batch_author=true;
    st64(packet,0x1000000000008001ULL); st64(packet+8,0xe); st64(packet+24,0x42);
    st32(context,packet+32); st32(context+48,2);
    const auto emit_particle=[&] {
        Cpu c{}; c.vu0.vf[0].f[3]=1.f; c.budget=10000;
        set32(c.r[4],context); set32(c.r[5],actor); set32(c.r[16],actor); set32(c.r[17],context);
        set32(c.r[29],stack); set32(c.r[31],0x12f950);
        unit_0018(c,0);
        assert(c.pc==0x12f950 && c.r[29].w[0]==stack);
    };
    emit_particle(); emit_particle();
    st64(packet+24*16,0x8000);
    const std::span<const std::uint8_t> mixed(g_spr,25*16);
    const std::vector<std::uint8_t> original(mixed.begin(),mixed.end());
    constexpr unsigned dma=0x80000000;
    assert(!ingress::deliver_ordered(dma,mixed.first(20*16),legacy)); // truncated native tail
    wrong_layout=true;
    assert(ingress::deliver_ordered(dma,mixed,legacy));
    assert((order==std::vector<unsigned>{2,0,23}) && delivered==original);
    wrong_layout=false;
    order.clear(); delivered.clear();
    assert(ingress::deliver_ordered(dma,mixed,legacy));
    assert((order==std::vector<unsigned>{2,0,22,1}) && staged && staged->passes.size()==2);
    auto expected=original;
    const std::uint64_t no_kick=0xffffffc3c3c3c316ULL;
    for (auto i : {2,13}) std::memcpy(expected.data()+16*i+8,&no_kick,8);
    assert(delivered==expected && std::ranges::equal(mixed,original));
    const auto owner=packet+13*16+8;
    st64(owner,ld64(owner)); // a foreign identical store still revokes ownership
    order.clear(); delivered.clear();
    assert(ingress::deliver_ordered(dma,mixed,legacy));
    assert((order==std::vector<unsigned>{2,0,11,12}) && staged && staged->passes.size()==1);
    assert(std::memcmp(delivered.data()+16*13,original.data()+16*13,16*12)==0);
    ingress::retire_transfer(dma,mixed.size());
    assert(!ingress::deliver_ordered(dma,mixed,legacy));

    // A byte-identical reload between pre-GIF authoring and DMA is a new
    // resource lifetime. The old staged group still owns its storage, but
    // must not claim the new retail transfer's material.
    st32(context,packet+32); st32(context+48,2);
    emit_particle(); emit_particle();
    assert(std::ranges::equal(mixed,original));
    std::copy(tim2.begin(),tim2.end(),g_ram+tim_address);
    st32(stack,tim2.size());
    assets::foreign_tim(named);
    loaded(0x10cafc);
    const auto reloaded=assets::session().resident_tim2(image_id);
    assert(reloaded && reloaded->material.generation!=current->material.generation);
    order.clear(); delivered.clear();
    assert(!ingress::deliver_ordered(dma,mixed,legacy) && order.empty());
    legacy(mixed.data(),mixed.size()/16);
    assert(delivered==original);
    ingress::retire_transfer(dma,mixed.size());
    batch_author=false;
    const model::ClipTransform chart{1728*16,1824*16,640,448};
    auto foreign=current->material;
    foreign.ordinal=915;
    const auto generic=source::author(chart,{},foreign,particles);
    assert(generic && generic->passes.size()==21 && std::get<model::ImageQuad>(generic->passes[0]).image==915);
    auto invalid=particles;
    invalid.back().particle.angle=0; assert(!source::author(chart,{},current->material,invalid));
    invalid.back()=particles.back(); invalid.back().particle.center[3]=-1;
    assert(!source::author(chart,{},current->material,invalid));
    invalid.back()=particles.back(); invalid.back().particle.uv16[2]=2049;
    assert(!source::author(chart,{},current->material,invalid));
    assert(posted==particles.size()+3);
    set32(loader.r[4],image_id.value); assets::retire(loader);
    assert(!assets::session().lookup_rgba(image_id));
    assert(staged && std::get<model::Image::Rgba>(staged->images[0].pixels)==atlas);
    assert(assets::session().acquire_tim2(image_id,tim2));
    const auto live=assets::session().lookup_rgba(image_id);
    assets::session().reset();
    assert(!assets::session().lookup_rgba(image_id) && live && live->material.generation>current->material.generation);

    std::copy(tim2.begin(),tim2.end(),g_ram+tim_address);
    assets::foreign_tim(named); loaded(0x10cafc);
    constexpr unsigned pool=0x1300000, metadata=pool+0x10000, counter=0x1320000, buckets=0x1330000;
    constexpr unsigned recipe=0x1340000, emitter=pool;
    st32(metadata,counter); st32(metadata+4,actor); st32(metadata+8,1); st32(metadata+12,0);
    st32(metadata+48,buckets); st8(metadata+52,0);
    st8(recipe,255); st32(recipe+8,0); st16(emitter+6,5);
    const auto birth=[&] {
        Cpu c{}; c.budget=10000;
        set32(c.r[29],stack); set32(c.r[14],metadata); set32(c.r[22],recipe);
        st32(stack+20,1); st32(stack+32,emitter); st32(stack+48,metadata);
        spawn_particle(c); // actual 0x162b60 write and 0x162b64 age reset
        assert(ld32(counter)==ld16(emitter+6) && !ld16(actor+10) && ld32(actor+4)==11);
    };
    const auto update=[&](bool link=true) {
        ++frame_number;
        Cpu c{}; c.budget=10000;
        set32(c.r[14],counter); set32(c.r[21],metadata); set32(c.r[29],stack);
        advance_particle(c); // actual original indexed countdown and age increments
        if (link) {
            assert(c.r[16].w[0]==actor);
            st32(stack+192,metadata); st32(buckets,0); set32(c.r[13],0);
            link_particle(c); // actual insertion into the depth-sort list
            assert(ld32(buckets)==actor);
        }
    };
    struct Outcome { std::uint64_t part{},life{}; std::vector<std::uint8_t> packet; };
    const auto draw_sample=[&](float x=2085.f, bool admit=true) {
        setf(0x10,.29f); setf(0xb0,x); setf(0xb4,2030.f);
        st32(context,packet); st32(context+48,0);
        Cpu c{}; c.vu0.vf[0].f[3]=1.f; c.budget=10000;
        set32(c.r[4],context); set32(c.r[5],actor); set32(c.r[16],actor); set32(c.r[17],context);
        set32(c.r[29],stack); set32(c.r[31],0x12f230);
        run_sorter_rotated(c,0); // original wrapper saves the sorter return PC
        assert(c.pc==0x12f230 && c.r[29].w[0]==stack);
        Outcome out{0,0,{g_spr,g_spr+176}};
        order.clear(); delivered.clear(); staged.reset(); batch_author=true; render_admits=admit;
        assert(ingress::deliver_ordered(dma,{g_spr,176},legacy));
        ingress::retire_transfer(dma,176);
        assert((order==std::vector<unsigned>{0,11}));
        if (admit) {
            assert(staged && staged->passes.size()==1);
            const auto &quad=std::get<model::ImageQuad>(staged->passes.front());
            out.part=quad.motion_part; out.life=quad.motion_lifetime;
            auto only_state=out.packet;
            std::memcpy(only_state.data()+8,&no_kick,8);
            assert(delivered==only_state);
        } else assert(!staged && delivered==out.packet);
        return out;
    };
    // Identical image, source slot, coordinates and even exact packet bytes
    // after reuse do not match the original birth. An admitted old packet
    // has its own immutable motion token; an unaccepted cut keeps its kicks.
    birth(); update();
    const auto one=draw_sample(2084.f);
    assert(one.part>>32==0x505254 && one.life);
    update();
    const auto two=draw_sample();
    assert(one.part==two.part && one.life==two.life && one.packet!=two.packet);
    birth(); // overwrite still-live occupant without clearing pool or changing TIM2
    update();
    const auto reused=draw_sample();
    assert(reused.part && reused.life && reused.part!=two.part && reused.life!=two.life && reused.packet==two.packet);
    assert(draw_sample(2085.f,false).packet==reused.packet);
    update(false); // real simulation advanced, but no source visibility/link on this tick
    assert(!draw_sample().life);
    update();
    assert(draw_sample().life==reused.life);
    update(); // last admitted original tick, before countdown reaches zero
    assert(draw_sample().life==reused.life);
    update();
    assert(ld32(counter)==0 && !draw_sample().life);
    birth(); update();
    assert(draw_sample().life);
    Cpu clear{}; clear.budget=10000; set32(clear.r[4],pool);
    clear_particles(clear); // real pool clear, valid even with the same backing addresses
    st32(counter,4); // restoring identical bytes alone cannot recreate a birth
    assert(!draw_sample().life);
    birth(); update();
    assert(draw_sample().life);
    handler=true; birth(); handler=false; // an unwitnessed birth must still revoke the old occupant
    update();
    assert(!draw_sample().life);
    birth(); update();
    assert(draw_sample().life);
    scratch_revision::invalidate(); // machine load before RAM is replaced
    assert(!draw_sample().life);
    std::cout<<"21 AOT poses matched; particle lifecycle, same-byte reuse, TIM2 lease and cut refusal passed\n";
#endif
}