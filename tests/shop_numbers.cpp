#include "retail_ee_ram.hpp"
#include "shop_numbers_fixture.hpp"
#include "at1_inventory_quantity.hpp"
#include "packet_layout_capture.hpp"
#include <string_view>

// PRODUCERS

constexpr unsigned ctx = 0x1c00000, buffer = 0x1c01000, stack = 0x1d00000;

unsigned emit_digits(unsigned descriptor_address) {
    st32(0x56e288, 0x3f800000); st32(0x56e28c, 0x3f800000);
    st32(0xa7a778, 0x3f800000); st32(0xa7a780, 0); st32(0xc265dc, 128);
    st32(ctx, buffer); st32(ctx + 48, 1);
    std::memset(g_ram + buffer, 0, 16384);
    Cpu cpu{};
    cpu.budget = 1000000;
    cpu.r[28].w[0] = 0xa7ea70; cpu.r[29].w[0] = stack;
    cpu.r[21].w[0] = descriptor_address; cpu.r[23].w[0] = ctx;
    cpu.r[22].w[0] = (1728 + 20) * 16; cpu.r[30].w[0] = (1824 + 30) * 16;
    descriptor(cpu, 0);
    check(cpu.pc == 0x118248 && cpu.r[29].w[0] == stack, "numeric completion ABI");
    const auto bytes = ld32(ctx) - buffer;
    check(bytes && bytes < 16384, "numeric packets");
    return bytes;
}

enum class Surface { list, preview, footer };

std::vector<std::uint64_t> render(Surface surface, unsigned record, unsigned value,
                                  unsigned fault = 0, unsigned phase = 3, bool animation = false) {
    constexpr unsigned owner = 0x1b00000;
    st16(owner, phase); st16(owner + 2, phase); st32(owner + 8, owner); st32(owner + 24, 0x2dbba8);
    unsigned base;
    switch (surface) {
    case Surface::list: {
        constexpr unsigned g = owner + 2224;
        base = 0x429510;
        st32(g,base);st32(g+12,fault==1?4:5);st32(g+16,6);st32(g+20,13);st32(g+28,13);st32(g+32,5);st32(g+40,4);st32(g+44,72);
        st32(base+77*48,fault==4?1:0);st16(base+4*48+12,fault==3?25:26);
        st32(stack+2216,0x116480);st32(stack+2232,g);st32(stack+2280,fault==2?0:0x142658);
        st32(stack+2288+64,0x14278c);st32(stack+2288+96,0x2e62e4);st32(stack+2288+112,phase==3?0x2dbc14:0x2dbc58);
        break;
    }
    case Surface::preview: {
        constexpr unsigned g = owner + 70768;
        base = 0x41d8d0;
        st32(g+2576,base);st16(g+106,fault==1?4:5);st8(g+40,128);
        st32(base+19*48,fault==4?1:0);st32(base+9*48+12,fault==3?0:15);
        st32(stack+2216,0x1163f4);st32(stack+2232,g);st32(stack+2256,0x31dce0);
        st32(stack+2272,owner);st32(stack+2296,fault==2?0:phase==3?0x2dbc28:0x2dbc4c);
        break;
    }
    case Surface::footer: {
        constexpr unsigned g = owner + 73448;
        base = 0x418500;
        st32(g,base);st32(g+96,animation?0:1);st32(g+100,1);st32(g+104,0);
        st32(base+7*48,fault==4?1:0);st32(base+2*48+12,fault==3?0:15);
        st32(stack+2216,0x1163f4);st32(stack+2256,0x11907c);st32(stack+2272,animation?0x13d0d0:0x11e4e8);
        if(animation)st32(stack+2288+48,0x11e4c4);
        const auto r=stack+2288+(animation?64:0);
        st32(r+16,0x11e430);st32(r+48,0x2c5678);st32(r+80,fault==2?0:0x2dbc6c);
        st32(r+32,g);st32(r+64,owner);if(fault==1)st32(g+96,0);
        break;
    }
    }
    const auto address = base + record * 48;
    st32(address + 16, value);
    return packet_layout::read(buffer, emit_digits(address), record, value);
}

