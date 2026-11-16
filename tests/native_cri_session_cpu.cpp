#include "native_cri_session.hpp"
#include "cri_adxi_descriptor.hpp" // generated privately, never a repository fixture
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

int main(int argc,char**argv) {
    assert(argc==2);
    std::ifstream file(argv[1],std::ios::binary);
    std::vector<uint8_t> image{std::istreambuf_iterator<char>(file),{}};
    assert(image.size()==0x16200);
    std::vector<uint8_t> ram(32u<<20);
    uint64_t clock=123456;
    using ps2::iop::native_cri::Session;
    auto session=std::make_shared<Session>(ram,[&]{return clock;});
    auto invalid=descriptor(image); invalid.bytes[0]^=1;
    try{session->start(std::move(invalid));assert(false);}catch(const std::invalid_argument&){}
    assert(!session->ready());
    invalid=descriptor(image); invalid.imports[0].ordinal^=1;
    try{session->start(std::move(invalid));assert(false);}catch(const std::invalid_argument&){}
    session->start(descriptor(image));
    assert(session->ready());
    const auto calls=session->native_calls();
    auto rpc=session->control_handler();
    for(unsigned i=0;i<16;++i)ram[0x100+i]=uint8_t(i*7+1);
    assert(rpc(0,0x100,16,0x200,16));
    assert(std::equal(ram.begin()+0x100,ram.begin()+0x110,ram.begin()+0x200));
    ++clock;
    assert(rpc(1,0x100,16,0x300,16));
    assert(std::equal(ram.begin()+0x100,ram.begin()+0x110,ram.begin()+0x300));
    assert(session->native_calls()>calls);
    try{rpc(2,0x100,16,0x400,16);assert(false);}catch(const std::invalid_argument&){}
    assert(session->ready());
    try{rpc(0,0x1ffffff,16,0x400,16);assert(false);}catch(const std::out_of_range&){}
    assert(session->ready());
    try{session->open_transport(0,0x2000,256);assert(false);}catch(const std::invalid_argument&){}
    try{session->open_transport(1,0x2000,256);assert(false);}catch(const std::invalid_argument&){}
    const auto transport=session->open_transport(15,0x1000,256);
    assert(transport.payload_bytes()==192 && session->transport_count()==1);
    try{session->open_transport(15,0x2000,256);assert(false);}catch(const std::invalid_argument&){}
    try{session->open_transport(14,0x1000,256);assert(false);}catch(const std::invalid_argument&){}
    try{session->open_transport(14,0x2001,256);assert(false);}catch(const std::invalid_argument&){}
    try{session->open_transport(14,0x2000,0);assert(false);}catch(const std::invalid_argument&){}
    auto other=std::make_shared<Session>(ram,[&]{return clock;});
    other->start(descriptor(image));
    const auto other_transport=other->open_transport(15,0x3000,256);
    assert(!other->close_transport(transport) && other->transport_count()==1);
    assert(!session->close_transport(other_transport) && session->transport_count()==1);
    assert(other->close_transport(other_transport));
    other.reset();
    assert(session->close_transport(transport));assert(!session->close_transport(transport));
    assert(session->transport_count()==0);
    const auto reopened=session->open_transport(15,0x1000,256);
    assert(session->transport_count()==1);
    session->reset();assert(!session->ready());
    assert(session->transport_count()==0 && !session->close_transport(reopened));
    try{rpc(0,0x100,16,0x200,16);assert(false);}catch(const std::runtime_error&){}
    session->start(descriptor(image));assert(session->ready());
    try{rpc(0,0x100,16,0x200,16);assert(false);}catch(const std::runtime_error&){}
    rpc=session->control_handler();
    assert(rpc(0,0x100,16,0x200,16));
    --clock;
    try{rpc(0,0x100,16,0x200,16);assert(false);}catch(const std::invalid_argument&){}
    assert(!session->ready());
    session.reset();
    try{rpc(0,0x100,16,0x200,16);assert(false);}catch(const std::runtime_error&){}
    std::cout<<"real CRI startup, SIF echo, owned transport open/close, bounds, reset/restart, lifetime PASS\n";
}
