#include "render/renderer.hpp"
#include "source_material_program.hpp"
#include "source_material_program_oracle.hpp"
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string_view>

using namespace ps2::renderer;
namespace compiler=ps2::renderer::material_program;

static void require(bool value,const char *message) {
    if(!value) {std::fprintf(stderr,"FAIL %s\n",message);std::exit(1);}
}

static compiler::Program original(const MaterialState &state,std::uint64_t attr,const Context *context=nullptr) {
    compiler::Program result;
    result.flags=material_oracle::make_setup(state,attr,result.setup.data(),context);
    result.mip_top=material_oracle::make_mip(state,attr,result.mip.data(),context);
    return result;
}

static void same(const compiler::Program &a,const compiler::Program &b) {
    require(a.setup==b.setup,"source material compiler changed raster operands");
    require(a.mip==b.mip && a.mip_top==b.mip_top,"source material compiler changed mip selection");
    require(a.flags==b.flags,"source material compiler changed draw flags");
}

static MaterialState random_state(std::mt19937_64 &random) {
    MaterialState value{};
    value.scanmsk=random();value.texa=random();value.fogcol=random();value.dimx=random();
    value.dthe=random();value.colclamp=random();value.pabe=random();
    for(auto &c:value.ctx) {
        c.tex0=random();c.clamp=random();c.tex1=random();c.xyoffset=random();c.scissor=random();
        c.alpha=random();c.test=random();c.fba=random();c.frame=random();c.zbuf=random();
        c.native_width=unsigned(random());c.native_height=unsigned(random());
        c.native_color=random();c.native_depth=random();
    }
    return value;
}

static void operands() {
    std::mt19937_64 random(0x415431);
    compiler::Compiler cache;
    for(unsigned n=0;n<10000;++n) {
        const auto state=random_state(random);
        const auto attr=random();
        const auto &context=state.ctx[(attr>>9)&1u];
        same(cache.acquire(state,attr,context),original(state,attr));
        same(cache.acquire(state,attr,state.ctx[0]),original(state,attr,&state.ctx[0]));
    }
    auto state=random_state(random);
    state.dthe=1;
    for(unsigned cell=0;cell<16;++cell)for(unsigned value=0;value<16;++value) {
        state.dimx=std::uint64_t(value)<<(cell*4);
        same(cache.acquire(state,0x178,state.ctx[0]),original(state,0x178));
    }
    // Every raw register bit is observed independently against the frozen
    // converter, including values excluded from the compiled input identity.
    constexpr std::array context_fields{&Context::tex0,&Context::clamp,&Context::tex1,&Context::xyoffset,
        &Context::scissor,&Context::alpha,&Context::test,&Context::fba,&Context::frame,&Context::zbuf};
    constexpr std::array global_fields{&MaterialState::scanmsk,&MaterialState::texa,&MaterialState::fogcol,
        &MaterialState::dimx,&MaterialState::dthe,&MaterialState::colclamp,&MaterialState::pabe};
    for(auto field:context_fields)for(unsigned bit=0;bit<64;++bit) {
        auto changed=state;changed.ctx[0].*field^=std::uint64_t(1)<<bit;
        same(cache.acquire(changed,0x178,changed.ctx[0]),original(changed,0x178));
    }
    for(auto field:global_fields)for(unsigned bit=0;bit<64;++bit) {
        auto changed=state;changed.*field^=std::uint64_t(1)<<bit;
        same(cache.acquire(changed,0x178,changed.ctx[0]),original(changed,0x178));
    }
}

static void mip_edges() {
    MaterialState state{};
    compiler::Compiler cache;
    const std::array biases{-2048,-17,-16,-15,-1,0,1,7,8,15,16,17,95,96,97,2047};
    for(unsigned fixed=0;fixed<2;++fixed)for(unsigned maximum=0;maximum<8;++maximum)
        for(unsigned mode=0;mode<8;++mode)for(unsigned mag=0;mag<2;++mag)
            for(unsigned scale=0;scale<4;++scale)for(int bias:biases) {
                state.ctx[0].tex1=fixed|(maximum<<2)|(mag<<5)|(mode<<6)|(scale<<19)|
                    (std::uint64_t(unsigned(bias)&4095u)<<32);
                same(cache.acquire(state,16,state.ctx[0]),original(state,16));
                same(cache.acquire(state,0,state.ctx[0]),original(state,0));
            }
}

