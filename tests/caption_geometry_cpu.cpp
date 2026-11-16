#include "at1_caption_geometry.hpp"
#include <cassert>
#include <cstdio>
#include <iostream>
#include <string>
using namespace at1::caption_geometry;
int main(){
    auto *f=std::tmpfile();assert(f);Trace trace;
    Record r{Source::battle_name,Result::packet_mismatch,0x4a2da8,0x49d970,0,64,18,
        1600,320,2624,608,2480,320,3248,608,1600,320};
    assert(trace.write(f,r));
    // Moving this same caption must not consume the bounded capture budget.
    for(int i=0;i<1000;++i){r.actual_x0++;assert(!trace.write(f,r));}
    r.result=Result::prepared;assert(trace.write(f,r));
    for(unsigned i=2;i<Trace::capacity;++i){r.sprite=i;assert(trace.write(f,r));}
    r.sprite=0xdead;assert(!trace.write(f,r));assert(trace.count==128);
    std::rewind(f);std::string text;char b[1024];while(auto n=std::fread(b,1,sizeof b,f))text.append(b,n);
    assert(text.find("source=battle-name result=packet-mismatch")!=std::string::npos);
    assert(text.find("expected16=1600,320,2624,608 actual16=2480,320,3248,608")!=std::string::npos);
    assert(text.find("scale=0.750000,1.000000")!=std::string::npos);
    unsigned lines=0;for(char c:text)lines+=c=='\n';assert(lines==128);std::fclose(f);
    Trace empty;assert(!empty.write(nullptr,r)&&empty.count==0);
    std::cout<<"PASS caption trace provenance, transform ratio, animation dedup, bounded output\n";
}
