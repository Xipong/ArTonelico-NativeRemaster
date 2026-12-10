#include "fixtures/ee_ram_only.hpp"
#include "ps2/generated.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <fstream>
#include <iostream>
#include <string_view>
#include <vector>

using namespace ps2;

namespace ps2 {
bool preempt(Cpu&) { throw std::runtime_error("budget"); }
}

// Each process runs one viewer with its own allowed widget calls. Nothing is
// inferred from generated C++ unit numbers or from the order of their labels.
static void (*widget)(Cpu&, unsigned);
void viewer_call(Cpu& c, unsigned pc, unsigned) {
    widget(c, pc);
    c.pc = c.r[31].w[0];
}

#include "fixture.hpp"
using namespace viewers;

static constexpr unsigned O = 0x1200000, SP = 0x1e00000, CTX = 0x1100000;
static Cpu cpu(unsigned budget = 1000000) {
    Cpu c{};
    c.budget = budget;
    c.r[4].w[0] = O;
    c.r[29].w[0] = SP;
    c.r[31].w[0] = 0x765432;
    return c;
}

static void load_table(const char* elf, unsigned address, unsigned size) {
    std::ifstream file(elf, std::ios::binary);
    file.seekg(address - 0xff000);
    file.read(reinterpret_cast<char*>(g_ram + address), size);
    assert(file.gcount() == size);
}

static void gallery_source(const char* elf) {
    static std::vector<int> resources;
    static std::vector<unsigned> draws;
    constexpr unsigned TABLE = 0x896b70, FLAGS = 0xc3f823;
    load_table(elf, TABLE, 60 * 12);
    widget = [](Cpu& c, unsigned pc) {
        switch (pc) {
        case 0x133cc8: resources.push_back(c.r[4].sw[0]); break;
        case 0x142158: break;
        case 0x2d7250: assert(pc == c.r[31].w[0]); break; // End of the table binding.
        case 0x142ca8:
            assert(c.r[5].w[0] == 7 && c.r[7].w[0] == 1);
            assert(c.r[6].w[0] == ld32(O + 4140) && c.r[8].w[0] == O + 3328);
            break;
        case 0x142730: case 0x11399c: case 0x134c34: case 0x11e3d4: case 0x2c5570:
            draws.push_back(pc);
            break;
        default: throw std::runtime_error("unexpected gallery call");
        }
    };
    unsigned cases=0,overlays=0;
    for(int pattern=-3;pattern<60;++pattern){
     std::array<std::uint8_t,60> flags{};std::vector<unsigned> rows;
     for(unsigned i=0;i<60;++i){flags[i]=(pattern==-2||pattern==-1&&i%3==0||pattern==int(i))?255:0;st8(FLAGS+i,flags[i]);if(static_cast<std::int16_t>(ld16(TABLE+12*i+6))==1||flags[i])rows.push_back(i);}
     assert(rows.size()>=2&&rows.size()<=60);
     resources.clear();auto c=cpu();gallery_map(c);
     assert(ld32(O+4140)==rows.size()&&ld32(O+4016)==0);
     assert(resources==std::vector<int>{static_cast<std::int16_t>(ld16(TABLE+12*rows[0]+4))});
     for(unsigned i=0;i<rows.size();++i){assert(ld16(O+4020+2*i)==rows[i]);assert(ld16(O+3328+8*i)==0&&ld16(O+3330+8*i)==3);assert(ld32(O+3332+8*i)==ld32(TABLE+12*rows[i]));}
     for(unsigned row=0;row<rows.size();++row)for(unsigned edge:{0u,32u,128u,1024u,2048u,16384u,8192u,32768u}){
      st32(O+4016,row);st32(0xadea30,edge);st16(0xadea42,0);st16(0xadea46,0);resources.clear();c=cpu();gallery_update(c);
      unsigned expected=row;if(edge==32)expected=(row+1)%rows.size();if(edge==128)expected=(row+rows.size()-1)%rows.size();if(edge==1024)expected=0;if(edge==2048)expected=rows.size()-1;
      assert(ld32(O+4016)==expected);assert(c.pc==0x765432&&c.r[29].w[0]==SP&&c.r[2].sw[0]==(edge==16384?1:-1));
      const bool load=edge==32||edge==128||edge==1024||edge==2048;
      assert(resources.size()==unsigned(load));if(load)assert(resources[0]==static_cast<std::int16_t>(ld16(TABLE+12*rows[expected]+4)));
      assert(std::equal(flags.begin(),flags.end(),g_ram+FLAGS));++cases;
     }
     for(unsigned row:{0u,unsigned(rows.size()/2),unsigned(rows.size()-1)})for(unsigned repeat:{0u,14u,15u,16u,17u,20u})for(bool right:{false,true}){
      st32(O+4016,row);st32(0xadea30,0);st16(0xadea42,right?repeat:0);st16(0xadea46,right?0:repeat);resources.clear();c=cpu();gallery_update(c);
      unsigned expected=row;const bool active=repeat>=15&&!(repeat&5);if(active&&right&&row+1<rows.size())++expected;if(active&&!right&&row)--expected;
      assert(ld32(O+4016)==expected);assert(resources.size()==unsigned(expected!=row));if(expected!=row)assert(resources[0]==static_cast<std::int16_t>(ld16(TABLE+12*rows[expected]+4)));++cases;
     }
     st32(O+4016,0);st32(O+3916,O+0x10000);
     for(bool hidden:{false,true}){
      st32(O+0x10000+72,0xdeadbeef);st32(0xadea28,hidden?32768:0);draws.clear();c=cpu();c.r[4].w[0]=0x1100000;c.r[5].w[0]=O;gallery_draw(c);
      const std::vector<unsigned> visible{0x11399c,0x134c34,0x11e3d4,0x2c5570,0x142730},image{0x11399c,0x134c34};
      assert(draws==(hidden?image:visible));assert(ld32(O+0x10000+72)==(hidden?0xdeadbeefu:ld32(TABLE+12*rows[0])));assert(c.pc==0x765432&&c.r[29].w[0]==SP);++overlays;
     }
    }
    std::cout<<"Gallery source PASS: "<<cases<<" navigation, "<<overlays<<" overlay cases\n";
}

