// Execute exact, locally generated retail prefixes against the native owner.
// No game or GPU is started; the comparison includes guest store order.
#include "at1_qmap_motion.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on{};
std::uint32_t g_watch_base{},g_watch_end{};
std::vector<std::array<unsigned,2>> watched_stores;
unsigned local_yield_count{};bool local_yield_enabled{};
unsigned scheduled_corner{};
bool preempt(Cpu &) {
    ++local_yield_count;
    if(scheduled_corner)store(PS2_RAM+scheduled_corner,std::bit_cast<unsigned>(1700.f));
    return local_yield_enabled;
}
void watch_hit(unsigned a,unsigned v,const char*) {watched_stores.push_back({a,v});}
std::uint8_t slow_ld8(unsigned){std::abort();}
void slow_st8(unsigned,std::uint8_t){std::abort();}
void slow_st16(unsigned,std::uint16_t){std::abort();}
std::uint16_t slow_ld16(unsigned){std::abort();}
std::uint32_t slow_ld32(unsigned){std::abort();}
std::uint64_t slow_ld64(unsigned){std::abort();}
void slow_ld128(unsigned,Reg128 &){std::abort();}
void slow_st32(unsigned,std::uint32_t){std::abort();}
void slow_st64(unsigned,std::uint64_t){std::abort();}
void slow_st128(unsigned,const Reg128 &){std::abort();}
}

using namespace ps2;
static void retail_sprite(Cpu &c) {
#include "retail_sprite_corner_source.inc"
}
static void retail_quad(Cpu &c) {
#include "retail_quad_corner_source.inc"
}

static void retail_compact_pair(Cpu &c) {
#include "retail_compact_pair_corner_source.inc"
}
static void retail_compact_quad(Cpu &c) {
#include "retail_compact_quad_corner_source.inc"
}
static void retail_compact_quad_resume(Cpu &c) {
#include "retail_compact_quad_resume_corner_source.inc"
}
static void retail_alpha_pair(Cpu &c) {
#include "retail_alpha_pair_corner_source.inc"
}

template<unsigned Count,unsigned Kind=Count==2 ? 0 : 1,bool Resume=false>
static bool exercise(std::mt19937 &rng) {
    constexpr unsigned frame=Count==2 ? 192 : 288;
    constexpr unsigned base=0x100000, window=512;
    constexpr unsigned caller=0x110000;
    std::array<std::uint8_t,window> input{}, passed{};
    std::array<std::uint8_t,128> data{};
    for(unsigned i=0;i<4096;++i) {
        // Normal aligned RAM, watched RAM, MMIO-free scratchpad, unaligned
        // SP, and deliberately aliased source/temporary or caller fields.
        const auto mode=i%8;
        const auto at=mode==3 ? kScratchpadBase+1024u : base;
        const auto sp=at+(Resume ? 0u : frame)+32+(mode==2 ? 1u : 0u);
        auto *mem=fast<std::uint8_t>(at);
        for(auto &b:input) b=std::uint8_t(rng());
        for(auto &b:data) b=std::uint8_t(rng());
        for(unsigned a:{0x992c58u,0x992c78u,0x992c98u,0x992cb8u,0x992cd8u,0xa77cecu,0xa77cf8u,0xa77d04u,0xa77d10u,0xa77d1cu,0xc265d0u,caller})
            for(unsigned k=0;k<32;k+=4) store(PS2_RAM+a+k,std::uint32_t(rng()));
        std::memcpy(PS2_RAM+caller+128,data.data(),data.size());
        if constexpr(Kind==4) if(i%4==0) store(PS2_RAM+0xc265dc,std::uint32_t(128));

        Cpu seed{};
        for(auto &r:seed.r) for(auto &w:r.w) w=rng();
        for(auto &f:seed.f) f=rng();
        seed.budget=int(rng()%800)-400;
        set32(seed.r[29],sp);
        set32(seed.r[4],mode==5 ? at+48 : caller);
        set32(seed.r[5],mode==4 ? at+32+32+12*Count :
                        mode==6 ? at+32+32+16*Count : caller+128);
        g_watch_on=mode==1 || mode==3;
        g_watch_base=at; g_watch_end=at+window;
        auto a=seed,b=seed;
        std::memcpy(mem,input.data(),window);
        watched_stores.clear();
        if constexpr(Kind==0) retail_sprite(a);
        else if constexpr(Kind==1) retail_quad(a);
        else if constexpr(Kind==2) retail_compact_pair(a);
        else if constexpr(Kind==4) retail_alpha_pair(a);
        else if constexpr(Resume) retail_compact_quad_resume(a);
        else retail_compact_quad(a);
        const auto stores=watched_stores;
        std::memcpy(passed.data(),mem,window);
        std::memcpy(mem,input.data(),window);
        watched_stores.clear();
        at1_qmap_atlas::prepare_source_corners<Count,Kind,Resume>(b);
        if(std::memcmp(&a,&b,sizeof a) || std::memcmp(mem,passed.data(),window) ||
           stores!=watched_stores) {
            std::fprintf(stderr,"Qmap source: kind %u, resume %u, case %u (mode %u) differs\n",Kind,Resume,i,mode);
            return false;
        }
    }
    return true;
}