static void identity() {
    std::mt19937_64 random(42);
    auto state=random_state(random);state.dthe=0;
    compiler::Compiler cache;
    const auto first=cache.acquire(state,0x176,state.ctx[0]);
    constexpr std::uint64_t placement=0xfffffu|(0x3fffull<<37)|(7ull<<61);
    for(unsigned i=0;i<1000;++i) {
        state.ctx[1]=random_state(random).ctx[1];
        auto &c=state.ctx[0];
        c.tex0=(c.tex0&~placement)|(random()&placement);
        // Change source placement bits without changing any sampled format,
        // bank, alpha, clamp or dimension consumed by make_setup/make_mip.
        c.native_color=random();c.native_depth=random();c.native_height=unsigned(random());
        c.xyoffset=random();state.dimx=random();
        c.frame=(c.frame&~0xffffffULL)|(random()&0xffffffULL);
        c.zbuf=(c.zbuf&~0xffffffULL)|(random()&0xffffffULL);
        state.fogcol=(state.fogcol&0xffffffULL)|(random()&~0xffffffULL);
        const auto &again=cache.acquire(state,0x176u^(i%8),c);
        same(again,original(state,0x176u^(i%8)));
        require(again.serial==first.serial,"unrelated source metadata invalidated a material program");
    }
    require(cache.work().compiled==1 && cache.work().reused==1000,"unchanged material was recompiled");
    const auto old=first;
    state.texa^=1u;
    const auto changed=cache.acquire(state,0x176,state.ctx[0]);
    require(changed.serial!=first.serial,"new TEXA failed to create a new material program");
    same(changed,original(state,0x176));
    require(old.setup==first.setup,"later admission rewrote copied raster operands");
}

#if defined(__GNUC__) || defined(__clang__)
#define NOINLINE __attribute__((noinline))
#else
#define NOINLINE __declspec(noinline)
#endif
static NOINLINE compiler::Program reference_call(const MaterialState &state) {return original(state,0x176);}
static NOINLINE compiler::Program compiled_call(compiler::Compiler &cache,const MaterialState &state) {
    return cache.acquire(state,0x176,state.ctx[0]);
}
static std::uint64_t consume(const compiler::Program &p) {
    return std::uint64_t(p.setup[0])+p.setup[8]+p.setup[9]+p.setup[10]+p.setup[20]+p.mip[0]+p.mip_top;
}
static void benchmark() {
    std::mt19937_64 random(17);
    constexpr unsigned draws=1u<<20;
    for(bool dither:{false,true})for(const auto scenario:{"repeated","source-rebinding","material-cycle","cold-stream"}) {
        const unsigned count=std::string_view(scenario)=="repeated" ? 1 :
            std::string_view(scenario)=="cold-stream" ? 4096 : 32;
        std::vector<MaterialState> states(count,random_state(random));
        for(unsigned i=0;i<count;++i) {
            auto &state=states[i];
            state.dthe=unsigned(dither);
            if(std::string_view(scenario)=="source-rebinding") {
                state.ctx[0].tex0=(state.ctx[0].tex0&~0xfffffu)|i;
                state.ctx[0].native_color=i;state.ctx[0].xyoffset=i;
            } else if(count>1) {
                state.ctx[0].alpha=std::uint64_t(i%256)<<32|0x44;
                state.texa=(i&255u)|(std::uint64_t(i>>8)<<32);
            }
        }
        double legacy_best=1e9,native_best=1e9;
        compiler::Compiler::Work work{};
        for(unsigned round=0;round<3;++round) {
            std::uint64_t a=0,b=0;
            compiler::Compiler cache;
            const auto baseline=[&] {
                const auto start=std::clock();
                for(unsigned i=0;i<draws;++i)a+=consume(reference_call(states[i&(count-1)]));
                return 1000.*(std::clock()-start)/CLOCKS_PER_SEC;
            };
            const auto candidate=[&] {
                const auto start=std::clock();
                for(unsigned i=0;i<draws;++i)b+=consume(compiled_call(cache,states[i&(count-1)]));
                return 1000.*(std::clock()-start)/CLOCKS_PER_SEC;
            };
            double legacy_ms,native_ms;
            if(round&1u) {native_ms=candidate();legacy_ms=baseline();}
            else {legacy_ms=baseline();native_ms=candidate();}
            require(a==b,"benchmark converted different material output");
            legacy_best=std::min(legacy_best,legacy_ms);
            native_best=std::min(native_best,native_ms);
            work=cache.work();
            std::printf("{\"scenario\":\"%s\",\"dither\":%u,\"round\":%u,\"candidate_first\":%s,"
                "\"draws\":%u,\"original_cpu_ms\":%.3f,\"retained_cpu_ms\":%.3f,"
                "\"compiled\":%llu,\"reused\":%llu,\"operand_groups\":%llu}\n",
                scenario,unsigned(dither),round,(round&1u)?"true":"false",draws,legacy_ms,native_ms,
                (unsigned long long)work.compiled,(unsigned long long)work.reused,
                (unsigned long long)work.operand_groups);
        }
        std::printf("%s dither=%u draws=%u original_ms=%.3f retained_ms=%.3f compiled=%llu reused=%llu operand_groups=%llu\n",
            scenario,unsigned(dither),draws,legacy_best,native_best,(unsigned long long)work.compiled,
            (unsigned long long)work.reused,(unsigned long long)work.operand_groups);
    }
}

int main(int argc,char **argv) {
    if(argc!=2)return 2;
    const std::string_view test=argv[1];
    if(test=="operands")operands();
    else if(test=="mip-edges")mip_edges();
    else if(test=="identity")identity();
    else if(test=="benchmark")benchmark();
    else return 2;
    std::printf("PASS %s\n",argv[1]);
}