static void grathnode_source() {
    struct Call { unsigned pc, a, b, c, d; };
    static std::vector<Call> calls;
    static int list_result;
    widget = [](Cpu& c, unsigned pc) {
        switch (pc) {
        case 0x2c47fc:
            assert(c.r[4].w[0] == O + 1036);
            c.r[2].sd[0] = static_cast<std::int16_t>(ld16(O + 2068));
            return;
        case 0x31add8: c.r[2].sd[0] = list_result; break;
        case 0x2c42b8: case 0x2c54f0: case 0x2c5538: case 0x2c4410:
        case 0x2c5554: case 0x2c44b0: case 0x2c5570: case 0x2c44cc:
        case 0x31ada8: case 0x31bf00: case 0x31ae48: case 0x31adf4:
        case 0x31d610: case 0x31d804: case 0x31d7c0: case 0x31dd74:
        case 0x31dbc4: case 0x2bfa50: case 0x2bfb0c: case 0x2bfb44:
        case 0x11399c: case 0x134c34: break;
        default: throw std::runtime_error("unexpected Grathnode call");
        }
        calls.push_back({pc, c.r[4].w[0], c.r[5].w[0], c.r[6].w[0], c.r[7].w[0]});
    };
    auto count = [](unsigned pc) { return std::count_if(calls.begin(), calls.end(), [pc](auto x){ return x.pc == pc; }); };
    auto call = [](unsigned pc) {
        auto i = std::find_if(calls.begin(), calls.end(), [pc](auto x){ return x.pc == pc; });
        assert(i != calls.end());
        return *i;
    };
    auto c=cpu(100000);grath_init(c);assert(c.pc==0x765432&&c.r[29].w[0]==SP);
    assert(ld32(O+24876)==1&&ld32(O+27888)==0xffffffff&&ld32(O+27892)==0xffffffff);
    assert(call(0x31d804).a==O+24880&&call(0x31d804).b==5);
    assert(call(0x2bfb0c).a==O+27472&&call(0x2bfb0c).b==16);
    calls.clear();c=cpu(100000);grath_activate(c);assert(c.pc==0x765432&&c.r[29].w[0]==SP);assert(call(0x2c4410).a==O+1036&&call(0x2c5554).a==O+27780&&call(0x2c5554).b==0xa3aef8);
    unsigned cases=0;
    // Category/list outcomes are explicit captured widget boundaries, not modeled pad movement.
    for(unsigned category=0;category<8;++category)for(int previous:{-1,int(category),int((category+1)%8)})
    for(unsigned row:{0u,1u,7u,31u})for(int result:{-1,0,1,2})for(bool detail_changed:{false,true}){
     st16(O+2068,category);st32(O+27888,previous);st16(O+3296,row);
     const unsigned item=600+row;st16(O+22608+2*row,item);st32(O+27892,detail_changed?0xffffffff:item);
     st64(O+3296,ld64(O+3296)|(1ull<<57));calls.clear();list_result=result;c=cpu(100000);grath_update(c);
     assert(c.pc==0x765432&&c.r[29].w[0]==SP&&c.r[2].sw[0]==(result==2?1:-1));
     assert(count(0x2c44b0)==1&&count(0x31add8)==1);
     if(previous!=int(category)){
      auto x=call(0x31bf00);assert(x.a==O+2192&&x.b==16&&x.c==category+9&&x.d==3);
      assert(count(0x31ae48)==unsigned(previous>=0));assert(!(ld64(O+3296)&(1ull<<57)));
      assert(ld32(O+27888)==category&&ld32(O+4436)==28192&&ld32(O+4440)==30784);
     }else{assert(count(0x31bf00)==0&&count(0x31ae48)==0);}
     assert(count(0x31d7c0)==unsigned(detail_changed)&&count(0x31dd74)==unsigned(detail_changed));
     if(detail_changed){auto x=call(0x31d7c0);assert(x.a==O+24880&&x.b==item);assert(ld32(O+27892)==item);}
     ++cases;
    }
    calls.clear();c=cpu(100000);c.r[4].w[0]=CTX;c.r[5].w[0]=O;grath_draw(c);
    std::vector<unsigned> order;for(auto x:calls)order.push_back(x.pc);
    assert((order==std::vector<unsigned>{0x11399c,0x134c34,0x2bfb44,0x2c5570,0x2c44cc,0x31adf4,0x31dbc4}));
    assert(call(0x2c44cc).b==O+1036&&call(0x31adf4).b==O+2192&&call(0x31dbc4).b==O+24880);
    assert(c.pc==0x765432&&c.r[29].w[0]==SP);
    std::cout<<"Grathnode source PASS: "<<cases<<" routing cases\n";
}