static void retail_record_basis(Cpu &c) {
#include "retail_qmap_record_basis.inc"
}
static void retail_list_basis(Cpu &c) {
#include "retail_qmap_list_basis.inc"
}
static void retail_resume_basis(Cpu &c) {
#include "retail_qmap_resume_basis.inc"
}

static void retail_selected_basis(Cpu &c) {
#include "retail_qmap_selected_basis.inc"
}

static void retail_scene_basis(Cpu &c) {
#include "retail_qmap_scene_basis.inc"
}

static bool exercise_basis(std::mt19937 &rng,unsigned route) {
    using Fn=void(*)(Cpu &);
    constexpr std::array<Fn,5> retail{retail_record_basis,retail_list_basis,retail_resume_basis,retail_selected_basis,retail_scene_basis};
    constexpr std::array<Fn,5> native{at1_qmap_atlas::prepare_field_record_basis<false>,
        at1_qmap_atlas::prepare_field_list_basis,at1_qmap_atlas::resume_field_list_basis,
        at1_qmap_atlas::prepare_field_record_basis<true>,at1_qmap_atlas::prepare_field_scene_basis};
    constexpr unsigned address=0x120000,window=2048;
    std::array<std::uint8_t,window> input{},expected{};
    for(unsigned i=0;i<4096;++i) {
        const unsigned kind=i%8;
        const auto base=(kind==7 ? kScratchpadBase+2048u : address);
        auto *mem=fast<std::uint8_t>(base);
        const auto context=base+(kind==2);
        const auto output=context+(kind==4 ? 336 : 208);
        const auto consume=context+(kind>=4 && kind<=5 ? 224 : 208);
        // Distinct RAM, watched writes, SPR, misaligned context, and input,
        // output or consuming views that overlap in intentional patterns.
        for(auto &b:input) b=std::uint8_t(rng());
        Cpu seed{};
        for(auto &r:seed.r) for(auto &w:r.w) w=rng();
        for(auto &v:seed.vu0.vf) for(auto &w:v.w) w=rng();
        seed.budget=int(rng()%800)-400;
        set32(seed.r[18],context);
        set32(seed.r[15],context+512);
        set32(seed.r[16],context+496);
        set32(seed.r[17],context+(kind==6 ? 512 : 64));
        set32(seed.r[19],route==0 ? context : route==3 ? context+64 : consume);
        set32(seed.r[20],context+(route==0 || route==3 ? 144 : 336));
        set32(seed.r[21],output);
        set32(seed.r[22],route==0 || route==3 ? context+(kind==3 ? 384 : 80) : context);
        set32(seed.r[23],route==0 || route==3 ? context+384 : output);
        if(route==4) {
            set32(seed.r[18],consume);set32(seed.r[19],context);set32(seed.r[20],context+336);
            set32(seed.r[21],context+144);set32(seed.r[22],context);set32(seed.r[23],output);
            set32(seed.r[29],context+1024);set32(seed.r[30],context+(kind==3 ? 384 : 80));
            store(input.data()+context-base+1052,context+384);
        }

        g_watch_on=kind==1 || kind==7;
        g_watch_base=base; g_watch_end=base+window;
        auto a=seed,b=seed;
        std::memcpy(mem,input.data(),window);
        watched_stores.clear();
        retail[route](a);
        const auto stores=watched_stores;
        std::memcpy(expected.data(),mem,window);
        std::memcpy(mem,input.data(),window);
        watched_stores.clear();
        native[route](b);
        if(std::memcmp(&a,&b,sizeof a) || std::memcmp(mem,expected.data(),window) ||
           stores!=watched_stores) {
            std::fprintf(stderr,"Qmap matrix: route %u, case %u (mode %u) differs\n",route,i,kind);
            return false;
        }
    }
    return true;
}

