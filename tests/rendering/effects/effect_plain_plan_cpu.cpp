#include "at1/effect_plain_recipe.hpp"
#include "ps2/generated.hpp"
#include <cassert>
#include <cstring>
#include <fstream>
#include <vector>

#include "effect_plan_memory.inc"

namespace recipe=at1::effect_recipe;
namespace gen {
using namespace ps2;
using Bytes=std::array<std::uint8_t,160>;
struct Call {
    bool wrapper{};
    std::int32_t selector{};
    std::vector<Bytes> actors;
    std::vector<std::int32_t> selectors, phases;
};
static std::vector<Call> calls;
static std::vector<unsigned> brackets;
void source_layout(Cpu &,unsigned,unsigned);
void unit_001E(Cpu &c,unsigned entry,unsigned depth) {
    if (entry==209) { source_layout(c,entry,depth); return; }
    assert(entry==210 || entry==315);
    Call out;
    out.wrapper=entry==315;
    out.selector=out.wrapper ? c.r[7].sw[0] : c.r[5].sw[0];
    const auto n=out.wrapper ? c.r[5].sw[0] : 1;
    assert(n>=0 && n<=8);
    for (int i=0;i<n;++i) {
        Bytes actor;
        std::memcpy(actor.data(),g_ram+c.r[4].w[0]+i*160,actor.size());
        out.actors.push_back(actor);
        out.selectors.push_back(out.wrapper ? std::bit_cast<std::int32_t>(ld32(c.r[6].w[0]+4*i)) : c.r[5].sw[0]);
        out.phases.push_back(out.wrapper ? std::bit_cast<std::int32_t>(ld32(c.r[8].w[0]+4*i)) : c.r[7].sw[0]);
    }
    calls.push_back(std::move(out));
    c.pc=c.r[31].w[0];
}
void unit_0003(Cpu &c,unsigned entry,unsigned) {
    assert(entry==247);
    brackets.push_back(c.r[5].w[0]);
    c.pc=c.r[31].w[0];
}
#include "effect_plain_plan_retail.inc"
}

template<class T,std::size_t N> static void put(std::array<std::uint8_t,N> &bytes,unsigned offset,T value) {
    std::memcpy(bytes.data()+offset,&value,sizeof(value));
}
template<class T> static T get(const gen::Bytes &bytes,unsigned offset) {
    T value{}; std::memcpy(&value,bytes.data()+offset,sizeof(value)); return value;
}
static std::uint32_t test_mode,test_subtype;
static std::uint64_t test_flags;
static int test_count,test_stage;
static void equal_actor(const recipe::Actor &a,const gen::Bytes &b,bool paint,bool half) {
    assert(a.animation_table==get<std::uint32_t>(b,8));
    assert(a.x==(paint ? 320 : get<std::int16_t>(b,12)));
    assert(a.y==(paint ? half ? 224 : 320 : get<std::int16_t>(b,14)));
    assert(a.z==get<std::int32_t>(b,16));
    for (unsigned i=0;i<32;++i) assert(a.image_slots[i]==get<std::int16_t>(b,52+2*i));
    assert(a.animation==get<std::int16_t>(b,124) && a.cel==get<std::int16_t>(b,126));
    assert(a.rotation==get<std::int16_t>(b,132) && a.flags==get<std::uint32_t>(b,148));
    assert(a.sx==(paint ? half ? .5f : 1.f : get<float>(b,140)));
    assert(a.sy==(paint ? half ? .5f : 1.f : get<float>(b,144)));
    for (unsigned i=0;i<4;++i) {
        if (a.material.rgba[i]!=(paint ? 128 : b[116+i]))
            std::fprintf(stderr,"actor mismatch mode=%u subtype=%u flags=%llx count=%d stage=%d paint=%u channel=%u actual=%u expected=%u\n",
                test_mode,test_subtype,static_cast<unsigned long long>(test_flags),test_count,test_stage,unsigned(paint),i,
                unsigned(a.material.rgba[i]),paint ? 128u : unsigned(b[116+i]));
        assert(a.material.rgba[i]==(paint ? 128 : b[116+i]));
    }
    assert(a.material.blend==(paint ? 1 : b[131]));
    assert(a.material.alpha_test==b[130] && a.color_mask==b[122]);
}
static void equal_generation(const recipe::PlainGeneration &candidate,const gen::Call &reference,bool half) {
    const bool has_paint=reference.wrapper ? !reference.actors.empty() :
        !reference.actors.empty() && reference.actors[0][119]!=0 && reference.actors[0][119]!=128;
    assert(bool(candidate.paint)==has_paint);
    if (has_paint) equal_actor(*candidate.paint,reference.actors[0],true,half);
    std::size_t draw=0;
    for (std::size_t i=0;i<reference.actors.size();++i) {
        const auto &actor=reference.actors[i];
        if (!actor[119]) continue;
        assert(draw<candidate.draws.size());
        const auto &actual=candidate.draws[draw++];
        equal_actor(actual.actor,actor,false,half);
        assert(actual.phase==0); // source selector 0, not the phase-array value
        assert(reference.selectors[i]==(reference.wrapper ? 0 : 1));
        const bool texa=reference.wrapper && reference.selector==-1;
        assert(actual.texa_alpha==texa);
        assert(actual.direct_hse==(!texa && actor[119]==128));
    }
    assert(draw==candidate.draws.size());
}