static void reyvateil_source(const char* elf) {
    constexpr unsigned ACTORS = 0x1300000, TABLE = 0x6f2028;
    static constexpr unsigned actors[] = {1, 2, 7};
    static unsigned availability, popup_count, child_calls, looked_up;
    static int selector_result;
    static std::vector<int> portraits;
    load_table(elf, TABLE, 32);
    widget = [](Cpu& c, unsigned pc) {
        const auto a = c.r[4].w[0], b = c.r[5].w[0];
        switch (pc) {
        case 0x186c88: case 0x185d18: {
            auto i = std::find(std::begin(actors), std::end(actors), a);
            assert(i != std::end(actors));
            if (pc == 0x186c88) c.r[2].w[0] = (availability >> (i - std::begin(actors))) & 1;
            else { looked_up = a; c.r[2].w[0] = ACTORS + 256 * a; }
            break;
        }
        case 0x2bebb8:
            assert(a == O + 1452 && b == 0x417c30 && c.r[7].w[0] == 1);
            assert(c.r[8].w[0] == O + 3612 && c.r[9].w[0] == 0);
            popup_count = c.r[6].w[0];
            break;
        case 0x2bec34: assert(a == O + 1452 && b == 34 && c.r[6].w[0] == 50); break;
        case 0x2bec40: assert(a == O + 1452); c.r[2].sd[0] = selector_result; break;
        case 0x2c5554: assert(a == O + 1344 && b == 0xa3acf8); break;
        case 0x11e504: assert(a == O + 3660 || a == O + 3760); break;
        case 0x133cc8: portraits.push_back(c.r[4].sw[0]); break;
        case 0x13cc38: assert(a == O && b == 1); ++child_calls; break;
        default: throw std::runtime_error("unexpected Reyvateil call");
        }
    };
    for(unsigned mask=0;mask<8;++mask){
     availability=mask;popup_count=99;auto c=cpu();reyv_initialize(c);
     unsigned row=0;for(unsigned i=0;i<3;++i)if(mask&(1u<<i)){assert(ld16(O+3612+row*8)==3&&ld16(O+3614+row*8)==3&&ld32(O+3616+row*8)==ld32(TABLE+4*actors[i]));++row;}
     assert(popup_count==row&&c.pc==0x765432&&c.r[29].w[0]==SP);
    }
    unsigned cases=0;
    for(unsigned row=0;row<3;++row)for(int level:{-1,0,5,6,10,11,127})for(int result:{-1,0,1,2,3})for(bool same_portrait:{false,true}){
     st16(O+2510,row);st8(ACTORS+256*actors[row]+73,std::uint8_t(level));st32(0xc3ee20,same_portrait?302+row:0xffffffff);
     st32(0xc3ee28,77);st32(0xc3ee2c,9);st8(O+2525,64);st8(O+2522,1);st8(O+2524,8);
     selector_result=result;child_calls=0;looked_up=0;portraits.clear();auto c=cpu();reyv_update(c);
     assert(c.pc==0x765432&&c.r[29].w[0]==SP&&c.r[2].sw[0]==(result==2?1:-1));
     assert(looked_up==actors[row]&&ld32(O+7076)==row);assert(std::int32_t(ld32(O+7136))==std::min(level,row<2?10:5));
     assert(portraits.size()==unsigned(!same_portrait));if(!same_portrait){assert(portraits[0]==int(302+row)&&ld32(0xc3ee28)==0&&ld32(0xc3ee2c)==4);}else{assert(ld32(0xc3ee28)==77&&ld32(0xc3ee2c)==9);}
     assert(child_calls==unsigned(result==1));if(result==1)assert(ld8(O+2522)==64&&ld8(O+2524)==0);
     ++cases;
    }
    std::cout<<"Reyvateil source PASS: 8 availability, "<<cases<<" root routing cases\n";
}