static bool exercise_reused_basis() {
    constexpr unsigned base=0x126000, stack=base+1024;
    std::array<std::uint8_t,1280> input{},expected{};
    auto *const mem=PS2_RAM+base;
    const auto column=[&](unsigned at,float value) {
        for(unsigned lane=0;lane<4;++lane)store(input.data()+at+4*lane,value);
    };
    // The first three outputs are positive, but their first multiply is
    // negative. The fourth column has no negative intermediates. This makes
    // losing a sticky flag on reuse visible even if every output word agrees.
    for(unsigned j=0;j<4;++j) {
        column(80+16*j,float(j+1));
        column(144+16*j,j ? float(j+2) : -2.f);
        column(336+16*j,1.f);
    }
    store(input.data()+1024+28,base+384u);
    for(unsigned i=0;i<10;++i) {
        const bool scene=i==0 || i==1 || i==6 || i==7;
        const unsigned slot=base+512+48*(i%6);
        column(slot-base+16,float(i+1));
        column(384,float(i+1));
        store(input.data()+384,-float(i+1));
        if(i==3)store(input.data()+352,2.f);      // billboard changes in place
        if(i==5)store(input.data()+144+16,13.f);   // projection changes in place
        if(i==7)atlas_dma::epoch.fetch_add(1,std::memory_order_relaxed);

        Cpu a{};
        a.budget=17-int(i);
        a.vu0.status=i==0 ? 0x3c0u : 0x130u;     // no inherited sign on warm path
        set32(a.r[16],slot);set32(a.r[17],base+64);set32(a.r[18],base+(scene ? 208 : 0));
        set32(a.r[19],base+(scene ? 0 : 208));set32(a.r[20],base+336);set32(a.r[21],base+144);
        set32(a.r[22],base);set32(a.r[23],base+208);set32(a.r[29],stack);set32(a.r[30],base+80);
        set32(a.r[15],slot+16);
        std::memcpy(a.vu0.vf+4,input.data()+144,64);
        std::memcpy(a.vu0.vf+8,input.data()+336,16);
        if(i==4)a.vu0.vf[8].w[0]=std::bit_cast<unsigned>(4.f); // direct entry's live first column wins
        const bool resume=i==9;
        if(resume) { // 161040 owns the already-computed third result, not a cache lookup
            std::memcpy(a.vu0.vf+9,input.data()+368,16);
            a.vu0.vf[9].w[0]=std::bit_cast<unsigned>(19.f);
        }
        g_watch_on=i==8;g_watch_base=base;g_watch_end=base+input.size();
        auto b=a;
        std::memcpy(mem,input.data(),input.size());
        watched_stores.clear();
        if(scene)retail_scene_basis(a);
        else if(resume)retail_resume_basis(a);
        else retail_list_basis(a);
        const auto stores=watched_stores;
        std::memcpy(expected.data(),mem,expected.size());
        std::memcpy(mem,input.data(),input.size());
        watched_stores.clear();
        if(scene)at1_qmap_atlas::prepare_field_scene_basis(b);
        else if(resume)at1_qmap_atlas::resume_field_list_basis(b);
        else at1_qmap_atlas::prepare_field_list_basis(b);
        if(std::memcmp(&a,&b,sizeof a) || std::memcmp(mem,expected.data(),expected.size()) || stores!=watched_stores ||
           (i==2 && (!(a.vu0.status&0x80u) || (a.vu0.status&2u)))) {
            std::fprintf(stderr,"Qmap shared matrix: transition %u differs\n",i);
            return false;
        }
    }
    return true;
}

static void retail_sprite_packet(Cpu &c) {
#include "retail_sprite_packet.inc"
}

static void retail_quad_packet(Cpu &c) {
#include "retail_quad_packet.inc"
}

static void retail_compact_pair_packet(Cpu &c) {
#include "retail_compact_pair_packet.inc"
}
static void retail_compact_quad_packet(Cpu &c) {
#include "retail_compact_quad_packet.inc"
}

template<bool Quad,unsigned HandleOffset=Quad ? 64 : 32>
static bool exercise_packet(std::mt19937 &rng) {
    constexpr unsigned ram=0x130000, scratch=kScratchpadBase+128;
    std::array<std::uint8_t,1024> input{},expected{};
    std::array<std::uint8_t,256> bank{},expected_bank{};
    for(unsigned i=0;i<4096;++i) {
        const bool spr=(i&1)!=0;
        const auto offset=(i%7==0 ? 3u : 0u);
        const auto cursor=(spr ? scratch : ram+512)+offset;
        const auto display=ram+768, sp=ram+64, data=ram+320;
        for(auto &b:input) b=std::uint8_t(rng());
        for(auto &b:bank) b=std::uint8_t(rng());
        const auto reset=[&] {
            std::memcpy(PS2_RAM+ram,input.data(),input.size());
            std::memcpy(PS2_SPR+128,bank.data(),bank.size());
            store(PS2_RAM+display,cursor);
            store(PS2_RAM+data+HandleOffset,std::uint16_t(0));
            watched_stores.clear();
        };
        store(PS2_RAM+0xadeae0+32,(std::uint64_t(rng())<<32)|rng());
        Cpu seed{};
        for(auto &r:seed.r) for(auto &w:r.w) w=rng();
        set32(seed.r[15],i%2);
        set32(seed.r[16],data);
        set32(seed.r[Quad ? 17 : 18],display);
        set32(seed.r[29],sp);
        seed.budget=int(rng()%800)-400;
        g_watch_on=i%5<2;
        g_watch_base=spr?scratch:ram;
        g_watch_end=g_watch_base+(spr ? bank.size() : input.size());
        auto a=seed,b=seed;
        reset();
        if constexpr(HandleOffset==20) retail_compact_pair_packet(a);
        else if constexpr(HandleOffset==40) retail_compact_quad_packet(a);
        else if constexpr(Quad) retail_quad_packet(a);
        else retail_sprite_packet(a);
        const auto stores=watched_stores;
        std::memcpy(expected.data(),PS2_RAM+ram,input.size());
        std::memcpy(expected_bank.data(),PS2_SPR+128,bank.size());
        reset();
        at1_qmap_atlas::emit_qmap_packet<Quad,HandleOffset>(b);
        b.budget-=Quad ? 68 : 48;
        if(std::memcmp(&a,&b,sizeof a) || std::memcmp(expected.data(),PS2_RAM+ram,input.size()) ||
           std::memcmp(expected_bank.data(),PS2_SPR+128,bank.size()) || stores!=watched_stores) {
            std::fprintf(stderr,"Qmap packed output (quad=%d): case %u differs\n",Quad,i);
            return false;
        }
    }
    return true;
}

static void retail_asset_sprite(Cpu &c) {
#include "retail_asset_sprite.inc"
}
static void retail_asset_sprite_finish(Cpu &c) {
#include "retail_asset_sprite_finish.inc"
}

