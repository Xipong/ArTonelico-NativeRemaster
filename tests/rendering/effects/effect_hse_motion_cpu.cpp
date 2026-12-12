#include "../../fixtures/ram_probe.hpp"
#include "at1_effect_recipe_binding.hpp"
#include "at1_hse_timeline.hpp"
#include "ps2/generated.hpp"
#include "ps2/mmi.hpp"
#include <cassert>

#define AT1_FIXTURE_ABORT_MMIO
#include "../../fixtures/ee_ram_only.hpp"
namespace ps2 {
bool preempt(Cpu &) { std::abort(); }
}
namespace binding=ps2::at1_effect_recipe_binding;
namespace ingress=ps2::at1_authored_effect_ingress;
namespace assets=ps2::at1_native_effect_assets;
namespace model=at1::effect_author;
using namespace ps2;
static constexpr std::uint32_t pool=0x1100000, owner=pool, actor=owner+32, effect=pool+0x6fb90;
static constexpr std::uint32_t table=0x13000, rows=0x14000, allocations=0x15000, hse=0x16000;
static constexpr std::uint32_t registry=0xc265e0, gp=0x40000, sp=0x1000000, ret=0x130448;
static binding::detail::HseMotionActors session;

namespace ps2::at1_authored_effect_ingress {
void hse_motion(const Cpu &c,HseMotionEvent event) noexcept { session.observe(c,event); }
}

static unsigned setup_steps;
static void unit_001F(Cpu &c,unsigned entry,unsigned) {
    // The pool owner itself runs verbatim. Stand-ins are only for the three
    // synchronous child calls which initialize, link and configure a slot.
    assert(c.r[4].d[0]==effect);
    if (entry==18) { ingress::hse_motion(c,ingress::HseMotionEvent::effect_reset); st64(effect+256,0x400); }
    else if (entry==24) { assert(c.r[5].d[0]==actor); st32(effect+8,actor); }
    else { assert(entry==27 && c.r[5].d[0]==0); st32(effect+20,c.r[5].w[0]); }
    ++setup_steps;
    c.pc=c.r[31].w[0];
}
#include "effect_hse_motion_aot.inc"

static void source_asset() {
    st16(registry,2); st32(registry+4,table); st32(registry+8,rows);
    st32(registry+12,allocations); st16(registry+16,1);
    st8(table,2); st32(table+4,hse+12); st8(table+8,2);
    st32(table+12,rows+516); st32(table+16,rows+4); st32(allocations,hse);
    st8(rows+516,1); st8(rows+517,1); st32(rows+4,hse+36); st32(rows+8,hse+64);
    std::memcpy(g_ram+hse,"HSE",3); st8(hse+3,2); st8(hse+4,2); st16(hse+8,2);
    st16(hse+22,1); st8(hse+32,1); st8(hse+33,1);
    for (unsigned p:{hse+36,hse+64}) {
        st16(p+4,128); st16(p+6,128); st16(p+12,8); st16(p+14,8);
        st16(p+24,4096); st16(p+26,4096);
    }
    st32(actor+8,table); st32(actor+16,2048); st16(actor+52,21);
    st32(actor+116,0x80808080); st16(actor+122,2); st16(actor+124,0); st16(actor+126,0);
    st8(actor+131,1); st32(actor+140,0x3f800000); st32(actor+144,0x3f800000); st32(actor+148,0x21);
}

