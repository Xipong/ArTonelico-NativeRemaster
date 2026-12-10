#pragma once
#include "at1_source_witness.hpp"

#include "at1_texture_manager.hpp"

namespace ps2::texture_construction_source {
inline void authenticate() {
    if (!source_witness::matches<source_witness::Proof::texture_construction>())
        throw std::runtime_error("Native texture constructor source changed");
}
inline unsigned descriptor(unsigned address) {
    address=ram_address::offset(address);
    if((address&15u) || !at1_texture_manager::span(address,at1_texture_manager::stride))
        throw std::runtime_error("Invalid source texture constructor descriptor");
    // +82 is committed by the enclosing TIM loader only after these calls.
    // The aligned source descriptor itself owns the image under construction.
    return address;
}
inline void begin(unsigned address,unsigned part) {
    authenticate();
    address=descriptor(address);
    at1_tim2_transfer::invalidate(at1_texture_manager::image_source(address).object,part);
}
inline bool begin_conversion(unsigned address) {
    authenticate();
    address=descriptor(address);
    const auto object=at1_texture_manager::image_source(address).object;
    // The requested bank may already have changed. Conversion replaces the
    // image that was actually published by the preceding source owner.
    const bool active=at1_tim2_transfer::published({object,1,ld16(address+306)});
    at1_tim2_transfer::invalidate(object,1);
    return active;
}
inline std::uint64_t sampler_policy(unsigned address) {
    authenticate();
    address=descriptor(address);
    const auto format=unsigned(ld16(address+8)),palette=unsigned(ld16(address+10));
    const auto width=unsigned(ld16(address+18)),height=unsigned(ld16(address+20));
    if(format>63 || palette>15 || width>15 || height>15)
        throw std::runtime_error("Invalid source constructor sampling policy");
    return (std::uint64_t(format)<<20)|(std::uint64_t(width)<<26)|
        (std::uint64_t(height)<<30)|(1ull<<34)|(std::uint64_t(palette)<<51);
}
inline void publish(Cpu &c,const at1_tim2_transfer::RamUpload &value) {
    authenticate();
    if(!value.publish(c,0))
        throw std::runtime_error("Source texture constructor publication failed");
}
inline void image(Cpu &c,unsigned address) {
    address=descriptor(address);
    publish(c,at1_texture_manager::image_payload(address,false,0));
}
inline void palette(Cpu &c,unsigned address,unsigned colors,unsigned banks) {
    address=descriptor(address);
    const auto format=unsigned(ld16(address+10));
    const auto bits=at1_tim2_transfer::transfer_bits(format);
    const auto available=unsigned(ld16(address+16));
    if((colors!=16 && colors!=256) || !banks || banks>available ||
       (format!=0 && format!=1 && format!=2 && format!=0x0a))
        throw std::runtime_error("Invalid source constructor palette");
    const auto pixels=ram_address::offset(ld32(address+100));
    const auto bytes=std::size_t(colors)*bits/8;
    if(!at1_texture_manager::span(pixels,std::uint64_t(bytes)*banks))
        throw std::runtime_error("Source constructor palette exceeds RAM");
    // The CT16 eager author uploads every converted bank. The borrowed
    // CT32/CT24 author uploads bank zero; later selection owns each new bank.
    // Use source color count here: its image policy is committed afterwards.
    for(unsigned bank=0;bank<banks;++bank) {
        const at1_tim2_transfer::RamUpload value{{{address,1,bank},colors==256?16u:8u,
            colors==256?16u:2u,format,{}},pixels+unsigned(bank*bytes),bytes};
        publish(c,value);
    }
}
inline void converted_palette(Cpu &c,unsigned address,unsigned source_colors) {
    address=descriptor(address);
    const auto indexed=ld16(address+8);
    const bool eight=indexed==0x13 || indexed==0x1b;
    const bool four=indexed==0x14 || indexed==0x24 || indexed==0x2c;
    const auto colors=eight?256u:16u,banks=unsigned(ld16(address+16));
    if((!eight && !four) || ld16(address+10)!=0 ||
       std::uint64_t(colors)*banks>source_colors)
        throw std::runtime_error("Invalid converted source palette ownership");
    palette(c,address,colors,banks);
}
inline unsigned conversion_target(unsigned colors,unsigned converted,unsigned plain) {
    return colors==256?converted:plain;
}
inline void configure_sampler(unsigned address) {st64(address+32,sampler_policy(address));}
inline void constructed_image(Cpu &c) {
    st32(c.r[16].w[0]+96,c.r[20].w[0]);image(c,c.r[16].w[0]);
}
inline void begin_palette_conversion(Cpu &c) {
    c.r[21].d[0]=c.r[2].d[0];c.r[23].d[0]=begin_conversion(c.r[17].w[0]);
}
inline void grow_palette(unsigned address) {
    st16(address+28,std::uint16_t(ld16(address+28)*2u));
}
inline void adopt_converted_palette(Cpu &c) {
    c.r[21].d[0]=c.r[2].d[0];st32(c.r[17].w[0]+100,c.r[21].w[0]);
}
inline void finish_palette_conversion(Cpu &c) {
    if(c.r[23].w[0])converted_palette(c,c.r[17].w[0],c.r[18].w[0]);
}
} // namespace ps2::texture_construction_source