static void reyvateil_child_source(const char* elf) {
    constexpr unsigned TABLE = 0xa3ad50;
    static int selector_result, details;
    static unsigned child, song, portrait, bounds;
    static std::vector<unsigned> fades;
    load_table(elf, TABLE, 12);
    widget = [](Cpu& c, unsigned pc) {
        const auto a = c.r[4].w[0], b = c.r[5].w[0];
        switch (pc) {
        case 0x2bebb8:
            assert(a == O + 2532 && b == 0x417c30 && c.r[6].w[0] == 3);
            assert(c.r[7].w[0] == 1 && c.r[8].w[0] == O + 3636 && c.r[9].w[0] == 0);
            st32(O + 2548, 1);
            break;
        case 0x2bec34: assert(a == O + 2532 && b == 34 && c.r[6].w[0] == 50); break;
        case 0x2bec40: assert(a == O + 2532); c.r[2].sd[0] = selector_result; break;
        case 0x2bfb9c: assert(a == O + 1036); ++bounds; break;
        case 0x2c5554: assert(a == O + 1344 && b == 0xa3ad60); break;
        case 0x11e530: case 0x11e560: assert(a == O + 3660); fades.push_back(pc); break;
        case 0x2d4b7c: assert(a == O); c.r[2].sd[0] = details; break;
        case 0x2cadcc: song = a; break;
        case 0x133cc8: portrait = a; break;
        case 0x13cc38: assert(a == O && c.r[31].w[0] == 0x2d50b0); child = b; break;
        default: throw std::runtime_error("unexpected child call");
        }
    };
    st8(O+2526,32);st8(O+2522,128);st8(O+2524,16);auto c=cpu();child_initialize(c);
    assert(c.pc==0x765432&&c.r[29].w[0]==SP&&ld8(O+2522)==32&&ld8(O+2524)==0);
    for(unsigned i=0;i<3;++i)assert(ld16(O+3636+8*i)==3&&ld16(O+3638+8*i)==3&&ld32(O+3640+8*i)==ld32(TABLE+4*i));
    unsigned cases=0;
    for(unsigned actor=0;actor<3;++actor)for(unsigned option=0;option<3;++option)for(int level:{-1,0,5})for(int count:{0,2})for(int result:{-1,0,1,2,5}){
     st16(O+3590,option);st32(O+7076,actor);st32(O+7136,unsigned(level));st8(O+3602,128);st8(O+3604,16);st8(O+3605,128);st8(O+3606,32);
     selector_result=result;details=count;child=song=portrait=99;bounds=0;fades.clear();c=cpu();child_update(c);
     assert(c.pc==0x765432&&c.r[29].w[0]==SP&&c.r[2].sw[0]==(result==2?1:-1));
     if(result==1){
      unsigned expected=option==0?(level>0?2:4):option==1&&count>0?5:99;
      assert(child==expected&&song==(option==2?actor:99)&&portrait==302+actor&&bounds==1);
      assert((fades==std::vector<unsigned>{0x11e530,0x11e560}));assert(ld8(O+3602)==128&&ld8(O+3604)==0);
     }else{assert(child==99&&song==99&&portrait==99&&bounds==0&&fades.empty());assert(ld8(O+3602)==(result==2?32:128));assert(ld8(O+3604)==(result==2?0:16));}
     ++cases;
    }
    std::cout<<"Reyvateil child source PASS: option labels and "<<cases<<" dispatch cases\n";
}