int main() {
    constexpr model::ClipTransform chart{1728*16,1824*16,640,448};
    at1::effect_projection::Matrix projection{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{2048,2048,0,1}}};
    st32(0x60bba0,pool); st8(owner+26,1); st64(owner+4208,1ull<<40);
    st32(0xc26520,128); st32(0xc26524,128); st32(0xc26528,1);
    st8(gp-26616,1); st16(gp-26614,256); st16(gp-26612,256); st8(gp-26610,8); st8(gp-26609,8);
    st64(sp+8,ret);
    std::memcpy(g_ram+0xd01850+208,&projection,sizeof(projection));
    at1::effect_projection::Matrix identity{};for(unsigned i=0;i<4;++i)identity[i][i]=1;
    std::memcpy(g_ram+0xd01850+80,&identity,sizeof identity);
    std::memcpy(g_ram+0xd01850+144,&projection,sizeof projection);
    std::memcpy(g_ram+0xd01850+336,&identity,sizeof identity);
    st32(sp,owner);
    st32(0xd01850+1156,1);
    source_asset();
    assets::Session images;
    std::vector<std::uint8_t> tim(66080);
    const std::uint8_t pal[]{16,0,0,0,9,0,0,0,12,2,0,0,0,0,0,0,0,1,1,0};
    const std::uint8_t img[]{12,0,1,0,0,0,0,0,128,0,0,1};
    std::memcpy(tim.data(),pal,sizeof(pal)); std::memcpy(tim.data()+532,img,sizeof(img));
    assert(images.acquire({21},tim));
    assert(session.synchronize(1));
    const auto lifecycle=[](std::uint32_t address){
        Cpu c{}; set32(c.r[4],address); set32(c.r[29],sp); set32(c.r[31],ret);
        c.budget=1000;
        return c;
    };
    auto c=lifecycle(owner);
    // A full pool is a real branch to the same return label, not an issue.
    for (unsigned i=0;i<20;++i) st64(effect+264*i+256,256);
    spawn(c,0);
    assert(c.pc==ret && !setup_steps && !ld32(owner+3812));
    st64(effect+256,0);
    constexpr unsigned deferred_image=0x1d00000;
    bool image_observed=false;
    publish_ram_probe(deferred_image,1,[&](std::uint8_t *pixel){image_observed=true;*pixel=77;});
    c=lifecycle(owner); spawn(c,0);
    assert(c.pc==ret && setup_steps==3 && ld32(owner+3812)==effect);
    assert(!image_observed && deferred_ram::pending.load());
    assert(ld8(deferred_image)==77 && image_observed);
    const auto draw=[&] {
        auto call=lifecycle(actor);
        set32(call.r[5],1); set32(call.r[16],effect); set32(call.r[28],gp);set32(call.r[17],0xd01850);
        std::memcpy(call.vu0.vf+20,&projection,sizeof(projection));
        const auto bound=binding::bind_author(binding::Author::plain,call,{chart,{}},images,&session);
        assert(bound.value && bound.value->passes.size()==1);
        return std::get<model::ImageQuad>(bound.value->passes[0]);
    };
    const auto a=draw();
    const std::uint64_t first=(0x485345ull<<32)|(2ull<<23)|9;
    assert(a.motion_part==first && a.motion_lifetime);
    projection[3][0]+=24.f;
    std::memcpy(g_ram+0xd01850+208,&projection,sizeof(projection));
    std::memcpy(g_ram+0xd01850+144,&projection,sizeof projection);
    const auto b=draw();
    assert(a.motion_part==b.motion_part && a.motion_lifetime==b.motion_lifetime);
    assert(a.source && b.source && b.source->projection[3][0]-a.source->projection[3][0]==24.f);
    st16(actor+126,1);
    const auto other_cel=draw();
    assert(other_cel.motion_part==first+7 && other_cel.motion_lifetime==a.motion_lifetime);
    st16(actor+126,0);
    c=lifecycle(owner); retire(c);
    // Bytes/address alone must not revive the old incarnation.
    st32(owner+3812,effect); st64(effect+256,0x500);
    assert(!draw().motion_lifetime && !draw().motion_part);
    st32(owner+3812,0); st64(effect+256,0);
    c=lifecycle(owner); spawn(c,0);
    const auto reused=draw();
    assert(reused.motion_part==a.motion_part && reused.motion_lifetime!=a.motion_lifetime);
    c=lifecycle(actor); actor_reset(c); source_asset();
    assert(!draw().motion_lifetime);
    c=lifecycle(owner); spawn(c,0); assert(draw().motion_lifetime);
    c=lifecycle(registry); resource_reset(c); source_asset();
    assert(!draw().motion_lifetime);
    c=lifecycle(owner); spawn(c,0); assert(draw().motion_lifetime);
    assert(session.synchronize(2));
    assert(!draw().motion_lifetime);

    // The battle constructor uses the same effect reset/link source, outside
    // the twenty field slots. Its resident group keeps one incarnation while
    // camera parameters move, then cuts the interpolation at source reuse.
    constexpr unsigned battle_owner=0x60000,battle_effect=0x70000,battle_actor=battle_owner+264;
    std::memcpy(g_ram+battle_actor,g_ram+actor,160);
    st32(battle_owner+180,battle_effect);st32(battle_effect+8,battle_actor);
    st32(battle_effect+20,0);st64(battle_effect+256,0x500);st32(sp,battle_owner);st64(sp+8,0x1db8e8);
    auto battle=lifecycle(battle_actor);set32(battle.r[16],battle_effect);set32(battle.r[5],1);
    set32(battle.r[28],gp);set32(battle.r[17],0xd01850);
    const auto first_battle=binding::bind_author(binding::Author::plain,battle,{chart,{}},images,&session);
    assert(first_battle.value && first_battle.value->generation);
    const auto generation=first_battle.value->generation;
    st32(0xd01850+80+48,std::bit_cast<unsigned>(24.f));
    const auto moved_battle=binding::bind_author(binding::Author::plain,battle,{chart,{}},images,&session);
    assert(moved_battle.value && moved_battle.value->generation==generation);
    assert(std::get<model::ImageQuad>(moved_battle.value->passes.front()).source->view[3][0]==24.f);
    c=lifecycle(battle_effect);set32(c.r[5],battle_actor);effect_rebind(c);
    const auto reused_battle=binding::bind_author(binding::Author::plain,battle,{chart,{}},images,&session);
    assert(reused_battle.value && reused_battle.value->generation!=generation);

    // A battle actor can be 8-byte aligned. Reinitializing it in place
    // must stop motion even if none of its eventual bytes changed.
    ingress::hse_motion(battle,ingress::HseMotionEvent::actor_reset);
    const auto reset_battle=binding::bind_author(binding::Author::plain,battle,{chart,{}},images,&session);
    assert(reset_battle.value && reset_battle.value->generation &&
           reset_battle.value->generation!=reused_battle.value->generation);

    // Static HSE source/relocation rows are decoded once and shared across
    // camera samples. A real part write replaces only that source lease;
    // consumers already holding its previous cel remain immutable.
    using Resources=binding::detail::Resources;
    Resources source{images,table,0,2,{},binding::Refusal::hse_owner};
    at1::effect_recipe::Actor selection{};selection.animation_table=table;selection.animation=0;selection.cel=0;selection.image_slots[0]=21;
    const auto snapshot=[&] {
        return Resources::snapshot_hse(registry,source.table,source.animation,source.hse,source.refusal);
    };
    assert(snapshot());
    const auto old_asset=source.hse;
    const auto old_pose=Resources::pose(&source,selection);
    assert(old_pose && snapshot() && source.hse==old_asset && Resources::pose(&source,selection)==old_pose);
    const auto old_x=old_pose->parts.front().x;st16(hse+36+4,old_x+3);
    assert(snapshot() && source.hse!=old_asset);
    const auto changed_pose=Resources::pose(&source,selection);
    assert(changed_pose && changed_pose!=old_pose && changed_pose->parts.front().x==old_x+3 && old_pose->parts.front().x==old_x);
}