static void retail_asset_quad(Cpu &c) {
#include "retail_asset_quad.inc"
}

static void retail_asset_compact_quad(Cpu &c) {
#include "retail_asset_compact_quad.inc"
}

static void retail_asset_plain_pair(Cpu &c) {
#include "retail_asset_plain_pair.inc"
}

static void retail_asset_compact_pair(Cpu &c) {
#include "retail_asset_compact_pair.inc"
}
static void retail_asset_compact_pair_finish(Cpu &c) {
#include "retail_asset_compact_pair_finish.inc"
}
static void retail_asset_pair_init(Cpu &c) {
#include "retail_asset_pair_init.inc"
}

template<unsigned Kind> static bool exercise_asset_quad(std::mt19937 &rng) {
    constexpr unsigned slot=0x140200, data=0x140300;
    std::array<std::uint8_t,128> input{},expected{};
    for(unsigned i=0;i<8192;++i) {
        for(auto &b:input) b=std::uint8_t(rng());
        Cpu seed{};
        for(auto &r:seed.r) for(auto &w:r.w) w=rng();
        for(auto &f:seed.f) f=rng();
        if(i&1) {seed.f[17]=std::bit_cast<unsigned>(4.f); seed.f[18]=std::bit_cast<unsigned>(-9.f);}
        set32(seed.r[4],slot);
        if constexpr(Kind==0) set32(seed.r[14],data);
        set32(seed.r[6],data+(i&1 ? 8 : 90));
        seed.budget=int(rng()%800)-400;
        g_watch_on=i%5<2; g_watch_base=data; g_watch_end=data+input.size();
        store(PS2_RAM+slot+36,data);
        auto a=seed,b=seed;
        std::memcpy(PS2_RAM+data,input.data(),input.size());
        watched_stores.clear();
        const auto pair=[i](Cpu &c,auto author,auto finish) {
            author(c);
            c.r[31].sd[0]=0x1616D0;
            set32(c.r[4],c.r[16].w[0]+26);
            if(i%3==0) {c.pc=0x305E94;return;}
            retail_asset_pair_init(c);
            finish(c);
        };
        if constexpr(Kind==4) pair(a,retail_asset_compact_pair,retail_asset_compact_pair_finish);
        else if constexpr(Kind==3) retail_asset_compact_quad(a);
        else if constexpr(Kind==2) retail_asset_plain_pair(a);
        else if constexpr(Kind==0) {
            if(i%3!=0) retail_asset_sprite(a);
            retail_asset_sprite_finish(a);
        } else retail_asset_quad(a);
        const auto stores=watched_stores;
        std::memcpy(expected.data(),PS2_RAM+data,input.size());
        std::memcpy(PS2_RAM+data,input.data(),input.size());
        watched_stores.clear();
        if constexpr(Kind==4)
            pair(b,at1_qmap_atlas::author_local_compact_pair,at1_qmap_atlas::finish_local_compact_pair);
        else if constexpr(Kind==3) at1_qmap_atlas::author_local_compact_quad(b);
        else if constexpr(Kind==2) at1_qmap_atlas::author_local_compact_plain_pair(b);
        else if constexpr(Kind==0) {
            if(i%3!=0) at1_qmap_atlas::author_local_sprite(b);
            at1_qmap_atlas::finish_local_sprite(b);
        } else at1_qmap_atlas::author_local_quad(b);
        if(std::memcmp(&a,&b,sizeof a) || std::memcmp(expected.data(),PS2_RAM+data,input.size()) ||
           stores!=watched_stores) {
            std::fprintf(stderr,"Qmap asset quad source (kind=%u): case %u differs\n",Kind,i);
            return false;
        }
    }
    return true;
}

static void retail_field_world_camera(Cpu &c) {
#include "retail_field_world_camera.inc"
}

static bool exercise_field_world_camera(std::mt19937 &rng) {
    constexpr unsigned base=0x150000, slot=0x160000, window=1056;
    std::array<std::uint8_t,window> input{},expected{};
    for(unsigned i=0;i<4096;++i) {
        const auto at=(i%4==3 ? kScratchpadBase+2048 : base);
        const auto camera=at+(i%4==2);
        auto *mem=fast<std::uint8_t>(at);
        for(auto &b:input) b=std::uint8_t(rng());
        Cpu seed{};
        for(auto &r:seed.r) for(auto &w:r.w) w=rng();
        for(auto &v:seed.vu0.vf) for(auto &w:v.w) w=rng();
        seed.budget=int(rng()%800)-400;
        set32(seed.r[16],slot);
        store(PS2_RAM+slot+1344,camera);
        g_watch_on=i%4==1 || i%4==3;
        g_watch_base=at;g_watch_end=at+window;
        auto a=seed,b=seed;
        std::memcpy(mem,input.data(),window);watched_stores.clear();
        retail_field_world_camera(a);
        const auto stores=watched_stores;
        std::memcpy(expected.data(),mem,window);
        std::memcpy(mem,input.data(),window);watched_stores.clear();
        at1_qmap_atlas::prepare_field_world_camera(b);
        if(std::memcmp(&a,&b,sizeof a) || std::memcmp(expected.data(),mem,window) ||
           stores!=watched_stores) {
            std::fprintf(stderr,"World camera producer: case %u differs\n",i);
            return false;
        }
    }
    return true;
}