static void reyvateil_deeper_source() {
    constexpr unsigned T = 0x1300000;
    static std::vector<unsigned> fades;
    static unsigned hidden, actor_mode, actor_enabled, actor_id, heading, label, portrait, requests, closed, detail_actor;
    static int list_result;
    widget = [](Cpu& c, unsigned pc) {
        const auto a = c.r[4].w[0], b = c.r[5].w[0];
        switch (pc) {
        case 0x11e504: case 0x11e530: fades.push_back(a - O); break;
        case 0x2d6164: assert(a == O + 3960); ++hidden; break;
        case 0x2d5bdc: assert(a == O + 3960); detail_actor = b; break;
        case 0x2c4270: assert(a == O + 4172); actor_mode = b; actor_enabled = c.r[6].w[0]; break;
        case 0x2c40fc: assert(a == O + 4172); actor_id = b; break;
        case 0x2c5554: assert(a == O + 1344); label = b; break;
        case 0x2bfbec: case 0x2bfc98: assert(a == O + 1036); ++heading; break;
        case 0x142294: assert(a == O + 4480); c.r[2].sd[0] = list_result; break;
        case 0x142a58: assert(a == O + 4480); ++closed; break;
        case 0x133cc8: portrait = a; ++requests; break;
        case 0x1888b8: c.r[2].sd[0] = a + 1000; break;
        case 0x1888e0: c.r[2].sd[0] = a + 2000; break;
        case 0x18894c: c.r[2].sd[0] = a + 3000; break;
        default: throw std::runtime_error("unexpected detail call");
        }
    };
   unsigned cases=0;
    for(unsigned actor=0;actor<3;++actor){st32(O+7076,actor);heading=0;detail_actor=actor_id=label=99;auto c=cpu();stage4_initialize(c);assert(c.pc==0x765432&&c.r[29].w[0]==SP);assert(detail_actor==actor&&actor_id==(actor==0?1u:actor==1?2u:7u)&&actor_mode==0&&actor_enabled==1&&label==0xa3ae10&&heading==2);}
    for(unsigned stage:{2u,4u})for(unsigned mask=0;mask<65536;++mask){
     st64(O,stage|(std::uint64_t(stage)<<16));st32(0xadea30,mask);fades.clear();hidden=0;actor_mode=actor_enabled=99;auto c=cpu();if(stage==2)stage2_update(c);else stage4_update(c);
     const bool cancel=mask&16384,change=stage==2&&!cancel&&(mask&4096);assert(c.pc==0x765432&&c.r[29].w[0]==SP&&c.r[2].sw[0]==(cancel?1:-1));assert(ld16(O)==(change?3:stage)&&ld16(O+2)==stage&&bool(ld32(O+4)&1)==change);
     assert(hidden==(cancel||change?1u:0u));assert(actor_mode==(cancel?1u:99u)&&actor_enabled==(cancel?0u:99u));
     if(stage==2&&cancel)assert((fades==std::vector<unsigned>{3860}));else if(change)assert((fades==std::vector<unsigned>{3760,3860}));else assert(fades.empty());++cases;
    }
    constexpr unsigned ids[]={5,17,50,76};st32(O+4376,T);for(unsigned row=0;row<4;++row)st32(O+7032+row*4,ids[row]);
    for(unsigned row=0;row<4;++row)for(int result:{-1,0,1,2,3,5})for(bool same:{false,true}){
     st16(O+5568,row);st32(0xc3ee20,same?67+ids[row]:999);st32(0xc3ee28,128);st32(0xc3ee2c,0);list_result=result;requests=closed=0;fades.clear();auto c=cpu();stage5_update(c);
     assert(c.pc==0x765432&&c.r[29].w[0]==SP&&c.r[2].sw[0]==(result==2?1:-1));assert(requests==(same?0u:1u));if(!same)assert(portrait==67+ids[row]&&ld32(0xc3ee28)==0&&ld32(0xc3ee2c)==4);else assert(ld32(0xc3ee28)==128);
     assert(ld32(T+120)==ids[row]+3000&&ld32(T+160)==1037&&ld32(T+168)==ids[row]+4000);assert(closed==(result==2?1u:0u));if(result==2)assert((fades==std::vector<unsigned>{4376}));else assert(fades.empty());++cases;
    }
    std::cout<<"Reyvateil deeper source PASS "<<cases<<" cases\n";
}

