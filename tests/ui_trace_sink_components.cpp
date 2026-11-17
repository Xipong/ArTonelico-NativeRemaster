#include "at1_bounded_jsonl_sink.hpp"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <vector>
using Cpu=int;
static unsigned row_calls;
static bool fail_write;
extern "C" std::size_t __real_fwrite(const void*,std::size_t,std::size_t,std::FILE*);
extern "C" std::size_t __wrap_fwrite(const void *p,std::size_t a,std::size_t b,std::FILE*f){
    if(fail_write)return 0;
    return __real_fwrite(p,a,b,f);
}
static std::string art_trace_row(const Cpu&,std::span<const std::uint8_t>,std::uint64_t now,std::uint64_t sequence,std::span<const std::uint8_t>){
    ++row_calls;return "{\"frame\":"+std::to_string(now)+",\"sequence\":"+std::to_string(sequence)+"}";
}
namespace legacy {
#include "ui_trace_sink_legacy.inc"
}
static void header(std::FILE *f,std::uint64_t first,std::uint64_t last,std::uint64_t limit){
    std::fprintf(f,"{\"type\":\"header\",\"format\":\"AT1_ART_TRACE01\",\"first\":%llu,\"last\":%llu,\"record_limit\":%llu,\"frame_domain\":\"EE clock, not presented image\"}\n",static_cast<unsigned long long>(first),static_cast<unsigned long long>(last),static_cast<unsigned long long>(limit));
}
static std::string contents(const std::filesystem::path &p){std::ifstream f(p);return {std::istreambuf_iterator<char>(f),{}};}
int main(int argc,char**argv){
    assert(argc==2);std::filesystem::path root=argv[1];std::filesystem::create_directories(root);
    unsigned cases=0;
    auto check=[&](const char*interval,std::vector<std::uint64_t> frames,bool existing=false,bool early_close=false,bool fail=false){
        const auto a=root/(std::to_string(cases)+"-old.jsonl"),b=root/(std::to_string(cases)+"-new.jsonl");
        if(existing){std::ofstream(a)<<"do not replace";std::ofstream(b)<<"do not replace";}
        if(interval)setenv("PS2_AT1_ART_TRACE_FRAMES",interval,1);else unsetenv("PS2_AT1_ART_TRACE_FRAMES");
        setenv("PS2_AT1_ART_TRACE",a.c_str(),1);row_calls=0;fail_write=fail;
        {legacy::Writer writer;for(auto n:frames)writer.write(0,{},n,{});if(early_close){writer.close("session_end");writer.write(0,{},9,{});writer.close("session_end");}}
        const auto old_calls=row_calls;row_calls=0;
        {at1::diagnostics::BoundedJsonlSink writer(b.c_str(),interval,"art-trace",4096);for(auto n:frames)writer.write(n,header,[&](auto sequence){return art_trace_row(0,{},n,sequence,{});});if(early_close){writer.close("session_end");writer.write(9,header,[&](auto sequence){return art_trace_row(0,{},9,sequence,{});});writer.close("session_end");}}
        fail_write=false;assert(old_calls==row_calls);assert(std::filesystem::exists(a)==std::filesystem::exists(b));assert(contents(a)==contents(b));++cases;
    };
    for(auto interval:{"","0","0:",":1","1:0","-1:2","+1:2"," 1:2","1:2 ","1:2:3","18446744073709551616:9","0:18446744073709551616"})check(interval,{0,1,2,3});
    check(nullptr,{0,1,2});check("0:0",{0,0,1});check("2:4",{0,1,2,3,4,5,2});check("2:4",{0,1});
    check("2:4",{2,3},true);check("2:4",{2,3},false,true);check("2:4",{2,3},false,false,true);
    check("0:18446744073709551615",{0,UINT64_MAX});
    check("0:0",std::vector<std::uint64_t>(4098,0));
    check("0:0",{},false,true);
    for(const char*path:{static_cast<const char*>(nullptr),""}){
        if(path)setenv("PS2_AT1_ART_TRACE",path,1);else unsetenv("PS2_AT1_ART_TRACE");
        row_calls=0;{legacy::Writer w;w.write(0,{},0,{});}assert(!row_calls);
        {at1::diagnostics::BoundedJsonlSink w(path,"0:0","art-trace",4096);w.write(0,header,[&](auto seq){return art_trace_row(0,{},0,seq,{});});}assert(!row_calls);++cases;
    }
    std::cout<<"bounded trace equivalence PASS: "<<cases<<" cases, exact bytes and lazy callback counts\n";
}