static void retail_local_bounds(Cpu &c) {
#include "retail_qmap_local_bounds.inc"
}

static bool exercise_local_bounds(std::mt19937 &rng) {
    constexpr unsigned slot=0x170000,list_geometry=0x180000;
    store(PS2_RAM+slot+36,list_geometry);
    for(unsigned i=0;i<8192;++i) {
        Cpu seed{};
        for(auto &r:seed.r) for(auto &w:r.w) w=rng();
        for(auto &f:seed.f) f=rng();
        seed.fcr31=rng();
        seed.budget=int(rng()%1600)-800;
        set32(seed.r[6],slot);
        const auto x=int(rng()%2048)-1024, y=int(rng()%2048)-1024;
        set32(seed.r[4],i%8 ? std::uint32_t(x) : rng());
        set32(seed.r[5],i%8 ? std::uint32_t(y) : rng());
        for(unsigned z:{0,4,12,16})
            store(PS2_RAM+list_geometry+z,std::uint32_t(rng()));
        // Exercise every branch and equality at both ends of both axes.
        if(i%8) {
            const auto offset=[](unsigned mode,unsigned reject) {
                return mode==reject ? 1 : 0;
            };
            store(PS2_RAM+list_geometry,float(x+320+offset(i%8,2)));
            store(PS2_RAM+list_geometry+12,float(x-320-offset(i%8,3)));
            store(PS2_RAM+list_geometry+4,float(y+224+offset(i%8,4)));
            store(PS2_RAM+list_geometry+16,float(y-224-offset(i%8,5)));
        }
        auto a=seed,b=seed;
        retail_local_bounds(a);
        at1_qmap_atlas::test_local_list_bounds(b);
        if(std::memcmp(&a,&b,sizeof a)) {
            std::fprintf(stderr,"Qmap local candidate bounds: case %u differs\n",i);
            return false;
        }
    }
    return true;
}

static std::vector<std::array<unsigned,4>> local_calls;
static unsigned local_mode{};
static void local_list_callback(Cpu &c,unsigned entry,unsigned depth) {
    local_calls.push_back({entry,depth,c.r[5].w[0],c.r[6].w[0]});
    if(entry==126) {
        retail_local_bounds(c);
        if(local_mode==1)c.pc=0x15f5c4|kUnwind;
        return;
    }
    if(entry!=132)std::abort();
    // Source draw callback may alter the live list or yield. Do not pre-read
    // sentinel or bounds that need to be observed after that exact call.
    if(local_mode==2) st32(c.r[5].w[0]+48,0);
    c.budget-=7;
    c.pc=local_mode==3 ? 0x15f730|kUnwind : c.r[31].w[0];
}
static void retail_local_list(Cpu &c,unsigned pc,unsigned depth) {
    switch(pc) {
    case 0x15f63c:goto L_0015F63C;
    case 0x15f6dc:goto L_0015F6DC;
    case 0x15f6f0:goto L_0015F6F0;
    case 0x15f704:goto L_0015F704;
    case 0x15f710:goto L_0015F710;
    default:std::abort();
    }
#include "retail_qmap_local_list.inc"
}

static bool exercise_local_list(std::mt19937 &rng) {
    constexpr unsigned stack=0x170000,slot=0x180000,setup=0x190000,geometry=0x1a0000;
    std::array<std::uint8_t,128> seed_stack{},expected_stack{};
    std::array<std::uint8_t,256> seed_list{},expected_list{};
    unsigned yields=0,draws=0,accepts=0,resumes=0;
    for(unsigned i=0;i<8192;++i) {
        for(auto &b:seed_stack)b=std::uint8_t(rng());
        for(auto &b:seed_list)b=std::uint8_t(rng());
        const auto reset=[&] {
            std::memcpy(PS2_RAM+stack,seed_stack.data(),seed_stack.size());
            std::memcpy(PS2_RAM+slot,seed_list.data(),seed_list.size());
            for(unsigned j=0;j<4;++j) {
                store(PS2_RAM+slot+48*j,j<i%4 ? 1u : 0u);
                store(PS2_RAM+slot+48*j+36,geometry+32*j);
            }
            local_calls.clear();watched_stores.clear();local_yield_count=0;
        };
        for(unsigned j=0;j<4;++j) {
            const auto sign=(j+i)%3 ? 1.f : -1.f;
            for(unsigned a:{0u,4u})store(PS2_RAM+geometry+32*j+a,-sign*1024.f);
            for(unsigned a:{12u,16u})store(PS2_RAM+geometry+32*j+a,sign*1024.f);
        }
        Cpu seed{};
        for(auto &r:seed.r) for(auto &w:r.w) w=rng();
        for(auto &f:seed.f) f=rng();
        seed.f[21]=seed.f[20]=0;
        set32(seed.r[29],stack+64);
        set32(seed.r[4],0x1b0000);
        set32(seed.r[5],slot);
        set32(seed.r[6],setup);
        set32(seed.r[16],slot);
        set32(seed.r[17],0x1b0000);
        seed.r[2].d[0]=i%2;
        seed.f[0]=0;
        seed.budget=int(i%7)*40-120;
        const unsigned pc=std::array{0x15f63c,0x15f6dc,0x15f6f0,0x15f704,0x15f710}[(i/4)%5];
        const unsigned depth=i%11==0 ? kMaxDepth : 0u;
        local_mode=i%9;
        local_yield_enabled=i%3==0;
        g_watch_on=i%5==0;g_watch_base=stack;g_watch_end=slot+256;
        auto a=seed,b=seed;
        const auto run=[&](Cpu &cpu,auto entry) {
            local_yield_enabled=i%3==0;
            entry(cpu,pc,depth);
            const bool suspended=cpu.pc==(0x15f6dcu|kUnwind);
            if(suspended) {
                local_yield_enabled=false;
                cpu.budget=900;
                entry(cpu,0x15f6dc,depth);
            }
            return suspended;
        };
        reset();const bool suspended=run(a,retail_local_list);
        resumes+=suspended;
        const auto stores=watched_stores;
        const auto expected_calls=local_calls;
        const auto expected_yield=local_yield_count;
        yields+=expected_yield;draws+=unsigned(expected_calls.size());
        for(const auto &call:expected_calls)accepts+=call[0]==132;
        std::memcpy(expected_stack.data(),PS2_RAM+stack,expected_stack.size());
        std::memcpy(expected_list.data(),PS2_RAM+slot,expected_list.size());
        reset();const bool native_suspended=run(b,at1_qmap_atlas::route_local_list<local_list_callback>);
        if(suspended!=native_suspended || std::memcmp(&a,&b,sizeof a) || std::memcmp(expected_stack.data(),PS2_RAM+stack,expected_stack.size()) ||
           std::memcmp(expected_list.data(),PS2_RAM+slot,expected_list.size()) ||
           stores!=watched_stores || expected_calls!=local_calls || expected_yield!=local_yield_count) {
            std::fprintf(stderr,"Qmap local roster: case %u at %x differs\n",i,pc);
            return false;
        }
    }
    return yields>0 && draws>0 && accepts>0 && resumes>0;
}

using at1_qmap_atlas::RegistryMember;
static RegistryMember retail_registry_member(Cpu &c,bool start) {
    if(!start)goto L_001B0094;
#include "retail_field_registry_member.inc"
}
static bool retail_registry_bounds(Cpu &c) {
#include "retail_field_registry_bounds.inc"
}

static bool exercise_field_registry(std::mt19937 &rng) {
    constexpr unsigned table=0xd11e20,object=0x190000,stack=0x180000;
    for(unsigned i=0;i<8192;++i) {
        Cpu a{};
        for(auto &r:a.r)for(auto &w:r.w)w=rng();
        a.budget=int(rng()%800)-400;
        set32(a.r[14],0xd10000);set32(a.r[15],(i%2048)*4);
        store(PS2_RAM+table+(i%2048)*4+120,i%4 ? object : 0u);
        store(PS2_RAM+object+40,std::uint32_t(rng()));
        const bool start=i%2;
        auto b=a;
        const auto aa=retail_registry_member(a,start);
        const auto bb=start ? at1_qmap_atlas::select_field_registry_member<true>(b) :
                              at1_qmap_atlas::select_field_registry_member<false>(b);
        if(aa!=bb || std::memcmp(&a,&b,sizeof a))return false;
        const int x=int(rng()%2200)-800,y=int(rng()%2200)-800;
        set32(a.r[14],i%8 ? std::uint32_t(x) : rng());
        set32(a.r[13],i%8 ? std::uint32_t(y) : rng());
        set32(a.r[29],stack+(i%7==0));
        set32(a.r[16],object);
        for(unsigned off:{32u,34u,36u,38u})
            store(PS2_RAM+object+off,std::uint16_t(i%8 ? (off%4 ? -128 : 128) : rng()));
        b=a;
        g_watch_on=i%5==0;g_watch_base=stack;g_watch_end=stack+32;
        const auto run=[&](Cpu &cpu,auto fn) {
            store(PS2_RAM+stack+4,std::uint64_t(UINT64_MAX));
            watched_stores.clear();
            return fn(cpu);
        };
        const auto first=run(a,retail_registry_bounds);
        const auto expected_writes=watched_stores;
        std::array<std::uint8_t,16> expected{};
        std::memcpy(expected.data(),PS2_RAM+stack,expected.size());
        const auto second=run(b,at1_qmap_atlas::select_field_registry_bounds);
        if(first!=second || std::memcmp(&a,&b,sizeof a) || expected_writes!=watched_stores ||
           std::memcmp(expected.data(),PS2_RAM+stack,expected.size())) {
            std::fprintf(stderr,"field object registry bounds drift at %u\n",i);
            return false;
        }
    }
    return true;
}

static bool retail_quad_projection(Cpu &c) {
#include "retail_qmap_quad_projection.inc"
}