void check_inventory_quantity_source(){
 for(unsigned mode:{3u,4u}) for(unsigned row=0;row<10;++row) for(unsigned v:{0u,1u,12u,99u,1234u,987650u}) {
  const auto desc=(mode==3?0x420900u:0x41f1c0u)+row*(mode==3?4u:5u)*48u;
  st32(desc+16,v);
  const auto bytes = emit_digits(desc);
  namespace qty=at1::inventory_quantity;
  const auto packet=std::span<const std::uint8_t>(g_ram+buffer,bytes);
  const auto widget=std::span<const std::uint8_t>(g_ram+desc,48);
  const auto glyphs=std::span<const std::uint8_t>(g_ram+qty::glyph_table,200);
  const auto spelling=std::to_string(v);
  const auto formatted=std::span<const std::uint8_t>(g_ram+stack+16,spelling.size()+1);
  const auto run=qty::decode(desc,widget,glyphs,formatted,packet);
  check(run && run->count==spelling.size(),"typed decode of exact emitted packet");
  const auto &first=run->digits.front(),&last=run->digits[run->count-1];
  check((last.xyz1&65535)==(1728+270)*16 &&
        ((last.xyz1&65535)-(first.xyz0&65535))==12*16*run->count,
        "exact stock right alignment at 12px per digit");
  check((first.xyz1>>16)-(first.xyz0>>16)==17*16,"exact stock digit height");
  check(!qty::decode(desc+48,widget,glyphs,formatted,packet),"foreign descriptor refused");
  check(!qty::decode(desc,widget,glyphs,formatted,packet.first(packet.size()-1)),"truncated packet refused");
  auto mutated=std::vector<std::uint8_t>(packet.begin(),packet.end());mutated[64]^=1;
  check(!qty::decode(desc,widget,glyphs,formatted,mutated),"wrong digit UV refused");
  mutated.assign(packet.begin(),packet.end());mutated[48]^=1;
  check(!qty::decode(desc,widget,glyphs,formatted,mutated),"wrong loop count refused");
  mutated.assign(packet.begin(),packet.end());mutated[40]^=1;
  check(qty::decode(desc,widget,glyphs,formatted,mutated).has_value(),"unused packet padding not interpreted");
  auto wrong_text=std::vector<std::uint8_t>(formatted.begin(),formatted.end());wrong_text.front()='X';
  check(!qty::decode(desc,widget,glyphs,wrong_text,packet),"non-numeric source refused");
  check(packet_layout::endpoints.size()==2*run->count,"both source XYZ stores observed");
  packet_layout::endpoints.clear();
 }
}

void check_surface(Surface surface, const std::vector<std::uint8_t> &elf,
                   std::initializer_list<unsigned> records) {
    struct Case { unsigned record, value; std::vector<std::uint64_t> stock; };
    std::vector<Case> cases;
    for (auto record : records)
        for (auto value : {0u, 1u, 12u, 99u, 1234u})
            cases.push_back({record, value, render(surface, record, value)});
    if (surface == Surface::list) check_inventory_quantity_source();
    std::string error;
    auto &patch = at1_widescreen::session();
    check(patch.bind_cold_boot(elf, error), error.c_str());
    check(patch.begin_frame(1), "begin");
    for (const auto &[record, value, stock] : cases) {
        const auto buy = render(surface, record, value);
        check(buy.size() == stock.size(), "packet size");
        check(render(surface, record, value, 0, 10) == buy, "sell composition equals buy");
        if (surface == Surface::footer)
            check(render(surface, record, value, 0, 3, true) == buy, "animation wrapper same transform");
        unsigned changes = 0;
        for (unsigned i = 0; i < buy.size(); ++i) {
            if (buy[i] == stock[i]) continue;
            const auto x = (3 * (stock[i] & 65535) + 32768) / 4;
            check(buy[i] == ((stock[i] & ~65535ull) | x), "non-X numeric mutation");
            ++changes;
        }
        check(changes == 2 * std::to_string(value).size(), "every numeric glyph transformed");
        check(render(surface, record, value, 1) == stock, "non-Shop mode unchanged");
        check(render(surface, record, value, 2) == stock, "other caller unchanged");
        check(render(surface, record, value, 3) == stock, "changed sibling refuses new Shop composition");
        check(render(surface, record, value, 4) == stock, "changed terminator refuses new Shop composition");
    }
    if (surface == Surface::footer) {
        patch.finish_frame(1);
        for (const auto &[record, value, stock] : cases)
            check(render(surface, record, value) == stock, "inactive original");
        check(patch.begin_frame(2), "movie frame");
        patch.movie_packet();
        for (const auto &[record, value, stock] : cases)
            check(render(surface, record, value) == stock, "movie original");
    }
}

int main(int argc, char **argv) {
    try {
        check(argc == 2 || argc == 3, "expected retail ELF and optional packet scenario");
        const auto elf = fixture::load_retail_ram(argv[1]);
        const std::string_view scenario = argc == 3 ? argv[2] : "list";
        if (scenario == "list") check_surface(Surface::list, elf, {12, 14, 15, 25, 27, 28, 38, 40, 41, 51, 53, 54, 64, 66, 67});
        else if (scenario == "preview") check_surface(Surface::preview, elf, {6, 7});
        else if (scenario == "footer") check_surface(Surface::footer, elf, {3, 4, 5, 6});
        else throw std::runtime_error("unknown packet scenario");
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
