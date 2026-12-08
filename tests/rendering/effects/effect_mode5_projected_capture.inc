// Test-only reader of the pinned direct HSE writer's finished packets.
void unit_000A(Cpu &,unsigned,unsigned);
void unit_0090(Cpu &c,unsigned entry,unsigned) {
    assert(entry==165);
    for (unsigned col=0;col<4;++col) for (unsigned row=0;row<4;++row)
        st32(c.r[4].w[0]+16*col+4*row,col==row ? fp::kOne : 0);
    c.pc=c.r[31].w[0];
}
struct ProjectedHsePacket {
    std::uint32_t address;
    unsigned corners;
    std::uint16_t image;
    std::uint8_t blend;
};
static std::vector<ProjectedHsePacket> projected_hse_packets;
void capture_projected_hse(const Cpu &c,unsigned corners) {
    assert(ps2::at1_effect_graph_cut::hse_alternative(c,true));
    projected_hse_packets.push_back({c.r[13].w[0],corners,static_cast<std::uint16_t>(c.r[18].w[0]),
        ld8(c.r[20].w[0]+131)});
}
void collect_projected_hse() {
    namespace ref=ps2::at1_effect_author;
    namespace model=::at1::effect_author;
    ref::detail::record([](ref::detail::Capture &capture) {
        for (const auto &packet:projected_hse_packets) {
            const auto address=packet.address;
            const auto tint=[&](unsigned channel) {return static_cast<std::uint8_t>(ld32(address+32+4*channel));};
            const auto material=::at1::effect_recipe::SourceMaterial{{tint(0),tint(1),tint(2),tint(3)},packet.blend,0}.resolve();
            assert(material);
            if (std::ranges::find(capture.group.images,packet.image,&model::Image::ordinal)==capture.group.images.end()) {
                auto image=capture.feed.image(capture.feed.context,packet.image);
                assert(image);
                capture.group.images.push_back({packet.image,std::move(image)});
            }
            model::ImageQuad draw{0,packet.image,{},*material,capture.scissor};
            for (unsigned i=0;i<4;++i) {
                const unsigned x=packet.corners==2 ? i&1u : i;
                const unsigned y=packet.corners==2 ? i>>1u : i;
                const unsigned z=packet.corners==2 ? 1u : i;
                const auto u=ld32(address+48+32*x),v=ld32(address+52+32*y);
                draw.vertices[i]={static_cast<int>(ld32(address+64+32*x)),static_cast<int>(ld32(address+68+32*y)),
                    static_cast<int>(ld32(address+72+32*z)),
                    static_cast<int>(u)-(ld32(address+48)>4096 ? 4096 : 0),
                    static_cast<int>(v)-(ld32(address+52)>4096 ? 4096 : 0)};
            }
            capture.group.passes.emplace_back(std::move(draw));
        }
    });
    projected_hse_packets.clear();
}