static bool exercise_quad_projection(std::mt19937 &rng) {
    constexpr unsigned base=0x180000,window=512;
    unsigned yields=0,continued_events=0;
    for(unsigned i=0;i<8192;++i) {
        const unsigned sp=base+(i%7==1 ? 1 : 0);
        std::array<std::uint8_t,window> input{},expected{};
        for(auto &v:input)v=std::uint8_t(rng());
        Cpu seed{};
        for(auto &r:seed.r)for(auto &w:r.w)w=rng();
        for(auto &v:seed.vu0.vf)for(auto &w:v.w)w=0;
        seed.vu0.vf[0].w[3]=0x3f800000;
        for(unsigned j=0;j<4;++j)seed.vu0.vf[20+j].w[j]=0x3f800000;
        set32(seed.r[29],sp);set32(seed.r[11],sp+160);
        set32(seed.r[10],sp+32);set32(seed.r[9],4);
        const unsigned next=i%9==2 ? 1u : 0u;
        set32(seed.r[12],next);set32(seed.r[15],16*next+(i%7==2?16:0));
        seed.budget=i%3==0 ? -32 : 999;
        scheduled_corner=base+48; // event may replace the second corner even on false preempt
        g_watch_on=i%7==3;g_watch_base=base;g_watch_end=base+window;
        const auto reset=[&] {
            std::memcpy(PS2_RAM+base,input.data(),input.size());
            for(unsigned j=0;j<4;++j) {
                constexpr unsigned w=0x3f800000;
                const auto x=std::bit_cast<unsigned>(float(int(i%21)-2+int(j)));
                const auto y=std::bit_cast<unsigned>(float(1200+i%21+j));
                const auto z=std::bit_cast<unsigned>(float(200+j));
                const std::array<unsigned,4> local{x,y,z,w};
                std::memcpy(PS2_RAM+((sp+32+j*16)&~15u),local.data(),16);
            }
            watched_stores.clear();local_yield_count=0;
        };
        const auto run=[&](Cpu &state,auto fn) {
            local_yield_enabled=i%2==0;
            const bool finished=fn(state);
            if(finished)return true;
            local_yield_enabled=false;state.budget=1000;
            if(!fn(state))std::abort();
            return false;
        };
        auto a=seed,b=seed;
        reset();const auto one=run(a,retail_quad_projection);
        const auto trace=watched_stores;
        const unsigned events=local_yield_count;
        if(!one)++yields;
        else if(events)++continued_events;
        std::memcpy(expected.data(),PS2_RAM+base,window);
        reset();const auto two=run(b,at1_qmap_atlas::project_quad_corners);
        if(one!=two || std::memcmp(&a,&b,sizeof a) || std::memcmp(expected.data(),PS2_RAM+base,window) ||
           trace!=watched_stores || events!=local_yield_count) {
            std::fprintf(stderr,"quad projected-register forwarding mismatch %u\n",i);
            return false;
        }
    }
    scheduled_corner=0;
    return yields>0 && continued_events>0;
}

// Round-trip the immutable world receipt through the exact original 15F428
// placement and the original 15C4DC corner loop, not another native oracle.
static bool exercise_camera_quad(std::mt19937 &rng) {
    constexpr unsigned context=0x190000,slot=context+2048,sp=slot+128;
    const auto delta=[&] {return float(int(rng()%1024)-512)/1024.f;};
    using namespace scene_source;
    g_watch_on=false;scheduled_corner=0;
    for(unsigned i=0;i<4096;++i) {
        Qmap source{};
        source.version=qmap_version;source.kind=qmap_quad;
        source.camera.identity=source.camera.generation=source.camera.sample=1;
        source.anchor={delta()*10.f,delta()*10.f,30.f+delta(),1.f};
        source.camera.view={Vector{1.f,delta(),delta(),0.f},
            Vector{delta(),1.f,delta(),0.f},Vector{delta(),delta(),1.f,0.f},
            Vector{delta(),delta(),delta(),1.f}};
        source.camera.projection={Vector{8.f,0.f,0.f,0.f},
            Vector{0.f,8.f,0.f,0.f},Vector{2048.f,2048.f,200.f,1.f},
            Vector{delta(),delta(),10.f,0.f}};
        source.billboard={Vector{1.f,delta(),delta(),0.f},
            Vector{delta(),1.f,delta(),0.f},Vector{delta(),delta(),1.f,0.f}};
        for(auto &p:source.local)p={delta()*20.f,delta()*20.f,delta()*4.f,1.f};
        Cpu state{};
        state.budget=1000;state.vu0.vf[0].w[3]=0x3f800000u;
        set32(state.r[18],context);set32(state.r[15],slot+16);
        set32(state.r[17],context+64);set32(state.r[20],context+144);
        set32(state.r[21],context+208);set32(state.r[22],context+80);
        set32(state.r[23],context+384);
        std::memcpy(PS2_RAM+slot+16,source.anchor.data(),16);
        std::memcpy(PS2_RAM+context+80,source.camera.view.data(),64);
        std::memcpy(PS2_RAM+context+144,source.camera.projection.data(),64);
        std::memcpy(PS2_RAM+context+336,source.billboard.data(),48);
        retail_record_basis(state);
        set32(state.r[29],sp);set32(state.r[11],sp+160);set32(state.r[10],sp+32);
        set32(state.r[9],4);set32(state.r[12],0);set32(state.r[15],0);
        std::memcpy(PS2_RAM+sp+32,source.local.data(),64);
        std::array<Reg128,4> out{};
        if(!retail_quad_projection(state) || state.r[12].w[0]!=4 ||
           !field_camera::qmap_corners(source,out) ||
           std::memcmp(out.data(),PS2_RAM+sp+160,64)) {
            std::fprintf(stderr,"typed Qmap world projection mismatch %u\n",i);
            return false;
        }
    }
    Qmap unsupported{};
    std::array<Reg128,4> out{};
    return !field_camera::qmap_corners(unsupported,out);
}

