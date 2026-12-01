#pragma once
// Read-only inspection of accepted native sprite values and their source part.
#include "at1_bounded_jsonl_sink.hpp"
#include "at1_screen_source.hpp"
#include "at1_source_ram_view.hpp"
#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <sstream>
#include <string>

namespace ps2::at1_art_trace {
inline void (*finish_sink)()=nullptr;
inline std::string row(const Cpu &c,const screen_source::Draw &draw,
                       std::span<const std::uint8_t> ram,std::uint64_t frame,std::uint64_t sequence) {
    const ::at1::source_ui::SourceRamView source(ram);
    const auto sp=c.r[29].w[0],part=c.r[19].w[0];
    const auto stack_word=[&](unsigned offset) {
        return source.range(std::uint64_t(sp)+offset,4)?std::to_string(source.u32(sp+offset)):std::string("null");
    };
    std::ostringstream out;
    out<<"{\"type\":\"sprite\",\"source_frame\":"<<frame<<",\"sequence\":"<<sequence
       <<",\"stack\":"<<sp<<",\"sprite\":"<<c.r[20].w[0]<<",\"part\":"<<part
       <<",\"part_ordinal\":"<<stack_word(208)<<",\"part_count\":"<<stack_word(196)
       <<",\"part_wh\":["<<(source.range(part,28)?std::to_string(source.u16(part+12)):"null")
       <<","<<(source.range(part,28)?std::to_string(source.u16(part+14)):"null")
       <<"],\"topology\":"<<unsigned(draw.topology)<<",\"context\":"<<draw.context
       <<",\"textured\":"<<(draw.textured?"true":"false")<<",\"fixed_uv\":"<<(draw.fixed_uv?"true":"false")
       <<",\"material_only\":"<<(draw.material_only?"true":"false")
       <<",\"image\":["<<draw.texture.image.object<<","<<draw.texture.image.part<<","<<draw.texture.image.bank
       <<"],\"surface\":"<<draw.texture.surface<<",\"vertices\":[";
    for(unsigned i=0;i<draw.count && i<draw.vertices.size();++i) {
        const auto &v=draw.vertices[i];
        out<<(i?",":"")<<"{\"xyz\":["<<v.x<<","<<v.y<<","<<v.z<<"],\"uv\":["<<v.u<<","<<v.v
           <<"],\"rgba\":"<<v.rgba<<",\"stq_bits\":["<<std::bit_cast<unsigned>(v.s)<<","<<std::bit_cast<unsigned>(v.t)
           <<","<<std::bit_cast<unsigned>(v.q)<<"],\"fog\":"<<unsigned(v.fog)<<"}";
    }
    out<<"]}";return out.str();
}
inline void write(const Cpu &c,const screen_source::Draw &draw,std::uint64_t frame) {
    static ::at1::diagnostics::BoundedJsonlSink trace(
        std::getenv("PS2_AT1_ART_TRACE"),std::getenv("PS2_AT1_ART_TRACE_FRAMES"),"art-trace",4096);
    finish_sink=[]{trace.close("session_end");};
    trace.write(frame,[](std::FILE *file,std::uint64_t first,std::uint64_t last,std::uint64_t limit){
        std::fprintf(file,"{\"type\":\"header\",\"format\":\"AT1_ART_TRACE02\",\"first\":%llu,\"last\":%llu,\"record_limit\":%llu,\"frame_domain\":\"source frame\"}\n",static_cast<unsigned long long>(first),static_cast<unsigned long long>(last),static_cast<unsigned long long>(limit));
    },[&](std::uint64_t sequence){return row(c,draw,{PS2_RAM,kRamSize},frame,sequence);});
}
inline void finish() {if(finish_sink)finish_sink();}
} // namespace ps2::at1_art_trace
