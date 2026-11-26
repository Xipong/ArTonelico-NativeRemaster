#pragma once
#include "at1_native_model_direct.hpp"
#include "native_model_ordered.hpp"
#include <iostream>
#include <stdexcept>

namespace direct_fixture {
namespace direct=ps2::at1_native_model_direct;
namespace ordered=ps2::gs::native_model_ordered;
using Words=direct::Words;
using Matrix=direct::Matrix;
inline void check(bool condition,const char *message) {
    if (!condition) throw std::runtime_error(message);
}
inline Words words(float x,float y,float z,float w) {
    return std::bit_cast<Words>(std::array<float,4>{x,y,z,w});
}
inline Matrix identity() { return {words(1,0,0,0),words(0,1,0,0),words(0,0,1,0),words(0,0,0,1)}; }
inline Matrix camera() { auto m=identity(); m[3]=words(2048,2048,30000,1); return m; }
inline Words guard() { return words(1,1,1000,1000); }
inline direct::Shape shape() {
    direct::Shape out;
    for (auto [x,y]:std::array<std::array<float,2>,6>{{{-100,-100},{100,-100},{-100,100},
                {100,-100},{100,100},{-100,100}}})
        out.corners.push_back({words(x,y,0,1),words(64,160,200,128)});
    return out;
}
inline std::vector<std::uint8_t> chunk(const direct::Shape &s) {
    const std::size_t count=s.corners.size(), descriptor=160;
    std::vector<std::uint8_t> bytes(descriptor+16+count*64);
    const std::array<std::uint32_t,24> header{
        0x30101,0x1000001,0,std::uint32_t(bytes.size()/16),0,0,0,1,0,
        std::uint32_t((bytes.size()-48)/4),0,1,0,1,0,0,0,0,0,4,0,0,0,0};
    std::memcpy(bytes.data(),header.data(),sizeof header);
    const Words description{0,std::uint32_t(count*16),0x8000180b,std::uint32_t(count)};
    std::memcpy(bytes.data()+descriptor,description.data(),16);
    for (std::size_t i=0;i<count;++i) {
        std::memcpy(bytes.data()+descriptor+16+16*i,s.corners[i].position.data(),16);
        std::memcpy(bytes.data()+descriptor+16+16*(3*count+i),s.corners[i].color.data(),16);
    }
    return bytes;
}
inline direct::Draw draw() {
    auto result=direct::build(shape(),camera(),identity(),guard(),0x40,9);
    check(bool(result),"direct source fixture refused"); return std::move(*result);
}
inline void qword(std::vector<std::uint8_t> &bytes,Words words) {
    const auto at=bytes.size(); bytes.resize(at+16); std::memcpy(bytes.data()+at,words.data(),16);
}
inline ordered::Packet control(unsigned value) {
    ordered::Packet packet{2,{}};
    qword(packet.bytes,{0x8001,0x10000000,14,0}); qword(packet.bytes,{value,0,0x1a,0});
    return packet;
}
inline std::vector<ordered::Packet> packets(const direct::Draw &draw) {
    ordered::Packet mesh{1,{}};
    qword(mesh.bytes,{1,0x20000000,0xee,0}); qword(mesh.bytes,{3,0,0,0});
    qword(mesh.bytes,{draw.mode|8,0,0x1b,0});
    qword(mesh.bytes,{std::uint32_t(draw.vertices.size())|0x8000,0x30000000,0x412,0});
    for (const auto &v:draw.vertices) {
        qword(mesh.bytes,words(0,0,1,0));
        qword(mesh.bytes,{v.rgba[0],v.rgba[1],v.rgba[2],v.rgba[3]});
        qword(mesh.bytes,{v.x16,v.y16,v.z*16,0x7fff});
    }
    return {control(0),std::move(mesh),control(1)};
}
} // namespace direct_fixture