int main(int argc,char **argv) {
    using namespace ps2;
    assert(argc==2);
    std::ifstream file(argv[1],std::ios::binary);
    file.seekg(0x1000); assert(file.read(reinterpret_cast<char*>(g_ram+0x100000),9938616));
    constexpr unsigned owner=0x18000, actor=0x13000, gp=0x40000, sp=0x1000000;
    unsigned cases=0;
    for (const std::uint32_t mode:{0u,1u,2u,6u,7u,8u,9u,10u,11u,13u,14u,15u,16u,33u,34u,35u})
    for (const std::uint32_t subtype:{2u,13u,14u,15u,16u,0x80000000u,0xffffffffu})
    for (const std::uint64_t flags:{0x100u,0x500u,0x700u,0xd00u,0xf00u,0x1700u,0x2500u,0x4500u})
    for (const std::int8_t count:{-1,0,3,8})
    for (const std::int32_t stage:{-2,0,63,64,129}) {
        test_mode=mode; test_subtype=subtype; test_flags=flags; test_count=count; test_stage=stage;
        std::array<std::uint8_t,264> effect{};
        gen::Bytes object{};
        put(effect,8,actor); put(effect,20,mode); put(effect,24,subtype); put(effect,28,stage);
        put(effect,36,std::int32_t{37}); put(effect,40,std::uint32_t{cases%2 ? 3u : 1u});
        put(effect,44,count); put(effect,256,std::uint64_t{0x1000000000000017}|flags);
        for (unsigned i=0;i<8;++i) {
            put(effect,45+i,std::uint8_t(i%3==0 ? 0 : i%3==1 ? 128 : 83));
            put(effect,88+4*i,std::int32_t(i%2 ? 11 : -7));
            put(effect,120+4*i,(i+1)*.125f); put(effect,152+4*i,(i+2)*.0625f);
        }
        effect[184]=19; effect[185]=113; effect[186]=201;
        put(object,8,std::uint32_t{0x14000}); put(object,12,std::int16_t{-79}); put(object,14,std::int16_t{93});
        put(object,16,std::int32_t{2200}); put(object,116,std::uint32_t{0x537f2011});
        for (unsigned i=0;i<32;++i) put(object,52+2*i,std::int16_t(i+11));
        object[122]=2; put(object,124,std::int16_t{1}); put(object,126,std::int16_t{5});
        object[130]=1; object[131]=1; put(object,132,std::int16_t{23});
        put(object,140,.75f); put(object,144,1.25f); put(object,148,std::uint32_t{0x21});
        std::memcpy(g_ram+owner,effect.data(),effect.size()); std::memcpy(g_ram+actor,object.data(),object.size());
        const bool plain=mode==0 || mode==6 || mode==7;
        std::optional<recipe::PlainRecipe> plan;
        if (plain) {
            const auto input=recipe::read_plain(effect,object); assert(input);
            plan=recipe::plan_plain(*input,true);
        } else {
            const auto input=recipe::read_layered(effect,object); assert(input);
            plan=recipe::plan_layered(*input,true);
        }
        assert(plan);
        gen::calls.clear(); gen::brackets.clear();
        Cpu c{}; c.budget=1000000;
        set32(c.r[4],owner); set32(c.r[29],sp); set32(c.r[28],gp); set32(c.r[31],0x130448);
        gen::unit_001F(c,183,0);
        assert(c.pc==0x130448 && c.r[29].w[0]==sp);
        const bool half=flags&0x200;
        if (plain) {
            assert(gen::calls.size()==((flags&0x400) ? 1u : 0u));
            if (!gen::calls.empty()) equal_generation(plan->middle,gen::calls[0],half);
        } else {
            assert(gen::calls.size()==((flags&0x400) ? 3u : 2u));
            equal_generation(plan->leading,gen::calls.front(),half);
            equal_generation(plan->trailing,gen::calls.back(),half);
            if (flags&0x400) equal_generation(plan->middle,gen::calls[1],half);
        }
        if (plan->force_live_alpha) object[119]=*plan->force_live_alpha;
        if (plan->publish_middle_alpha) effect[256]=*plan->publish_middle_alpha;
        assert(std::memcmp(g_ram+owner,effect.data(),effect.size())==0);
        assert(std::memcmp(g_ram+actor,object.data(),object.size())==0);
        assert(plan->dispatcher_bracket==(gen::brackets==std::vector<unsigned>{1,0}));
        assert(plan->dispatcher_bracket || gen::brackets.empty());
        ++cases;
    }
    std::printf("plain/layered source planner differential: %u cases\n",cases);
}
