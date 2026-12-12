// Run the actual AOT named loader, FP loader and retirement/reset bodies. The
// fixture substitutes only their resource I/O, legacy texture parser/upload
// and allocation boundary calls. Unknown AOT edges trap.
#include "../../fixtures/ram_probe.hpp"
#include "at1_native_effect_assets.hpp"
#include "at1_texture_manager.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
#define LOAD(N,T) T slow_ld##N(std::uint32_t) { throw std::logic_error("non-RAM load"); }
#define STORE(N,T) void slow_st##N(std::uint32_t,T) { throw std::logic_error("non-RAM store"); }
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
#undef LOAD
#undef STORE
bool preempt(Cpu &) { throw std::logic_error("unexpected preempt"); }
} // namespace ps2
using namespace ps2;
namespace assets = ps2::at1_native_effect_assets;

constexpr unsigned table = 0xadeae0, stride = 0x140, stack = 0x1f00000, ret = 0x789abc;
constexpr unsigned raw = 0x1000000, pack = 0x1100000, fp_data = 0x1200000, slots = fp_data+128;
unsigned resource_calls{}, tim_calls{}, frees{};
std::vector<std::uint64_t> retired_descriptors;
std::span<const std::uint8_t> payload;
bool before_parser{};
void entry_tim(Cpu &), entry_foreign(Cpu &);
void load_named(Cpu &, unsigned, unsigned);

void callee(Cpu &c, unsigned pc) {
    const auto name = [](auto addr) { return reinterpret_cast<const char *>(g_ram+addr); };
    switch (pc) {
    case 0x10caa8:
        load_named(c,0,0);
        return;
    case 0x102298: // Named file -> decompressed allocation and exact size.
    case 0x1039c4: // Same result from documented source bytes in the FP route.
        if (pc == 0x1039c4) assert(c.r[4].w[0] == pack+4096);
        ++resource_calls;
        std::copy(payload.begin(), payload.end(), g_ram+raw);
        st32(c.r[5].w[0], static_cast<std::uint32_t>(payload.size()));
        c.r[2].d[0] = raw;
        break;
    case 0x3d7064: c.r[2].d[0] = std::strlen(name(c.r[4].w[0])); break;
    case 0x1037a0: c.r[2].d[0] = fp_data; break;
    case 0x10257c: c.r[2].d[0] = pack; break;
    case 0x10a3a8:
    case 0x10d520:
        before_parser = true;
        if (pc == 0x10a3a8) entry_tim(c); else entry_foreign(c);
        ++tim_calls;
        st16(c.r[5].w[0]+0x52, 1); // Legacy parser endpoint; never supplies image data.
        break;
    case 0x1003c0:
        assert(c.r[4].w[0] == raw);
        std::fill_n(g_ram+raw, payload.size(), 0xcd); // Poison the freed TIM allocation.
        ++frees;
        break;
    case 0x3d5b7c: // Original complete descriptor table reset.
        assert(c.r[4].w[0] == table && c.r[5].w[0] == 0);
        std::memset(g_ram+c.r[4].w[0],0,c.r[6].w[0]);
        break;
    case 0x146414: case 0x1a0718: case 0x10c808: case 0x1b2844:
    case 0x11969c: case 0x10c8d4: break;
    default: throw std::logic_error("unselected original call " + std::to_string(pc));
    }
    c.pc = c.r[31].w[0];
}
#include "effect_asset_slices.inc"

std::vector<std::uint8_t> read_file(const char *path) {
    std::ifstream in(path,std::ios::binary);
    assert(in);
    return {std::istreambuf_iterator<char>(in), {}};
}
Cpu cpu(unsigned argument) {
    Cpu c{};
    c.budget = 100000;
    c.r[4].d[0] = argument;
    c.r[29].d[0] = stack;
    c.r[31].d[0] = ret;
    return c;
}
void acquire(assets::ImageId id, std::string name, std::span<const std::uint8_t> bytes, bool from_pack) {
    const auto addr = table + stride*id.value;
    assert(name.size() < 40);
    std::memcpy(g_ram+addr+40, name.c_str(), name.size()+1);
    // The named path checks parsed (+0x52), not references (+0x50).
    // f032000 holds the real M21B atlas 3808 parsed with zero references.
    st16(addr+0x50, 0);
    st16(addr+0x52, 0);
    auto c = cpu(from_pack ? 0 : addr);
    if (from_pack) {
        st32(fp_data+4, fp_data+16); st32(fp_data+8, 1); st32(fp_data+20, 2);
        st16(slots,id.value);
        c.r[6].d[0] = slots;
    }
    before_parser = false;
    payload = bytes;
    const auto calls = resource_calls;
    (from_pack ? load_pack : ensure_named)(c,0,0);
    assert(resource_calls == calls+1 && before_parser);
    assert(c.pc == ret && c.r[29].d[0] == stack);
    assert(ld16(addr+0x50) == (from_pack ? 1 : 0) && ld16(addr+0x52) == 1);
}

int main(int argc,char **argv) {
    assert(argc == 3);
    at1_tim2_transfer::retire.store(+[](Cpu &,std::uint64_t address) {
        retired_descriptors.push_back(address);
    });
    const auto tim = read_file(argv[1]), other = read_file(argv[2]);
    constexpr assets::ImageId a{3805}, b{3808};
    auto &s = assets::session();
    assert(!s.lookup(a) && !s.lookup(b));
    constexpr unsigned unrelated=0x1870000;
    bool pixels_ready=false;
    publish_ram_probe(unrelated,4,[&](std::uint8_t *out) {
        pixels_ready=true;
        std::memset(out,0xa5,4);
    });
    acquire(a,"anm/M21B/m21b_09.tim", tim, true);
    acquire(b,"anm/M21B/m21b_12.tim", other, false);
    assert(!pixels_ready); // Neither the named nor the packed loader reads the backdrop.
    assert(ld32(unrelated)==0xa5a5a5a5u && pixels_ready);
    const auto first = s.lookup(a), second = s.lookup(b);
    assert(first && second && first->key.version != second->key.version && first->key.id == a && second->key.id == b);
    assert(first->image->indices.size() == 65536 && second->image->indices.size() == 65536);
    assert(std::equal(first->image->indices.begin(),first->image->indices.end(),tim.begin()+544));
    for (unsigned i=0; i<256; ++i)
        assert(first->image->palette[i] == (tim[20+2*i] | (tim[21+2*i]<<8)));
    assert(first->generation && first->generation!=second->generation);
    const auto version = first->key.version;
    constexpr assets::ContentVersion expected{
        0xe0,0xa7,0x73,0xc1,0x51,0x56,0xea,0x3d,0x2a,0x01,0x13,0xfe,0xbf,0x42,0x3c,0xd6,
        0x0a,0xde,0xc5,0x4a,0x10,0xca,0x95,0x8c,0xcd,0x4f,0x5a,0x8b,0xe5,0xe0,0xb4,0x29};
    assert(version == expected);

    acquire(a,"anm/M21B/m21b_09.tim",tim,true);
    assert(s.lookup(first->key) == first->image);
    assert(s.lookup(a)->generation==first->generation);
    const auto io_at_draw = resource_calls;
    for (unsigned frame=0; frame<240; ++frame) {
        assert(assets::author_image(&s,a.value) == first->image);
        assert(assets::author_image(&s,b.value) == second->image);
    }
    assert(resource_calls == io_at_draw && tim_calls == frees);
    assert(g_ram[raw] == 0xcd && first->image->indices[0] == tim[544]);

    // Valid TIM from a foreign caller must not replace the admitted descriptor.
    auto wrong = cpu(raw);
    std::memcpy(g_ram+raw,other.data(),other.size());
    st32(stack,other.size());
    wrong.r[5].d[0] = wrong.r[16].d[0] = table + stride*a.value;
    wrong.r[17].d[0] = raw;
    wrong.r[6].d[0] = 3;
    entry_tim(wrong);
    assert(s.lookup(first->key) == first->image);

    auto changed = tim;
    changed[544] ^= 1;
    changed[12] = 1; // Legitimate nonzero TIM placement and 16x16 single CLUT.
    changed[16] = changed[18] = 16; changed[17] = 0;
    acquire(a,"anm/M21B/m21b_09.tim",changed,true);
    const auto replacement = s.lookup(a);
    assert(replacement && replacement->generation!=first->generation && replacement->key.version != version && !s.lookup(first->key));
    assert(replacement->image->indices[0] == changed[544] && first->image->indices[0] == tim[544]);
    assert(replacement->image->palette == first->image->palette);
    changed[540] = 127; // Foreign width via the same valid entry must unbind rather than fall back.
    acquire(a,"anm/M21B/m21b_09.tim",changed,true);
    assert(!s.lookup(a) && s.lookup(b));

    acquire(a,"anm/M21B/m21b_09.tim",tim,true);
    acquire(a,"anm/M21B/foreign.tm2",tim,false);
    assert(!s.lookup(a));
    const std::weak_ptr<const ::at1::hse_source::IndexedImage> published = second->image;
    auto unload = cpu(b.value);
    unload_image(unload,0,0);
    assert(!s.lookup(b) && !published.expired() && second->image->indices[0] == other[544]);
    assert(ld16(table+stride*b.value+0x50) == 0 && ld16(table+stride*b.value+0x52) == 0);

    acquire(a,"anm/M21B/m21b_09.tim",tim,true);
    acquire(b,"anm/M21B/m21b_12.tim",other,false);
    assert(s.lookup(a)->generation!=first->generation && s.lookup(b)->generation!=second->generation);
    const std::weak_ptr<const ::at1::hse_source::IndexedImage> cache_only = s.lookup(b)->image;
    assert(!cache_only.expired());
    auto clear = cpu(0);
    reset_images(clear,0,0);
    assert((retired_descriptors == std::vector<std::uint64_t>{table+stride*b.value,at1_glyph_cache::object,0}));
    assert(!s.lookup(a) && !s.lookup(b) && cache_only.expired() && ld16(table+stride*a.value+0x52) == 0);
    acquire(a,"anm/M21B/m21b_09.tim",tim,true);
    s.reset(); // Host reset/restore must call this only with EE quiesced.
    assert(!assets::author_image(&s,a.value) && first->image->indices[0] == tim[544]);
}
