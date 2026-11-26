#include "native_model_direct_fixture.hpp"
#include <numeric>
using namespace direct_fixture;

void decoding() {
    auto bytes=chunk(shape());
    auto decoded=direct::decode(bytes);
    check(decoded && decoded->corners.size()==6,"raw direct descriptor");
    auto a=direct::build(*decoded,camera(),identity(),guard(),0x40,7);
    check(a && a->vertices==draw().vertices,"decoded source position/color");
    for (auto at:{0u,36u,60u,76u,168u,172u}) {
        auto bad=bytes; bad[at]^=0x40;
        check(!direct::decode(bad),"malformed descriptor admitted");
    }
    auto s=shape(); s.corners[0].color=words(64,160,200,64);
    check(!direct::build(s,camera(),identity(),guard(),0x40,7),"translucent source admitted");
    s=shape(); s.corners[1].color=words(63,160,200,128);
    check(!direct::build(s,camera(),identity(),guard(),0x40,7),"varying source color admitted");
    s=shape(); s.corners[1].position=words(100,-100,1,1);
    check(!direct::build(s,camera(),identity(),guard(),0x40,7),"varying source Z admitted");
    s=shape(); s.corners[0].position=words(1e9f,-100,0,1);
    check(!direct::build(s,camera(),identity(),guard(),0x40,7),"source guardband flag admitted");
    auto c=camera(); c[3][3]=std::bit_cast<std::uint32_t>(-1.f);
    check(!direct::build(shape(),c,identity(),guard(),0x40,7),"negative source W admitted");
    c=camera(); c[3][2]=std::bit_cast<std::uint32_t>(70000.f);
    check(!direct::build(shape(),c,identity(),guard(),0x40,7),"source Z16 wrap admitted");
    for (auto mode:{1u,16u,32u,128u,256u})
        check(!direct::build(shape(),camera(),identity(),guard(),mode,7),"unsupported source primitive mode");
}

void captured_delivery() {
    using namespace ordered;
    const transport::Stamp stamp{4,9};
    for (unsigned control_case=0;control_case<9;++control_case) {
        auto authored=draw(); auto original=packets(authored);
        if (control_case==2) original[1].bytes[6*16]^=1; // XYZ, after ST/RGBA
        if (control_case==3) original[1].bytes[2*16]|=0x10; // texture mode
        if (control_case==4) original[1].bytes[6*16+13]|=0x80; // guardband ADC
        std::vector<Packet> replayed;
        std::vector<int> order;
        Marker begin;
        check(pending.try_publish(stamp,std::move(authored),[&](auto t) noexcept {
            begin={t,Kind::begin,control_case==5}; return true;
        })==transport::Publish::queued,"ordered pool publish");
        Capture capture;
        const auto replay=[&](const Packet &p) { replayed.push_back(p); order.push_back(2); };
        unsigned staged=0;
        const auto stage=[&](const direct::Draw &) { ++staged; order.push_back(1); return control_case!=1; };
        capture.marker(begin,stamp,true,stage,replay);
        for (auto &p:original) {
            if (!capture.packet(p.path,p.bytes.data(),unsigned(p.bytes.size()/16),unsigned(p.bytes.size()),replay)) replay(p);
        }
        const bool stale=control_case==6;
        const bool cancelled=control_case==7;
        capture.marker({begin.ticket,cancelled?Kind::cancel:Kind::end,0},stale?transport::Stamp{4,10}:stamp,
            control_case!=8,stage,replay);
        check(!capture.active() && replayed.size()==original.size(),"source interval retained");
        const bool accepted=control_case==0;
        check(staged==(control_case<=1),"unproved work reached renderer");
        if (accepted) {
            check(order.front()==1,"old kicks retired before native accepted");
            for (std::size_t i=0;i<6;++i) original[1].bytes[(6+i*3)*16+13]|=0x80;
        }
        for (unsigned i=0;i<original.size();++i)
            check(original[i].bytes==replayed[i].bytes,"fallback or state-only bytes changed");
    }
    // A foreign PATH3 packet cancels before that packet can overtake the
    // buffered Shape; an omitted end cannot retain bytes through a barrier.
    auto authored=draw(); Marker begin;
    check(pending.try_publish(stamp,std::move(authored),[&](auto t) noexcept { begin={t,Kind::begin,0}; return true; })==transport::Publish::queued,"foreign fixture");
    Capture capture;
    unsigned replayed=0;
    auto replay=[&](const Packet &) { ++replayed; };
    capture.marker(begin,stamp,true,[](const auto &) { return true; },replay);
    auto opening=control(0);
    check(capture.packet(2,opening.bytes.data(),2,32,replay),"opening capture");
    check(!capture.packet(3,opening.bytes.data(),2,32,replay) && replayed==1 && !capture.active(),"foreign packet overtook Shape");
}

void dmac_binding() {
    using namespace ordered;
    std::vector<std::uint8_t> ram(32u<<20);
    const Tag outer{0x1000,{0x50000000,0x1100,0,0}};
    const Tag first{0x1100,{0x30000001,0x2000,0,0}}, last{0x1110,{0x60000000,0,0,0}};
    std::memcpy(ram.data()+first.address,first.words.data(),16);
    std::memcpy(ram.data()+last.address,last.words.data(),16);
    for (unsigned negative=0;negative<8;++negative) {
        auto chain=std::make_unique<Snapshot>();
        check(chain->capture(ram,0x1100),"closed Shape snapshot");
        Sender sender;
        check(sender.bind(outer,std::move(chain),draw(),{4,9},17),"source CALL binding");
        if (negative==1) sender.forget(17);
        std::vector<Marker> markers;
        auto post=[&](Marker m) noexcept { markers.push_back(m); return true; };
        const auto emit=[&](std::optional<Marker> m) { if (m) markers.push_back(*m); };
        Tag actual=outer;
        if (negative==2) actual.words[1]+=16;
        emit(sender.tag(actual,negative==3?0x105:0x145,negative==4,{4,negative==5?10u:9u},post));
        check(!sender.after_tag(),"outer CALL ended before inner chain");
        emit(sender.tag(first,0x155,false,{4,9},post));
        auto payload=std::span(ram).subspan(0x2000,16);
        if (negative==6) payload[0]^=1;
        emit(sender.payload(0x2000,payload));
        if (negative==6) payload[0]^=1;
        emit(sender.after_tag());
        if (negative==7) emit(sender.reset());
        emit(sender.tag(last,0x155,false,{4,9},post));
        emit(sender.after_tag());
        if (negative>=1 && negative<=5) check(markers.empty(),"unowned DMA acquired source job");
        else {
            check(markers.size()==2 && markers[0].kind==Kind::begin &&
                markers[1].kind==(negative?Kind::cancel:Kind::end),"CALL completion/cancellation mismatch");
            discard(markers[0].ticket);
        }
        check(!sender.active(),"finished CALL remained active");
    }
}

int main() {
    try { decoding(); captured_delivery(); dmac_binding(); }
    catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
    std::cout<<"native direct model: decode, source quantization, ordered CALL, atomic fallback and state-only retirement OK\n";
}
