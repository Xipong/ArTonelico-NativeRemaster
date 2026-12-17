#include "fixtures/ee_slice.hpp"
#include "at1_field_offer.hpp"
#include <array>

void original_build(Cpu &, unsigned, unsigned);
void original_append(Cpu &, unsigned, unsigned);
constexpr unsigned owner=0x1000000, stack=0x1800000, ret=0x1f0010;
constexpr unsigned names=0xa3ec90;
static unsigned rows;
struct BadRowCount {};
void unit_00B5(Cpu &c,unsigned e,unsigned) {
    check(e==254,"unexpected string routine");
    unsigned n=0; while(ld8(c.r[4].w[0]+n)) ++n;
    set32(c.r[2],n); c.pc=c.r[31].w[0];
}
void unit_0079(Cpu &c,unsigned e,unsigned d) {
    check(e==100,"unexpected appender"); original_append(c,0,d);
}
void unit_006F(Cpu &c,unsigned e,unsigned) {
    if(e==270) {
        rows=c.r[6].w[0];
        // Stop the negative control before it enters the unrelated widget
        // renderer. The production renderer gets no such guard.
        if(rows>5) throw BadRowCount{};
        check(c.r[4].w[0]==owner+1036 && c.r[7].w[0]==4 &&
              c.r[8].w[0]==owner+2116,"source list/row stride");
        st32(owner+1052,c.r[7].w[0]);
    } else check(e==273,"unexpected widget consumer");
    c.pc=c.r[31].w[0];
}
static bool build(unsigned stale,bool fix) {
    st16(owner+2286,stale);
    Cpu c{}; c.budget=100000; set32(c.r[4],owner);
    set32(c.r[29],stack); set32(c.r[31],ret);
    if(fix) at1_field_offer::begin_choices(c.r[4].w[0]);
    try { original_build(c,0,0); }
    catch(BadRowCount&) {return false;}
    check(c.pc==ret && c.r[29].w[0]==stack,"return boundary");
    return true;
}
int main(int argc,char **argv) {
    try {
        check(argc==2,"private retail ELF required");
        ee_fixture::load_retail_payload(argv[1],g_ram);
        check(ld32(names)&&ld32(names+4)&&ld32(names+8)&&!ld32(names+12),"retail choice sentinel");
        // On this path the stack held 0x4480; a repeated build can also see 3.
        check(!build(0x4480,false)&&rows==0x4483,"reproduce corrupt live count");
        // With a stale three, the third append aliases the count itself, leaving
        // a deceptively valid count but never initializing the first action IDs.
        std::memset(g_ram+owner+2276,0xa5,10);
        check(build(3,false)&&rows==3 && ld16(owner+2276)==0xa5a5,
              "reproduce stale action IDs on rebuilding");
        std::array<unsigned char,2300> clean{};
        std::memset(g_ram+owner,0xa5,clean.size());
        check(build(0,false)&&rows==3,"clean retail baseline");
        std::copy_n(g_ram+owner,clean.size(),clean.begin());
        for(unsigned stale: {0u,3u,0x4480u,0x8000u,0xffffu}) {
            std::memset(g_ram+owner,0xa5,clean.size());
            check(build(stale,true),"choice build");
            check(rows==3 && ld16(owner+2286)==3,"exact source count");
            for(unsigned i=0;i<rows;++i) {
                check(ld16(owner+2276+i*2)==i,"choice action ID");
                check(ld32(owner+2116+i*32+4)==ld32(names+i*4),"visible source label");
            }
            check(std::equal(clean.begin(),clean.end(),g_ram+owner),
                  "rebuilt owner differs from clean original");
        }
        // Opening an empty source list after a successful opening should expose zero rows.
        st32(names,0);
        check(build(3,true)&&rows==0 && ld16(owner+2286)==0,"empty source after reuse");
    } catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