// Test the stateless renderer arithmetic at signed-zero, denormal,
// smallest normal and exponent-255/saturation boundaries; the guest
// interpreter's integer VU primitives remain the independent result oracle.
static bool exercise_camera_math(std::mt19937 &rng) {
    constexpr std::array<std::uint32_t,12> edges{
        0,0x80000000,0x007fffff,0x807fffff,0x00800000,0x80800000,
        0x3f800000,0xbf800000,0x7f7fffff,0xff7fffff,0x7fffffff,0xffffffff};
    const auto random_word=[&]() -> std::uint32_t {
        return rng()%3 ? rng() : edges[rng()%edges.size()];
    };
    for(unsigned test=0;test<32768;++test) {
        std::array<Reg128,4> cols;
        Reg128 local,clip{};
        for(auto &c:cols)for(auto &x:c.w)x=random_word();
        for(auto &x:local.w)x=random_word();
        if(test%4==0)local.w[3]=0;
        if(test%4==1)local.w[3]=edges[1];
        if(test%4==2)local.w[3]=edges[6];
        for(unsigned lane=0;lane<4;++lane) {
            auto v=fp::mul(cols[0].w[lane],local.w[0]);
            for(unsigned j=1;j<4;++j)v=fp::add(v,fp::mul(cols[j].w[lane],local.w[j]));
            clip.w[lane]=v;
        }
        const auto exact=field_camera::source_product(cols,local);
        if(std::memcmp(&clip,&exact,sizeof clip))return false;
        const auto q=fp::div(0x3f800000u,clip.w[3]).value;
        for(unsigned j=0;j<3;++j)clip.w[j]=fp::to_fixed(fp::mul(clip.w[j],q),j==2?0:4);
        clip.w[3]=fp::to_fixed(clip.w[3],0);
        const auto fixed=field_camera::fixed_corner(exact);
        if(std::memcmp(&clip,&fixed,sizeof clip))return false;
    }
    return true;
}

int main() {
    std::mt19937 rng(0x3375d003u);
    if(!exercise_camera_math(rng)) return 1;
    std::puts("Typed Qmap: 32768 exact signed/edge SIMD versus integer arithmetic cases");
    if(!exercise_camera_quad(rng)) return 1;
    std::puts("Typed Qmap: 4096 exact retail camera/placement/corner output comparisons");
    if(!exercise_field_world_camera(rng)) return 1;
    std::puts("Field projection: 4096 exact camera and draw basis, CPU and watched store traces");
    if(!exercise_quad_projection(rng)) return 1;
    std::puts("Qmap: 8192 exact quad projector register/store/yield results");
    if(!exercise_field_registry(rng)) return 1;
    std::puts("Qmap: 8192 exact field registry admission, bounds and guest writes");
    if(!exercise_local_list(rng)) return 1;
    std::puts("Qmap: 8192 exact local roster calls, writes, depth and yield states");
    if(!exercise_local_bounds(rng)) return 1;
    std::puts("Qmap: 8192 exact local list bounds with retail FPU, CPU and return state");
    if(!exercise<2>(rng) || !exercise<4>(rng)) return 1;
    std::puts("Qmap local corner intake: 8192 exact CPU, guest frame and watched store traces");
    if(!exercise<2,2>(rng) || !exercise<4,3>(rng) || !exercise<4,3,true>(rng) ||
       !exercise<2,4>(rng)) return 1;
    std::puts("Qmap compact corner intake: 16384 exact source/continuation states and watched store traces");
    for(unsigned r=0;r<5;++r) if(!exercise_basis(rng,r)) return 1;
    std::puts("Qmap actual matrix producers: 20480 exact CPU/VU states, result columns and watched store traces");
    if(!exercise_reused_basis()) return 1;
    std::puts("Qmap shared matrix: exact retail warm/cold, sticky MAC, operand change, reset and resume states");
    if(!exercise_packet<false>(rng)) return 1;
    std::puts("Qmap native sprite emitter: 4096 exact packet layouts and writer states");
    if(!exercise_packet<true>(rng)) return 1;
    std::puts("Qmap native quad emitter: 4096 exact packet layouts and writer states");
    if(!exercise_packet<false,20>(rng) || !exercise_packet<true,40>(rng)) return 1;
    std::puts("Qmap compact emitters: 8192 exact packet layouts and writer states");
    if(!exercise_asset_quad<0>(rng)) return 1;
    std::puts("Qmap native kind0 author: 8192 exact asset, sprite and direct continuation states");
    if(!exercise_asset_quad<1>(rng)) return 1;
    std::puts("Qmap native kind1 author: 8192 exact asset, local XYZ/UV and writer states");
    if(!exercise_asset_quad<2>(rng)) return 1;
    std::puts("Qmap native kind2 author: 8192 exact asset, plain compact pair and writer states");
    if(!exercise_asset_quad<3>(rng)) return 1;
    std::puts("Qmap native kind3 author: 8192 exact asset, compact XYZ/UV and writer states");
    if(!exercise_asset_quad<4>(rng)) return 1;
    std::puts("Qmap native kind4 author: 8192 exact asset, compact pair and initializer states");
}
