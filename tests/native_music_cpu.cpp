#include "native_adx.hpp"
#include "at1_native_music.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <vector>
namespace ps2 { bool g_watch_on=false; alignas(16) std::uint8_t g_ram[kRamSize]{}; std::uint8_t g_spr[kScratchpadSize]{}; }
using namespace ps2::iop::native_adx;
void require(bool b, const char *s) { if (!b) throw std::runtime_error(s); }
Source source(std::vector<std::uint8_t> &v) {
    return {v.size(), [&v](std::uint64_t off, std::span<std::uint8_t> dst) {
        if (off > v.size() || dst.size() > v.size()-off) return false;
        std::copy_n(v.data()+off, dst.size(), dst.data()); return true;
    }};
}
std::vector<std::int16_t> decode(Decoder &d, std::size_t frames, std::size_t chunk) {
    std::vector<std::int16_t> v(frames*2); std::size_t n = 0;
    while (n < frames) {
        auto count = d.render(std::span(v).subspan(n*2, std::min(chunk, frames-n)*2));
        if (!count) break;
        n += count;
    }
    v.resize(n*2); return v;
}
void tracer() {
    using namespace ps2::at1_native_music;
    ps2::Cpu c{}; c.budget = -17; c.pc = 0x123456;
    for (unsigned r=0;r<32;++r) c.r[r].w[0] = r*0x1234567u;
    c.r[4].w[0] = 0xfffffffc; // must NOT call ld/MMIO/wrap
    const auto before = c;
    auto ram = std::vector<std::uint8_t>(ps2::g_ram, ps2::g_ram+ps2::kRamSize);
    require(!configure_trace("wrong ELF"), "trace binding must refuse");
    observe(c,0x3AA378); require(trace_events().empty(), "disabled trace");
    require(configure_trace(retail_sha256), "trace binding");
    observe(c,0x3AA378); require(trace_events().size()==1 && !trace_events()[0].argument_handle.valid, "bad pointer");
    observe(c,0xdeadbeef); require(trace_stats().observed==1, "unknown PC");
    for (std::size_t i=0;i<trace_capacity+7;++i) observe(c,0x1482D0);
    require(trace_stats().retained==trace_capacity && trace_stats().dropped==8, "bounded trace loss");
    disable_trace(); observe(c,0x1482D0);
    require(!std::memcmp(&before,&c,sizeof c), "tracer CPU mutation");
    require(!std::memcmp(ram.data(),ps2::g_ram,ram.size()), "tracer RAM mutation");
    require(configure_trace(retail_sha256), "reset trace");
    const std::uint32_t ptr=0x120000, h=0x20000, x=12345, y=48000;
    std::memcpy(ps2::g_ram+0xC40720,&h,4); std::memcpy(ps2::g_ram+ptr,&x,4); std::memcpy(ps2::g_ram+ptr+4,&y,4);
    c.r[16].w[0]=h; c.r[17].w[0]=ptr; c.r[18].w[0]=ptr+4;
    observe(c,0x3A7E0C);
    const auto &e=trace_events()[0];
    require(e.game_handles[0].address==h && e.argument_handle.address==h && e.time_outputs[0]==x && e.time_outputs[1]==y && e.time_output_valid[0] && e.time_output_valid[1], "source handle/time outputs");
    disable_trace();
}
int main(int argc,char **argv) try {
    require(argc==3,"input ADX, output s16le PCM");
    std::ifstream input(argv[1],std::ios::binary);
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(input)),{});
    require(bytes.size()<=8u<<20,"fixture bound");
    Decoder d; require(d.open(source(bytes)),d.error());
    const auto h=d.header(); require(h.has_loop,"actual loop fixture");
    auto pcm=decode(d,h.samples,1024);
    require(pcm.size()==std::size_t(h.samples)*2 && d.status()==Status::completed,"authored EOF");
    require(d.rendered_frames()==h.samples,"sample clock");
    d.reset(); auto blocked=decode(d,h.samples,31); require(blocked==pcm,"block partition");
    d.reset(); d.set_looping(true);
    const std::size_t frames=h.loop_end+2*std::size_t(h.loop_end-h.loop_start)+37;
    auto looped=decode(d,frames,507); require(looped.size()==frames*2,"loop frame count");
    for (std::size_t i=0;i<frames;++i) {
        const auto j=i<h.loop_end ? i : h.loop_start+(i-h.loop_end)%(h.loop_end-h.loop_start);
        require(looped[i*2]==pcm[j*2] && looped[i*2+1]==pcm[j*2+1],"loop predictor/preroll");
    }
    require(d.loop_count()==3 && d.rendered_frames()==frames,"loop counters");
    const auto pos=d.position(); d.pause(true);
    std::array<std::int16_t,64> sentinel{}; sentinel.fill(1234);
    require(d.render(sentinel)==0 && d.position()==pos && sentinel[0]==1234,"pause no clock/output");
    d.pause(false); d.set_looping(false); auto tail=decode(d,h.samples-pos,33);
    require(std::equal(tail.begin(),tail.end(),pcm.begin()+pos*2) && d.status()==Status::completed,"loop disable tail");
    d.reset(); d.stop(); require(d.render(sentinel)==0 && d.position()==0,"stop");
    d.reset(); std::array<std::int16_t,3> odd{7,8,9}; require(d.render(odd)==0 && odd[0]==7 && d.position()==0,"odd output refusal");
    // Controls on deliberately modified copies: unaligned loop points, header
    // predictor histories and clipping. Never confuse these with original data.
    auto modified=bytes;
    auto put32=[&](unsigned at,std::uint32_t v){ for(unsigned j=0;j<4;++j) modified[at+j]=std::uint8_t(v>>(24-j*8)); };
    put32(40,h.loop_start+7); put32(48,h.loop_end-3);
    Decoder unaligned; require(unaligned.open(source(modified)),unaligned.error()); unaligned.set_looping(true);
    auto u=decode(unaligned,h.loop_end+77,1);
    for (std::size_t i=0;i<u.size()/2;++i) {
        const auto end=h.loop_end-3, start=h.loop_start+7;
        const auto j=i<end ? i : start+(i-end)%(end-start);
        require(u[i*2]==pcm[j*2] && u[i*2+1]==pcm[j*2+1],"unaligned cached loop state");
    }
    modified=bytes; modified[24]=modified[26]=0x75; modified[25]=modified[27]=0x30;
    require(unaligned.open(source(modified)),"initial history header");
    auto hist=decode(unaligned,32,32); require(hist!=std::vector<std::int16_t>(pcm.begin(),pcm.begin()+64),"initial histories honored");
    modified=bytes; modified[h.data_offset]=0x7f; modified[h.data_offset+1]=0xff;
    std::fill(modified.begin()+h.data_offset+2,modified.begin()+h.data_offset+18,0x77);
    require(unaligned.open(source(modified)),"scale control");
    auto clipped=decode(unaligned,32,32); require(clipped[0]==32767,"saturated positive block");
    auto corrupt=bytes; corrupt[19]=8; require(!d.open(source(corrupt)),"encrypted refusal");
    corrupt=bytes; corrupt.resize(80); require(!d.open(source(corrupt)),"truncated refusal");
    require(d.open(source(bytes)),"reopen after fail");
    Source failing=source(bytes); auto good=failing.read;
    failing.read=[&](std::uint64_t off,std::span<std::uint8_t> dst){ return off<h.data_offset && good(off,dst); };
    require(d.open(failing),"header-only reader"); require(d.render(sentinel)==0 && d.status()==Status::error,"read failure");
    require(d.open(source(bytes)),"reopen");
    tracer();
    std::ofstream trace(std::string(argv[2])+".trace.json"); ps2::at1_native_music::write_trace_json(trace); require(bool(trace),"trace JSON output");
    std::ofstream out(argv[2],std::ios::binary); out.write(reinterpret_cast<char *>(pcm.data()),pcm.size()*2); require(bool(out),"PCM output");
    std::cout<<"{\"status\":\"passed\",\"frames\":"<<h.samples<<",\"loop_start\":"<<h.loop_start<<",\"loop_end\":"<<h.loop_end<<",\"loop_test_frames\":"<<frames<<",\"coef\":["<<d.coefficients()[0]<<","<<d.coefficients()[1]<<"],\"trace_capacity\":"<<ps2::at1_native_music::trace_capacity<<"}\n";
    return 0;
} catch(const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }

