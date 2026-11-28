#pragma once
// Read-only diagnostics for the authenticated sprite writer. The observation
// describes candidate packets; it never authorizes rendering or pointer input.
#include "at1_battle_pointer.hpp"
#include "at1_bounded_jsonl_sink.hpp"
#include "at1_source_ram_view.hpp"
#include "ps2/cpu.hpp"
#include <cstdio>
#include <cstdlib>
#include <span>
#include <sstream>
#include <string>

namespace ps2::at1_art_trace {
inline bool range(std::span<const std::uint8_t> r, std::uint64_t a, unsigned n) {
    return ::at1::source_ui::SourceRamView(r).range(a,n);
}
inline std::uint32_t u32(std::span<const std::uint8_t> r, std::uint32_t a) {
    return ::at1::source_ui::SourceRamView(r).u32(a);
}
inline unsigned u16(std::span<const std::uint8_t> r, std::uint32_t a) {
    return ::at1::source_ui::SourceRamView(r).u16(a);
}
// Match the retail writer's real memory domains, not just fixture RAM packets.
inline std::span<const std::uint8_t> packet_memory(std::span<const std::uint8_t> ram,
        std::span<const std::uint8_t> scratch, std::uint32_t p, unsigned n) {
    return ps2::at1_battle_pointer::sprite_packet_memory(ram,scratch,p,n);
}
inline void (*finish_sink)()=nullptr;
// Read-only PRE128728 diagnostic. Candidate packet != emission/pixel certificate.
// Its EE frame is NOT an acknowledged image ID or the render trace's frame.
inline std::string row(const Cpu &c, std::span<const std::uint8_t> ram,
                          std::uint64_t frame, std::uint64_t sequence, std::span<const std::uint8_t> scratch={}) {
    const auto sp=c.r[29].w[0], part=c.r[19].w[0], packet=c.r[12].w[0], writer=c.r[16].w[0];
    const auto encode=[](std::span<const std::uint8_t> bytes) {
        std::string text;text.reserve(bytes.size()*2);constexpr char digits[]="0123456789abcdef";
        for(const auto b:bytes){text+=digits[b>>4];text+=digits[b&15];}return text;
    };
    const auto hex=[&](std::uint64_t p,unsigned n) {
        return range(ram,p,n)?encode(ram.subspan(static_cast<std::size_t>(p),n)):std::string{};
    };
    const auto stack_word=[&](unsigned off) {return range(ram,std::uint64_t(sp)+off,4)?std::to_string(u32(ram,sp+off)):std::string("null");};
    const auto end=range(ram,writer,4)?u32(ram,writer):0;
    const std::uint64_t bytes=end>=packet?std::uint64_t(end)-packet:0;
    const auto packet_memory=(bytes==112||bytes==176)?::ps2::at1_art_trace::packet_memory(ram,scratch,packet,static_cast<unsigned>(bytes)):std::span<const std::uint8_t>{};
    const bool shape=packet>=0x100000&&!packet_memory.empty();
    const auto packet_word=[&](unsigned off) {const auto *b=packet_memory.data()+off;return std::uint32_t(b[0])|(std::uint32_t(b[1])<<8)|(std::uint32_t(b[2])<<16)|(std::uint32_t(b[3])<<24);};
    const bool projected=range(ram,std::uint64_t(sp)+128,64);
    bool copies=shape&&projected;
    const unsigned vertices=shape?(bytes==112?2:4):0;
    for(unsigned i=0;i<vertices&&copies;++i)
        copies=packet_word(64+32*i)==u32(ram,sp+128+16*i)&&packet_word(68+32*i)==u32(ram,sp+132+16*i);
    const bool part_ok=range(ram,part,28), bound=u32(ram,0x128728)==0x25ce0001;
    std::ostringstream out;
    out<<"{\"type\":\"sprite\",\"ee_frame\":"<<frame<<",\"sequence\":"<<sequence
       <<",\"pc\":"<<0x128728u<<",\"source_word_ok\":"<<(bound?"true":"false")<<",\"sp\":"<<sp
       <<",\"sprite\":"<<c.r[20].w[0]<<",\"part\":"<<part<<",\"ra\":"<<c.r[31].w[0]
       <<",\"saved_returns\":["<<stack_word(296)<<","<<stack_word(352)<<","<<stack_word(384)
       <<"],\"part_ordinal\":"<<stack_word(208)<<",\"part_count\":"<<stack_word(196)
       <<",\"projected_hex\":\""<<hex(std::uint64_t(sp)+128,64)<<"\",\"part_hex\":\""<<hex(part,28)
       <<"\",\"part_wh\":["<<(part_ok?std::to_string(u16(ram,part+12)):"null")<<","<<(part_ok?std::to_string(u16(ram,part+14)):"null")
       <<"],\"packet\":"<<packet<<",\"writer\":"<<writer<<",\"writer_end\":"<<end
       <<",\"projector_result\":"<<c.r[2].sw[0]<<",\"packet_status\":\""<<(!bound?"unsupported_source":!shape?"no_packet":copies?"candidate":"unsupported_packet")
       <<"\",\"projected_matches\":"<<(copies?"true":"false")<<",\"emission_certificate\":false,\"packet_bytes\":"<<(shape?bytes:0)
       <<",\"packet_hex\":\""<<(shape?encode(packet_memory):std::string{})<<"\"}";
    return out.str();
}
inline void write(const Cpu &c,std::span<const std::uint8_t> ram,std::uint64_t frame,std::span<const std::uint8_t> scratch={}) {
    static ::at1::diagnostics::BoundedJsonlSink trace(
        std::getenv("PS2_AT1_ART_TRACE"),std::getenv("PS2_AT1_ART_TRACE_FRAMES"),"art-trace",4096);
    finish_sink=[]{trace.close("session_end");};
    trace.write(frame,[](std::FILE *file,std::uint64_t first,std::uint64_t last,std::uint64_t limit){
        std::fprintf(file,"{\"type\":\"header\",\"format\":\"AT1_ART_TRACE01\",\"first\":%llu,\"last\":%llu,\"record_limit\":%llu,\"frame_domain\":\"EE clock, not presented image\"}\n",static_cast<unsigned long long>(first),static_cast<unsigned long long>(last),static_cast<unsigned long long>(limit));
    },[&](std::uint64_t sequence){return row(c,ram,frame,sequence,scratch);});
}
inline void finish() {if(finish_sink)finish_sink();}
} // namespace ps2::at1_art_trace