static void reyvateil_draw() {
    // Child render/stat endpoints are captured, not actual packets or actor data.
    constexpr unsigned SP = O - 48;
    static std::vector<unsigned> calls;
    static unsigned expected_actor;
    widget = [](Cpu& c, unsigned pc) {
        const auto a = c.r[4].w[0], b = c.r[5].w[0];
        switch (pc) {
        case 0x134c34: assert(a == CTX && c.r[31].w[0] == 0x2d494c && c.r[29].w[0] == SP - 64); break;
        case 0x2bfb44: assert(a == CTX && b == O + 1036); break;
        case 0x2bec78: assert(a == CTX && (b == O + 1452 || b == O + 2532)); break;
        case 0x2c4178: assert(a == CTX && b == O + 4172); break;
        case 0x2c5570: assert(a == CTX && b == O + 1344); break;
        case 0x11e3d4: assert(a == CTX && (b == O + 3660 || b == O + 3760 || b == O + 3860 || b == O + 4376)); break;
        case 0x18b2b0: assert(a == expected_actor); c.f[0] = 0x3f800000; break;
        case 0x142730: assert(a == CTX && b == O + 4480); break;
        case 0x2d4488: case 0x2d45ac: {
            assert(a == O && b == SP - 64 && c.r[6].w[0] == SP - 60);
            const unsigned marker = pc == 0x2d4488 ? 54 : 57;
            st32(b, marker);
            st32(c.r[6].w[0], marker + 1);
            break;
        }
        case 0x2d46d0: assert(a == O); c.r[2].w[0] = 7; break;
        case 0x2d5ac8: assert(a == ld32(O + 7076) && b == ld32(O + 7136) - 1); c.r[2].w[0] = 19; break;
        case 0x2d5c1c: assert(a == CTX && b == O + 3960); break;
        default: throw std::runtime_error("unexpected draw call");
        }
        calls.push_back(pc);
    };
    const std::vector<unsigned> full={0x134c34,0x2bfb44,0x2c4178,0x2c5570,0x2d4488,0x2d45ac,0x2d46d0,0x11e3d4,0x18b2b0,0x11e3d4,0x2d5ac8,0x11e3d4,0x2d5c1c,0x11e3d4,0x2bec78,0x2bec78,0x142730};
    unsigned cases=0;
    for(unsigned stage=0;stage<6;++stage)for(unsigned held:{0u,0x8000u,0xffffu})for(unsigned row=0;row<3;++row)for(unsigned level:{0u,5u,10u}){
     // Synthetic writable template buffers, not extracted game assets.
     st32(O+3660,0x1400000);st32(O+3760,0x1401000);st32(O+3860,0x1402000);
     std::fill(g_ram+0x1400000,g_ram+0x1403000,0x5a);
     st16(O+2,stage);st32(0xadea28,held);st32(O+7076,row);st32(O+7136,level);st32(0xa3acf4,0x3f800000);
     expected_actor=row==0?1:row==1?2:7;calls.clear();Cpu c{};c.budget=1000000;c.r[4].w[0]=CTX;c.r[5].w[0]=O;c.r[29].w[0]=SP;c.r[31].w[0]=0x13cd50;
     for(unsigned r=16;r<=19;++r)c.r[r].d[0]=0x1234567800000000ull+r;
     reyv_draw(c);assert(c.pc==0x13cd50&&c.r[29].w[0]==SP);
     for(unsigned r=16;r<=19;++r)assert(c.r[r].d[0]==0x1234567800000000ull+r);
     bool hidden=(stage==3||stage==5)&&(held&0x8000);
     assert(calls==(hidden?std::vector<unsigned>{0x134c34}:full));
     if(hidden)assert(ld32(0x1400000+544)==0x5a5a5a5a);
     else{assert(ld32(0x1400000+544)==54&&ld32(0x1400000+1072)==58);assert(ld16(0x1400000+248)==(level==10?0xffff:level));assert(ld16(0x1402000+56)==std::uint16_t(level-1));}
     ++cases;
    }
    std::cout<<"Reyvateil draw PASS: "<<cases<<" stage/held/row/level cases\n";
}

int main(int argc, char** argv) {
    assert(argc == 3);
    const std::string_view name = argv[1];
    if (name == "gallery_source") gallery_source(argv[2]);
    else if (name == "grathnode_source") grathnode_source();
    else if (name == "reyvateil_source") reyvateil_source(argv[2]);
    else if (name == "reyvateil_child_source") reyvateil_child_source(argv[2]);
    else if (name == "reyvateil_deeper_source") reyvateil_deeper_source();
    else if (name == "reyvateil_draw") reyvateil_draw();
    else throw std::runtime_error("unknown viewer");
}
