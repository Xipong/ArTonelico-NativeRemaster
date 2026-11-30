#include "vurecomp_gen.hpp"

#include "ps2/os.hpp"
#include "ps2/vu_ops.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr std::uint32_t kMask = 4095u;
constexpr int kAcc = 32;

struct Program {
    std::uint64_t key;
    std::uint32_t entry;
    std::vector<std::uint8_t> code;
    std::uint64_t order = 0;   // when the input was recorded (Input::order)
    std::size_t root = 0;      // position in recording order
    std::size_t group = 0;     // the file it is written to
};

std::uint32_t word(const std::vector<std::uint8_t> &code, std::uint32_t at) {
    std::uint32_t v;
    std::memcpy(&v, code.data() + (at & (code.size() - 1u)), 4);
    return v;
}

std::string label(std::uint32_t pc) { return std::format("L_{:04X}", pc); }

const char *const kLane = "xyzw";

bool lane(unsigned dest, int i) { return dest & (8u >> i); }

struct Upper {
    std::string pre, post;
    int target = -1;
    unsigned mask = 0;
};

std::string vf(unsigned i, int lane_index) {
    if (!i) return lane_index == 3 ? "0x3F800000u" : "0u";
    return std::format("r.vf[{}].w[{}]", i, lane_index);
}

std::string lane_mask(unsigned d) {
    std::string mask = "v4u{";
    for (int i = 0; i < 4; ++i) mask += std::string(i ? ", " : "") + (lane(d, i) ? "0xFFFFFFFFu" : "0u");
    return mask + "}";
}

Upper upper(std::uint32_t hi) {
    Upper u;
    const auto set_flags = [&](const std::string &value, unsigned d) {
        return std::format("flags(r, {}, {}u); fl.set_mac(r.mac, r.status); ", value, d);
    };
    const unsigned dest = (hi >> 21) & 15u, ft = (hi >> 16) & 31u, fs = (hi >> 11) & 31u, fd = (hi >> 6) & 31u, bc = hi & 3u;
    const unsigned funct = hi & 63u;
    enum Kind { Nop, Add, Sub, Madd, Msub, Max, Min, Mul, Abs, Ftoi, Itof, Clip, Opmula, Opmsub } kind = Nop;
    enum Src { Vec, Bc, Q, I } src = Vec;
    int target = -1;
    bool flags = false;
    int frac = 0;
    static const int kFrac[4] = {0, 4, 12, 15};
    const auto set = [&](Kind k, Src s, int t, bool f) {
        kind = k;
        src = s;
        target = t;
        flags = f;
    };
    if (funct < 0x3C) {
        switch (funct) {
        case 0x00: case 0x01: case 0x02: case 0x03: set(Add, Bc, fd, true); break;
        case 0x04: case 0x05: case 0x06: case 0x07: set(Sub, Bc, fd, true); break;
        case 0x08: case 0x09: case 0x0A: case 0x0B: set(Madd, Bc, fd, true); break;
        case 0x0C: case 0x0D: case 0x0E: case 0x0F: set(Msub, Bc, fd, true); break;
        case 0x10: case 0x11: case 0x12: case 0x13: set(Max, Bc, fd, false); break;
        case 0x14: case 0x15: case 0x16: case 0x17: set(Min, Bc, fd, false); break;
        case 0x18: case 0x19: case 0x1A: case 0x1B: set(Mul, Bc, fd, true); break;
        case 0x1C: set(Mul, Q, fd, true); break;
        case 0x1D: set(Max, I, fd, false); break;
        case 0x1E: set(Mul, I, fd, true); break;
        case 0x1F: set(Min, I, fd, false); break;
        case 0x20: set(Add, Q, fd, true); break;
        case 0x21: set(Madd, Q, fd, true); break;
        case 0x22: set(Add, I, fd, true); break;
        case 0x23: set(Madd, I, fd, true); break;
        case 0x24: set(Sub, Q, fd, true); break;
        case 0x25: set(Msub, Q, fd, true); break;
        case 0x26: set(Sub, I, fd, true); break;
        case 0x27: set(Msub, I, fd, true); break;
        case 0x28: set(Add, Vec, fd, true); break;
        case 0x29: set(Madd, Vec, fd, true); break;
        case 0x2A: set(Mul, Vec, fd, true); break;
        case 0x2B: set(Max, Vec, fd, false); break;
        case 0x2C: set(Sub, Vec, fd, true); break;
        case 0x2D: set(Msub, Vec, fd, true); break;
        case 0x2E: set(Opmsub, Vec, fd, true); break;
        case 0x2F: set(Min, Vec, fd, false); break;
        default: break;
        }
    } else {
        const unsigned index = ((hi >> 6) & 31u) * 4u + (funct & 3u);
        switch (index) {
        case 0x00: case 0x01: case 0x02: case 0x03: set(Add, Bc, kAcc, true); break;
        case 0x04: case 0x05: case 0x06: case 0x07: set(Sub, Bc, kAcc, true); break;
        case 0x08: case 0x09: case 0x0A: case 0x0B: set(Madd, Bc, kAcc, true); break;
        case 0x0C: case 0x0D: case 0x0E: case 0x0F: set(Msub, Bc, kAcc, true); break;
        case 0x10: case 0x11: case 0x12: case 0x13: set(Itof, Vec, static_cast<int>(ft), false); frac = kFrac[index & 3u]; break;
        case 0x14: case 0x15: case 0x16: case 0x17: set(Ftoi, Vec, static_cast<int>(ft), false); frac = kFrac[index & 3u]; break;
        case 0x18: case 0x19: case 0x1A: case 0x1B: set(Mul, Bc, kAcc, true); break;
        case 0x1C: set(Mul, Q, kAcc, true); break;
        case 0x1D: set(Abs, Vec, static_cast<int>(ft), false); break;
        case 0x1E: set(Mul, I, kAcc, true); break;
        case 0x1F: set(Clip, Vec, -1, false); break;
        case 0x20: set(Add, Q, kAcc, true); break;
        case 0x21: set(Madd, Q, kAcc, true); break;
        case 0x22: set(Add, I, kAcc, true); break;
        case 0x23: set(Madd, I, kAcc, true); break;
        case 0x24: set(Sub, Q, kAcc, true); break;
        case 0x25: set(Msub, Q, kAcc, true); break;
        case 0x26: set(Sub, I, kAcc, true); break;
        case 0x27: set(Msub, I, kAcc, true); break;
        case 0x28: set(Add, Vec, kAcc, true); break;
        case 0x29: set(Madd, Vec, kAcc, true); break;
        case 0x2A: set(Mul, Vec, kAcc, true); break;
        case 0x2C: set(Sub, Vec, kAcc, true); break;
        case 0x2D: set(Msub, Vec, kAcc, true); break;
        case 0x2E: set(Opmula, Vec, kAcc, true); break;
        default: break;
        }
    }
    if (kind == Nop) return u;
    if (kind == Clip) {
        u.pre = std::format("const std::uint32_t uclip = clip_value(r, r.vf[{}], r.vf[{}].w[3]); ", fs, ft);
        u.post = "r.clip = uclip; fl.set_clip(uclip, fl.t); ";
        return u;
    }
    unsigned d = dest;
    if (kind == Opmula || kind == Opmsub) d = 0xE;
    if ((d == 0 && !flags) || (target == 0 && !flags)) return u;
    const auto b = [&](int i) -> std::string {
        switch (src) {
        case Vec: return vf(ft, i);
        case Bc: return vf(ft, static_cast<int>(bc));
        case Q: return "r.q";
        default: return "r.i";
        }
    };
    const std::string dst = target == kAcc ? "r.acc" : std::format("r.vf[{}]", target);
    if (target != 0) {
        u.target = target;
        u.mask = d;
    }
    for (int i = 0; i < 4; ++i) {
        if (!lane(d, i)) continue;
        std::string e;
        switch (kind) {
        case Add: e = std::format("{}({}, {})", "fp::add", vf(fs, i), b(i)); break;
        case Sub: e = std::format("{}({}, {})", "fp::sub", vf(fs, i), b(i)); break;
        case Mul: e = std::format("{}({}, {})", "fp::mul", vf(fs, i), b(i)); break;
        case Madd: e = std::format("fp::add(r.acc.w[{}], fp::mul({}, {}))", i, vf(fs, i), b(i)); break;
        case Msub: e = std::format("fp::sub(r.acc.w[{}], fp::mul({}, {}))", i, vf(fs, i), b(i)); break;
        case Max: e = std::format("{}({}, {})", "fp::max", vf(fs, i), b(i)); break;
        case Min: e = std::format("{}({}, {})", "fp::min", vf(fs, i), b(i)); break;
        case Abs: e = std::format("({} & 0x7FFFFFFFu)", vf(fs, i)); break;
        case Ftoi: e = std::format("fp::to_fixed({}, {})", vf(fs, i), frac); break;
        case Itof: e = std::format("fp::from_fixed(r.vf[{}].sw[{}], {})", fs, i, frac); break;
        case Opmula: {
            static const int a[3] = {1, 2, 0}, c[3] = {2, 0, 1};
            e = std::format("{}({}, {})", "fp::mul", vf(fs, a[i]), vf(ft, c[i]));
            break;
        }
        case Opmsub: {
            static const int a[3] = {1, 2, 0}, c[3] = {2, 0, 1};
            e = std::format("fp::sub(r.acc.w[{}], fp::mul({}, {}))", i, vf(fs, a[i]), vf(ft, c[i]));
            break;
        }
        default: break;
        }
        u.pre += std::format("const std::uint32_t u{} = {}; ", kLane[i], e);
    }
    if (target == 0) {
        u.post = "{ Reg128 uf{}; ";
        for (int i = 0; i < 4; ++i)
            if (lane(d, i)) u.post += std::format("uf.w[{}] = u{}; ", i, kLane[i]);
        u.post += set_flags("uf", d) + "} ";
        return u;
    }
    for (int i = 0; i < 4; ++i)
        if (lane(d, i)) u.post += std::format("{}.w[{}] = u{}; ", dst, i, kLane[i]);
    if (flags) u.post += set_flags(dst, d);
    return u;
}

std::string lanes_copy(unsigned dest, const std::string &to, const std::string &from_qword) {
    if (dest == 0xF) return std::format("std::memcpy(&{}, {}, 16); ", to, from_qword);
    if (dest == 0) return {};
    // A few lanes of a register: one blend of the whole register. Separate 4-byte stores into the register would make the next
    // 16-byte read of it wait until they have all reached the cache (no store forwarding from several small stores to one big load).
    return std::format("vstore({0}, vsel(vload({0}), vload_ptr({1}), {2})); ", to, from_qword, lane_mask(dest));
}

std::string lanes_store(unsigned dest, const std::string &qword_expr, const std::string &from) {
    if (dest == 0xF) return std::format("std::memcpy({}, &{}, 16); ", qword_expr, from);
    std::string s;
    for (int i = 0; i < 4; ++i)
        if (lane(dest, i)) s += std::format("std::memcpy({} + {}, &{}.w[{}], 4); ", qword_expr, i * 4, from, i);
    return s;
}

struct Lower {
    std::string code;
    // Runs after the upper instruction of the pair has committed its flags (FSSET, upstream b7371e8)
    std::string after_upper;
    int writes = -1;
    bool branch = false, jump = false;
    // VU0 rollback: -2 = unknown data address, -1 = no write, else fixed qword.
    int data_write = -1;
    std::uint32_t target = 0;
    bool supported = true;
};

Lower lower(std::uint32_t w, std::uint32_t pc, std::uint32_t code_mask = kMask) {
    const std::uint32_t kMask = code_mask;
    Lower l;
    const unsigned dest = (w >> 21) & 15u, it = (w >> 16) & 15u, is = (w >> 11) & 15u, id = (w >> 6) & 15u;
    const unsigned ft = (w >> 16) & 31u, fs = (w >> 11) & 31u;
    const std::int32_t imm11 = static_cast<std::int32_t>(w << 21) >> 21;
    std::string &c = l.code;
    if ((w >> 25) == 0x40u) {
        const unsigned funct = w & 63u;
        if (funct < 0x3C) {
            switch (funct) {
            case 0x30: c = std::format("set_vi(r, {}, r.vi[{}] + r.vi[{}]); ", id, is, it); break;
            case 0x31: c = std::format("set_vi(r, {}, r.vi[{}] - r.vi[{}]); ", id, is, it); break;
            case 0x32: c = std::format("set_vi(r, {}, r.vi[{}] + {}u); ", it, is, static_cast<std::uint32_t>(static_cast<std::int32_t>(((w >> 6) & 31u) << 27) >> 27)); break;
            case 0x34: c = std::format("set_vi(r, {}, r.vi[{}] & r.vi[{}]); ", id, is, it); break;
            case 0x35: c = std::format("set_vi(r, {}, r.vi[{}] | r.vi[{}]); ", id, is, it); break;
            default: l.supported = false; break;
            }
            return l;
        }
        const unsigned index = ((w >> 6) & 31u) * 4u + (funct & 3u);
        const unsigned fsf = (w >> 21) & 3u, ftf = (w >> 23) & 3u;
        switch (index) {
        case 0x30:
            if (ft) l.writes = static_cast<int>(ft);
            if (ft && dest) c = std::format("vstore(r.vf[{0}], vsel(vload(r.vf[{0}]), vload(r.vf[{1}]), {2})); ", ft, fs, lane_mask(dest));
            break;
        case 0x31:
            if (ft) l.writes = static_cast<int>(ft);
            if (ft && dest) {
                // the lanes turned by one place: x gets y, y gets z, z gets w, w gets x
                c = std::format("{{ const v4u m = vload(r.vf[{1}]); vstore(r.vf[{0}], vsel(vload(r.vf[{0}]), v4u{{m[1], m[2], m[3], m[0]}}, {2})); }} ", ft, fs, lane_mask(dest));
            }
            break;
        case 0x34:
            if (ft) l.writes = static_cast<int>(ft);
            c = std::format("{{ const std::uint8_t *q = qword(mem, r.vi[{}]); ", is);
            if (ft) c += lanes_copy(dest, std::format("r.vf[{}]", ft), "q");
            c += std::format("set_vi(r, {}, r.vi[{}] + 1u); }} ", is, is);
            break;
        case 0x35:
            if (dest) l.data_write = it ? -2 : 0;
            c = std::format("{{ std::uint8_t *q = qword(mem, r.vi[{}]); ", it) + lanes_store(dest, "q", std::format("r.vf[{}]", fs)) +
                std::format("set_vi(r, {}, r.vi[{}] + 1u); }} ", it, it);
            break;
        case 0x36:
            if (ft) l.writes = static_cast<int>(ft);
            c = std::format("{{ set_vi(r, {}, r.vi[{}] - 1u); const std::uint8_t *q = qword(mem, r.vi[{}]); ", is, is, is);
            if (ft) c += lanes_copy(dest, std::format("r.vf[{}]", ft), "q");
            c += "} ";
            break;
        case 0x37:
            if (dest) l.data_write = it ? -2 : 0;
            c = std::format("{{ set_vi(r, {}, r.vi[{}] - 1u); std::uint8_t *q = qword(mem, r.vi[{}]); ", it, it, it) +
                lanes_store(dest, "q", std::format("r.vf[{}]", fs)) + "} ";
            break;
        case 0x38: c = std::format("{{ const std::uint32_t qb = fl.begin_q(r); vu::div(r, r.vf[{}].w[{}], r.vf[{}].w[{}]); fl.end_q(r, qb, 7u); }} ", fs, fsf, ft, ftf); break;
        case 0x39: c = std::format("{{ const std::uint32_t qb = fl.begin_q(r); vu::sqrt(r, r.vf[{}].w[{}]); fl.end_q(r, qb, 7u); }} ", ft, ftf); break;
        case 0x3A: c = std::format("{{ const std::uint32_t qb = fl.begin_q(r); vu::rsqrt(r, r.vf[{}].w[{}], r.vf[{}].w[{}]); fl.end_q(r, qb, 13u); }} ", fs, fsf, ft, ftf); break;
        case 0x3B: c = "fl.flush_q(r); "; break;
        case 0x3C: c = std::format("set_vi(r, {}, r.vf[{}].w[{}]); ", it, fs, fsf); break;
        case 0x3D:
            if (ft) l.writes = static_cast<int>(ft);
            if (ft) {
                c = std::format("{{ const std::uint32_t v = static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(r.vi[{}]))); ", is);
                if (dest) c += std::format("vstore(r.vf[{0}], vsel(vload(r.vf[{0}]), vsplat(v), {1})); ", ft, lane_mask(dest));
                c += "} ";
            }
            break;
        case 0x3E:
            for (int i = 0; i < 4; ++i)
                if (lane(dest, i)) {
                    c = std::format("{{ std::uint16_t v; std::memcpy(&v, qword(mem, r.vi[{}]) + {}, 2); set_vi(r, {}, v); }} ", is, i * 4, it);
                    break;
                }
            break;
        case 0x3F:
            if (dest) l.data_write = is ? -2 : 0;
            c = std::format("{{ std::uint8_t *q = qword(mem, r.vi[{}]); const std::uint32_t v = r.vi[{}]; ", is, it);
            for (int i = 0; i < 4; ++i) if (lane(dest, i)) c += std::format("std::memcpy(q + {}, &v, 4); ", i * 4);
            c += "} ";
            break;
        case 0x40:
            if (ft) l.writes = static_cast<int>(ft);
            c = "r.r = vu::rand_next(r.r); ";
            if (ft) for (int i = 0; i < 4; ++i) if (lane(dest, i)) c += std::format("r.vf[{}].w[{}] = r.r | fp::kOne; ", ft, i);
            break;
        case 0x41:
            if (ft) l.writes = static_cast<int>(ft);
            if (ft) for (int i = 0; i < 4; ++i) if (lane(dest, i)) c += std::format("r.vf[{}].w[{}] = (r.r & 0x7FFFFFu) | fp::kOne; ", ft, i);
            break;
        case 0x42: c = std::format("r.r = r.vf[{}].w[{}] & 0x7FFFFFu; ", fs, fsf); break;
        case 0x43: c = std::format("r.r = (r.r ^ r.vf[{}].w[{}]) & 0x7FFFFFu; ", fs, fsf); break;
        case 0x68: c = std::format("set_vi(r, {}, 0u); ", it); break;
        case 0x69: c = std::format("set_vi(r, {}, vu::itop()); ", it); break;
        case 0x64: case 0x6C:
        case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76:
        case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E:
            l.supported = false; break;
        default: l.supported = false; break;
        }
        return l;
    }
    const std::uint32_t imm15 = ((w >> 10) & 0x7800u) | (w & 0x7FFu);
    const std::uint32_t imm12 = ((w >> 10) & 0x800u) | (w & 0x7FFu);
    const std::uint32_t target = (pc + 8u + static_cast<std::uint32_t>(imm11) * 8u) & kMask;
    switch (w >> 25) {
    case 0x00:
        if (ft) l.writes = static_cast<int>(ft);
        c = std::format("{{ const std::uint8_t *q = qword(mem, r.vi[{}] + {}u); ", is, static_cast<std::uint32_t>(imm11));
        if (ft) c += lanes_copy(dest, std::format("r.vf[{}]", ft), "q");
        c += "} ";
        break;
    case 0x01:
        if (dest) l.data_write = it ? -2 : (imm11 & 255);
        c = std::format("{{ std::uint8_t *q = qword(mem, r.vi[{}] + {}u); ", it, static_cast<std::uint32_t>(imm11)) + lanes_store(dest, "q", std::format("r.vf[{}]", fs)) + "} ";
        break;
    case 0x04:
        for (int i = 0; i < 4; ++i)
            if (lane(dest, i)) {
                c = std::format("{{ std::uint16_t v; std::memcpy(&v, qword(mem, r.vi[{}] + {}u) + {}, 2); set_vi(r, {}, v); }} ", is, static_cast<std::uint32_t>(imm11), i * 4, it);
                break;
            }
        break;
    case 0x05:
        if (dest) l.data_write = is ? -2 : (imm11 & 255);
        c = std::format("{{ std::uint8_t *q = qword(mem, r.vi[{}] + {}u); const std::uint32_t v = r.vi[{}]; ", is, static_cast<std::uint32_t>(imm11), it);
        for (int i = 0; i < 4; ++i) if (lane(dest, i)) c += std::format("std::memcpy(q + {}, &v, 4); ", i * 4);
        c += "} ";
        break;
    case 0x08: c = std::format("set_vi(r, {}, r.vi[{}] + {}u); ", it, is, imm15); break;
    case 0x09: c = std::format("set_vi(r, {}, r.vi[{}] - {}u); ", it, is, imm15); break;
    case 0x10: c = std::format("set_vi(r, 1, (fl.clip() & 0xFFFFFFu) == {}u ? 1u : 0u); ", w & 0xFFFFFFu); break;
    case 0x11: c = std::format("r.clip = {}u; fl.set_clip(r.clip, fl.t - 4u); ", w & 0xFFFFFFu); break;
    case 0x12: c = std::format("set_vi(r, 1, (fl.clip() & {}u) ? 1u : 0u); ", w & 0xFFFFFFu); break;
    case 0x13: c = std::format("set_vi(r, 1, ((fl.clip() | {}u) & 0xFFFFFFu) == 0xFFFFFFu ? 1u : 0u); ", w & 0xFFFFFFu); break;
    case 0x14: c = std::format("set_vi(r, {}, (fl.status() & 0xFFFu) == {}u ? 1u : 0u); ", it, imm12); break;
    case 0x15: l.after_upper = std::format("r.status = (r.status & 0x3Fu) | {}u; fl.force_mac(r.mac, r.status); ", imm12 & 0xFC0u); break;
    case 0x16:
        // FSAND of the low status bits reads the same delayed flag slot.
        if (!(imm12 & ~0xFu)) {
            c = std::format("set_vi(r, {}, fl.status_low() & {}u); ", it, imm12);
        } else {
            c = std::format("set_vi(r, {}, fl.status() & {}u); ", it, imm12);
        }
        break;
    case 0x17: c = std::format("set_vi(r, {}, (fl.status() & 0xFFFu) | {}u); ", it, imm12); break;
    case 0x18: c = std::format("set_vi(r, {}, (fl.mac() & 0xFFFFu) == r.vi[{}] ? 1u : 0u); ", it, is); break;
    case 0x1A: c = std::format("set_vi(r, {}, fl.mac() & r.vi[{}]); ", it, is); break;
    case 0x1B: c = std::format("set_vi(r, {}, (fl.mac() & 0xFFFFu) | r.vi[{}]); ", it, is); break;
    case 0x1C: c = std::format("set_vi(r, {}, fl.clip() & 0xFFFu); ", it); break;
    case 0x20: c = "pend = true; "; l.branch = true; l.target = target; break;
    case 0x21: c = std::format("set_vi(r, {}, {}u); pend = true; ", it, (pc + 16u) / 8u); l.branch = true; l.target = target; break;
    case 0x24: c = std::format("jpc = (static_cast<std::uint32_t>(r.vi[{}]) * 8u) & {}u; pendj = true; ", is, kMask); l.jump = true; break;
    case 0x25: c = std::format("jpc = (static_cast<std::uint32_t>(r.vi[{}]) * 8u) & {}u; set_vi(r, {}, {}u); pendj = true; ", is, kMask, it, (pc + 16u) / 8u); l.jump = true; break;
    case 0x28: c = std::format("pend = r.vi[{}] == r.vi[{}]; ", is, it); l.branch = true; l.target = target; break;
    case 0x29: c = std::format("pend = r.vi[{}] != r.vi[{}]; ", is, it); l.branch = true; l.target = target; break;
    case 0x2C: c = std::format("pend = static_cast<std::int16_t>(r.vi[{}]) < 0; ", is); l.branch = true; l.target = target; break;
    case 0x2D: c = std::format("pend = static_cast<std::int16_t>(r.vi[{}]) > 0; ", is); l.branch = true; l.target = target; break;
    case 0x2E: c = std::format("pend = static_cast<std::int16_t>(r.vi[{}]) <= 0; ", is); l.branch = true; l.target = target; break;
    case 0x2F: c = std::format("pend = static_cast<std::int16_t>(r.vi[{}]) >= 0; ", is); l.branch = true; l.target = target; break;
    default: l.supported = false; break;
    }
    return l;
}

void replace_all(std::string &s, const std::string &from, const std::string &to) {
    for (std::size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + to.size())) s.replace(at, from.size(), to);
}

// The integer register a lower instruction's code writes, or -1.
int vi_written(const std::string &code) {
    const std::size_t at = code.find("set_vi(r, ");
    if (at == std::string::npos) return -1;
    return std::atoi(code.c_str() + at + 10);
}

// A VU0 program that calls subroutines through a register (JALR vi15, vi1 with vi1 loaded from data memory: a table of handlers,
// Silent Hill 2's 0040) is compiled together with the subroutines it can call, into one function, so the pipeline (flags, stalls,
// the branch delay of the integer registers) runs on across the call and the return exactly as in the interpreter, which runs the
// whole program in one go. Where a subroutine starts is not in the code: the candidates are the code after the end of a block in the
// program's own recording (after a JR, a B or an E bit) and the entries of the other recorded VU0 programs (the runner records where a
// JALR went, vu_micro.cpp), each one kept when its code returns (a JR) and has no E bit, and when it needs no pair the program or a
// subroutine taken before has with other code (the function keeps one copy of each address). The code of a subroutine is not covered by the program's key, so a call checks the
// key of the subroutine at its entry in the code memory as it is (vu::vu0_key, cached until the code changes) before it goes there.
// A return goes back into the program (its code is the program's own, checked by the key at the start). Any other target (a subroutine
// this build does not know, changed code) puts registers and data memory back as they were at the start and runs the whole program
// in the interpreter (vu::vu0_restart): exact, only slower. Before executing, each call saves the register state and the data
// memory ranges that the emitted caller and callees could alter.
struct Calls {
    std::vector<std::uint8_t> code;                              // the program's recording with the subroutines' code put in
    std::vector<std::uint32_t> pcs;                              // the pairs of the program and of every subroutine
    std::vector<std::pair<std::uint32_t, std::uint64_t>> subs;   // entry and key of each subroutine
    std::vector<std::uint32_t> returns;                          // the return addresses inside the program
    std::vector<std::uint32_t> targets;                          // both: where a jump through a register can go
};

// false: the program cannot be compiled this way (it is left to the interpreter, as before).
bool vu0_calls(const Program &p, const std::vector<std::uint32_t> &own, const std::vector<Program> *peers, Calls &c) {
    constexpr std::uint32_t m = 4095u;
    const auto lower_of = [](const std::vector<std::uint8_t> &img, std::uint32_t pc, std::uint32_t &lo, std::uint32_t &hi) {
        lo = word(img, pc);
        hi = word(img, pc + 4);
        return !(hi & 0x80000000u);
    };
    // The divide unit's quotient is left out: the interpreter decides whether a read of Q sees a new quotient from the code around it
    // (q_read_kind), which does not follow a jump through a register.
    const auto plain = [&](const std::vector<std::uint8_t> &img, std::uint32_t pc) {
        std::uint32_t lo, hi;
        const bool has_lower = lower_of(img, pc, lo, hi);
        if (ps2::vu::q_unit_latency(lo, hi) || ps2::vu::waits_q(lo, hi)) return false;
        if (!has_lower) return true;
        const Lower l = lower(lo, pc, m);
        return l.supported && !ps2::vu::branch_in_delay_slot(img.data(), m, pc);
    };
    bool calls = false;
    for (std::uint32_t pc : own) {
        if (!plain(p.code, pc)) return false;
        std::uint32_t lo, hi;
        if (lower_of(p.code, pc, lo, hi) && (lo >> 25) == 0x25u) calls = true;
    }
    if (!calls) return false;
    c.code = p.code;
    std::vector<std::uint8_t> used(512, 0), mine(512, 0);
    for (std::uint32_t pc : own) used[pc >> 3] = mine[pc >> 3] = 1;
    std::vector<std::pair<std::uint32_t, const Program *>> candidates;
    for (std::uint32_t j = 0; j <= m; j += 8) {
        std::uint32_t lo, hi;
        const bool has_lower = lower_of(p.code, j, lo, hi);
        if ((hi & 0x40000000u) || (has_lower && ((lo >> 25) == 0x24u || (lo >> 25) == 0x20u))) candidates.emplace_back((j + 16u) & m, nullptr);
    }
    if (peers)
        for (const Program &q : *peers)
            if (q.code.size() == m + 1u) candidates.emplace_back(q.entry & m, &q);
    for (const auto &[entry, peer] : candidates) {
        if (mine[entry >> 3] || std::any_of(c.subs.begin(), c.subs.end(), [&](const auto &s) { return s.first == entry; })) continue;
        const std::vector<std::uint8_t> &img = peer ? peer->code : p.code;
        const std::vector<std::uint32_t> set = ps2::vu::reachable(img.data(), m, entry);
        bool ok = true, returns = false, ends = false;
        for (std::uint32_t pc : set) {
            std::uint32_t lo, hi;
            if (lower_of(img, pc, lo, hi) && (lo >> 25) == 0x24u) returns = true;
            if (hi & 0x40000000u) ends = true;
            ok = ok && plain(img, pc) && (!used[pc >> 3] || std::memcmp(c.code.data() + pc, img.data() + pc, 8) == 0);
        }
        // it must look like a subroutine: it returns and does not end the program (the other recorded programs are mostly programs the
        // main processor starts, which end)
        if (!ok || !returns || ends) continue;
        for (std::uint32_t pc : set) {
            std::memcpy(c.code.data() + pc, img.data() + pc, 8);
            used[pc >> 3] = 1;
        }
        c.subs.emplace_back(entry, ps2::vu::program_key(img.data(), set, entry));
    }
    if (c.subs.empty()) return false;
    for (std::uint32_t pc = 0; pc <= m; pc += 8)
        if (used[pc >> 3]) c.pcs.push_back(pc);
    for (std::uint32_t pc : own) {
        std::uint32_t lo, hi;
        if (lower_of(p.code, pc, lo, hi) && ((lo >> 25) == 0x25u || (lo >> 25) == 0x21u) && mine[((pc + 16u) & m) >> 3]) c.returns.push_back((pc + 16u) & m);
    }
    std::sort(c.returns.begin(), c.returns.end());
    c.returns.erase(std::unique(c.returns.begin(), c.returns.end()), c.returns.end());
    c.targets = c.returns;
    for (const auto &s : c.subs) c.targets.push_back(s.first);
    std::sort(c.targets.begin(), c.targets.end());
    return true;
}

std::string generate(const Program &p0, std::string &name, const std::vector<Program> *peers = nullptr) {
    name.clear();
    std::vector<std::uint32_t> pcs = ps2::vu::reachable(p0.code.data(), kMask, p0.entry);
    Calls calls;
    Program merged{};
    bool dyn = false;
    {
        bool jumps = false;
        for (std::uint32_t pc : pcs)
            if (!(word(p0.code, pc + 4) & 0x80000000u) && ps2::vu::is_jump_register(word(p0.code, pc))) jumps = true;
        if (jumps) {
            if (!vu0_calls(p0, pcs, peers, calls)) return {};
            dyn = true;
            merged = Program{p0.key, p0.entry, calls.code};
            pcs = calls.pcs;
        }
    }
    const Program &p = dyn ? merged : p0;
    const ps2::vu::StallPlan plan = ps2::vu::stall_plan(p.code.data(), kMask, pcs, p.entry, dyn ? &calls.targets : nullptr);
    if (!plan.ok) return {};
    std::set<std::uint32_t> in(pcs.begin(), pcs.end());
    std::map<std::uint32_t, Lower> lowers;
    bool any_q = false;
    std::array<std::uint8_t, 256> rollback_lanes{};
    for (std::uint32_t pc : pcs) {
        const std::uint32_t lo = word(p.code, pc), hi = word(p.code, pc + 4);
        Lower l;
        if (!(hi & 0x80000000u)) l = lower(lo, pc, kMask);
        if (ps2::vu::branch_in_delay_slot(p.code.data(), kMask, pc)) l.supported = false;
        any_q = any_q || l.code.find("fl.end_q(") != std::string::npos;
        if (!l.supported || (l.jump && !dyn)) return {};
        // Include all emitted instructions, across both the caller and the
        // analyzed callees. An unrecognized target is not executed before
        // rollback, and unknown write addresses retain the full snapshot.
        if (dyn) {
            if (l.data_write == -2) rollback_lanes.fill(0xfu);
            else if (l.data_write >= 0)
                rollback_lanes[l.data_write] |= static_cast<std::uint8_t>((lo >> 21) & 0xfu);
        }
        lowers[pc] = l;
    }
    const auto successors = [&](std::uint32_t pc) {
        std::vector<std::int64_t> s{static_cast<std::int64_t>((pc + 8u) & kMask)};
        const std::uint32_t prev = (pc - 8u) & kMask;
        if (in.count(prev)) {
            const Lower &pl = lowers[prev];
            const std::uint32_t phi = word(p.code, prev + 4);
            if (pl.branch) s.push_back(pl.target);
            if (pl.jump || (phi & 0x40000000u)) s.push_back(-1);
            if (pl.jump && dyn)
                for (std::uint32_t t : calls.targets) s.push_back(t);
        }
        return s;
    };
    std::map<std::uint32_t, int> def;
    std::map<std::uint32_t, std::vector<std::uint32_t>> preds;
    std::set<std::uint32_t> targets;
    for (std::uint32_t pc : pcs) {
        const std::uint32_t lo = word(p.code, pc), hi = word(p.code, pc + 4);
        def[pc] = (hi & 0x80000000u) || ps2::vu::branch_delay_exempt(lo) ? -1 : vi_written(lowers[pc].code);
        if (lowers[pc].branch) targets.insert(lowers[pc].target & kMask);
        if (dyn) targets.insert(calls.targets.begin(), calls.targets.end());
        for (std::int64_t s : successors(pc))
            if (s >= 0 && in.count(static_cast<std::uint32_t>(s))) preds[static_cast<std::uint32_t>(s)].push_back(pc);
    }
    std::map<std::uint32_t, int> delay, keep_bk;
    std::set<std::uint32_t> set_bi;
    for (std::uint32_t pc : pcs) {
        if (!lowers[pc].branch) continue;
        const std::uint32_t lo = word(p.code, pc), op = lo >> 25, it = (lo >> 16) & 15u, is = (lo >> 11) & 15u;
        std::uint32_t reads = 0;
        if (op == 0x28 || op == 0x29) reads = (1u << is) | (1u << it);
        else if (op >= 0x2C && op <= 0x2F) reads = 1u << is;
        reads &= ~1u;
        bool hit = false;
        for (std::uint32_t q : preds[pc]) hit = hit || (def[q] > 0 && ((reads >> def[q]) & 1u));
        if (!hit) continue;
        const bool dynamic = pc == (p.entry & kMask) || targets.count(pc) || !in.count((pc - 8u) & kMask);
        delay[pc] = dynamic ? 2 : 1;
        for (std::uint32_t q0 : preds[pc]) {
            const int reg = def[q0];
            if (dynamic) set_bi.insert(q0);
            if (reg <= 0 || !((reads >> reg) & 1u)) continue;
            auto walk = [&](auto &self, std::uint32_t u, int depth) -> void {
                bool extended = false;
                if (depth < 3) {
                    for (std::uint32_t pred : preds[u]) {
                        if (def[pred] == reg) {
                            extended = true;
                            self(self, pred, depth + 1);
                        }
                    }
                }
                if (extended) {
                    for (std::uint32_t pred : preds[u]) {
                        if (def[pred] != reg) keep_bk[pred] = reg;
                    }
                } else {
                    keep_bk[u] = reg;
                }
            };
            walk(walk, q0, 0);
        }
    }
    name = std::format("vu0_{:016X}", p.key);
    std::string o = std::format("void {}(Vu0Regs &r, std::uint8_t *mem) {{\n", name) +
        "    FlagPipe fl;\n    fl.start(r);\n    bool pend = false, pendj = false, ending = false;\n"
        "    std::uint32_t jpc = 0, steps = 0;\n    (void)pend;\n    (void)pendj;\n    (void)ending;\n    (void)jpc;\n";
    std::string restore;
    const auto reg_snapshot_at = o.size();
    std::array<bool, 32> rollback_vf{};
    if (dyn) {
        unsigned bytes = 0;
        std::string save;
        // Each store writes the selected 32-bit lanes only; adjacent
        // lanes still share one memcpy, including across qword boundaries.
        const auto written = [&](unsigned word) {
            return lane(rollback_lanes[word / 4], word % 4);
        };
        constexpr unsigned word_bytes = sizeof(std::uint32_t);
        const auto words = rollback_lanes.size() * 4;
        for (unsigned first = 0; first < words;) {
            if (!written(first)) { ++first; continue; }
            unsigned end = first + 1;
            while (end < words && written(end)) ++end;
            const unsigned extent = word_bytes * (end - first);
            save += std::format("    std::memcpy(saved_mem + {}, mem + {}, {});\n", bytes, word_bytes * first, extent);
            restore += std::format("    std::memcpy(mem + {}, saved_mem + {}, {});\n", word_bytes * first, bytes, extent);
            bytes += extent;
            first = end;
        }
        if (bytes) o += std::format("    std::uint8_t saved_mem[{}];\n", bytes) + save;
    }
    if (!delay.empty()) o += "    std::uint16_t bk = 0, next_bk = 0;\n    unsigned bi = 0;\n    (void)bk;\n    (void)next_bk;\n    (void)bi;\n";
    // An instruction whose stall depends on the path that led to it reads the pipeline state index `st` the edges set.
    const auto list = [](const std::vector<std::uint8_t> &v) {
        std::string text;
        for (std::uint8_t x : v) text += std::format("{}{}", text.empty() ? "" : ", ", x);
        return text;
    };
    if (plan.any_tracked) {
        o += std::format("    unsigned st = {}u;\n", plan.start);
        for (std::uint32_t pc : pcs)
            if (plan.tracked[pc >> 3]) o += std::format("    static constexpr std::uint8_t ks_{:04X}[] = {{{}}};\n", pc, list(plan.by_state[pc >> 3]));
        for (const auto &e : plan.edges)
            if (plan.tracked[e.from >> 3]) o += std::format("    static constexpr std::uint8_t ke_{:04X}_{:04X}[] = {{{}}};\n", e.from, e.to, list(e.next));
    }
    o += std::format("    goto {};\n", label(p.entry & kMask));
    ps2::vu::QBranchIndex q_branches;
    bool q_branches_ready=false;
    const auto q_predecessors=[&]() -> const ps2::vu::QBranchIndex & {
        if(!q_branches_ready) {
            q_branches.rebuild(p.code.data(),kMask);
            q_branches_ready=true;
        }
        return q_branches;
    };
    for (std::uint32_t pc : pcs) {
        const std::uint32_t lo = word(p.code, pc), hi = word(p.code, pc + 4);
        const Upper u = upper(hi);
        const Lower &l = lowers[pc];
        if (dyn) {
            if (u.target > 0 && u.target < kAcc && u.mask) rollback_vf[u.target] = true;
            if (!(hi & 0x80000000u) && l.writes > 0 && ((lo >> 21) & 15u))
                rollback_vf[l.writes] = true;
        }
        std::string body;
        if (const auto kb = keep_bk.find(pc); kb != keep_bk.end()) body += std::format("next_bk = r.vi[{}]; ", kb->second);
        body += u.pre;
        std::string lcode = l.code;
        if (const auto d = delay.find(pc); d != delay.end()) {
            for (int reg = 1; reg < 16; ++reg) {
                if (d->second == 2) replace_all(lcode, std::format("r.vi[{}]", reg), std::format("(bi == {} ? bk : r.vi[{}])", reg, reg));
                else if (reg == def[(pc - 8u) & kMask]) replace_all(lcode, std::format("r.vi[{}]", reg), "bk");
            }
        }
        if (hi & 0x80000000u) body += std::format("r.i = {}u; ", lo);
        else body += lcode;
        if (keep_bk.count(pc)) body += "bk = next_bk; ";
        if (set_bi.count(pc)) body += std::format("bi = {}u; ", std::max(def[pc], 0));
        body += u.post;
        if (!(hi & 0x80000000u) && l.supported) body += l.after_upper;
        std::string stop;
        {
            stop = std::format("if (steps >= 1000000u) {{ std::fprintf(stderr, \"[vu0] program at 0x{:04X} did not end\\n\"); return; }} ", p.entry);
            stop += "if (!(steps & 255u) && vu::stopped()) return; ++steps; ";
        }
        const unsigned stall = plan.stall[pc >> 3];
        if (plan.tracked[pc >> 3]) o += std::format("{}: {{ {}fl.t += 1u + ks_{:04X}[st]; ", label(pc), stop, pc);
        else if (stall) o += std::format("{}: {{ {}fl.t += {}u; ", label(pc), stop, 1 + stall);
        else o += std::format("{}: {{ {}++fl.t; ", label(pc), stop);
        if (any_q && ps2::vu::reads_q(hi)) {
            const ps2::vu::QRead kind = ps2::vu::q_read_kind_with_branches(p.code.data(),kMask,pc,q_predecessors);
            if (kind == ps2::vu::kQNew) o += "fl.flush_q(r); ";
            else if (kind == ps2::vu::kQDynamic) o += "fl.sync_q(r); ";
        }
        o += body;
        if (hi & 0x40000000u) o += "ending = true; ";
        o += "}\n";
        const auto edge = [&](std::uint32_t to) -> std::string {
            const auto *e = plan.edge(pc, to);
            if (!e) return {};
            if (plan.tracked[pc >> 3]) return std::format("st = ke_{:04X}_{:04X}[st]; ", pc, to);
            return std::format("st = {}u; ", e->next[0]);
        };
        const std::uint32_t prev = (pc - 8u) & kMask;
        if (in.count(prev)) {
            const Lower &pl = lowers[prev];
            const std::uint32_t phi = word(p.code, prev + 4);
            if (phi & 0x40000000u) {
                const std::string after = std::format("{}u", (pc + 8u) & kMask);
                const std::string tpc = pl.branch ? std::format("pend ? {}u : {}", pl.target & kMask, after) : pl.jump ? "pendj ? jpc : " + after : after;
                o += std::format("    if (ending) {{ r.tpc = {}; return; }}\n", tpc);
            }
            if (pl.branch) o += std::format("    if (pend) {{ pend = false; {}goto {}; }}\n", edge(pl.target & kMask), label(pl.target));
            if (pl.jump && dyn) {
                // a call or a return (vu0_calls above): the targets this function knows, else the whole program in the interpreter
                o += "    if (pendj) {\n        pendj = false;\n        switch (jpc) {\n";
                for (std::uint32_t t : calls.returns) o += std::format("        case {}u: {}goto {};\n", t, edge(t), label(t));
                for (const auto &[t, key] : calls.subs)
                    o += std::format("        case {}u: if (vu::vu0_key({}u) == 0x{:016X}ull) {{ {}goto {}; }} break;\n", t, t, key, edge(t), label(t));
                o += "        default: break;\n        }\n        goto bail;\n    }\n";
            } else if (pl.jump) {
                o += "    if (pendj) { pendj = false; goto dispatch; }\n";
            }
        }
        const std::uint32_t next = (pc + 8u) & kMask;
        if (!in.count(next)) o += std::format("    vu::interpret({}u);\n    return;\n", next);
        else if (const std::string e = edge(next); !e.empty()) o += "    " + e + "\n";
    }
    if (dyn) {
        // AOT writes only the VF targets emitted above, including merged
        // callees. Keep ACC, VI and scalar registers conservatively whole.
        std::string save_vf, restore_vf;
        for (unsigned first = 1; first < rollback_vf.size();) {
            if (!rollback_vf[first]) { ++first; continue; }
            auto end = first + 1;
            while (end < rollback_vf.size() && rollback_vf[end]) ++end;
            save_vf += std::format("    Reg128 saved_vf_{0}[{1}];\n"
                                   "    std::memcpy(saved_vf_{0}, r.vf + {0}, sizeof saved_vf_{0});\n",
                                   first, end - first);
            restore_vf += std::format("    std::memcpy(r.vf + {0}, saved_vf_{0}, sizeof saved_vf_{0});\n", first);
            first = end;
        }
        o.insert(reg_snapshot_at, "    constexpr auto tail_start = offsetof(Vu0Regs, acc);\n"
                                  "    auto *tail = reinterpret_cast<std::uint8_t *>(&r) + tail_start;\n"
                                  "    std::uint8_t saved_tail[sizeof(Vu0Regs) - tail_start];\n"
                                  "    std::memcpy(saved_tail, tail, sizeof saved_tail);\n" + save_vf);
        o += std::format("bail:\n    std::memcpy(tail, saved_tail, sizeof saved_tail);\n"
                         "{}{}    vu::vu0_restart({}u);\n    return;\n",
                         restore_vf, restore, p.entry & kMask);
    }
    o += "dispatch:\n    vu::interpret(jpc);\n    return;\n}\n\n";
    if (any_q) {
        replace_all(o, "vu::interpret(", "fl.flush_q(r); vu::interpret(");
        replace_all(o, "r.tpc = ", "fl.flush_q(r); r.tpc = ");
    }
    return o;
}

}

namespace ps2::vurecomp {

Result generate_files(std::vector<Input> inputs, const fs::path &out_dir, std::size_t per_file) {
    std::vector<Program> programs;
    std::set<std::uint64_t> recorded_keys;
    for (Input &in : inputs) {
        Program p{in.key, in.entry, std::move(in.code), in.order};
        if (p.entry > kMask || (p.entry & 7u) || p.code.size() != kMask + 1u) {
            std::fprintf(stderr, "vu0 %016llX at %04X: invalid input, skipped\n", static_cast<unsigned long long>(p.key), p.entry);
            continue;
        }
        const auto pcs = ps2::vu::reachable(p.code.data(), kMask, p.entry);
        if (ps2::vu::program_key(p.code.data(), pcs, p.entry) != p.key) {
            std::fprintf(stderr, "%016llX_%04X: key mismatch, skipped\n", static_cast<unsigned long long>(p.key), p.entry);
            continue;
        }
        if (ps2::vu::branch_in_delay_slot(p.code.data(), kMask, p.entry)) continue;
        if (recorded_keys.emplace(p.key).second) programs.push_back(std::move(p));
    }
    const std::size_t recorded = programs.size();
    // A tool run gives every input the time it was recorded: the files are then made so that a later recording changes the last files only
    // (below). Without a time (live compiling, the tests) the programs are sorted by key as before.
    const bool recorded_order = std::any_of(programs.begin(), programs.end(), [](const Program &p) { return p.order != 0; });
    if (recorded_order) {
        std::vector<std::size_t> by_time(recorded);
        for (std::size_t i = 0; i < recorded; ++i) by_time[i] = i;
        std::sort(by_time.begin(), by_time.end(), [&](std::size_t a, std::size_t b) {
            return programs[a].order != programs[b].order ? programs[a].order < programs[b].order : programs[a].key < programs[b].key;
        });
        for (std::size_t rank = 0; rank < recorded; ++rank) programs[by_time[rank]].root = rank;
    }
    if (recorded_order) {
        // Stable input recording order keeps earlier output files reusable.
        std::sort(programs.begin(), programs.end(), [](const Program &a, const Program &b) {
            if (a.root != b.root) return a.root < b.root;
            return a.key < b.key;
        });
        for (Program &p : programs) p.group = p.root / per_file;
    } else {
        std::sort(programs.begin(), programs.end(), [](const Program &a, const Program &b) { return a.key < b.key; });
    }
    fs::create_directories(out_dir);
    std::vector<std::string> names, bodies;
    // the recorded VU0 programs, as candidates for the subroutines a VU0 program calls (vu0_calls); a copy, as the loop below moves them
    const auto vu0_peers = programs;
    for (std::size_t i = 0; i < programs.size(); ++i) {
        std::string name, body = generate(programs[i], name, &vu0_peers);
        if (name.empty()) {
            std::fprintf(stderr, "vu0 %016llX at %04X: unsupported control flow or pipeline plan; using interpreter\n", static_cast<unsigned long long>(programs[i].key), programs[i].entry);
            continue;
        }
        if (names.size() != i) programs[names.size()] = std::move(programs[i]);
        names.push_back(std::move(name));
        bodies.push_back(std::move(body));
    }
    Result result;
    result.skipped = programs.size() - names.size();
    programs.resize(names.size());
    if (!recorded_order)
        for (std::size_t i = 0; i < programs.size(); ++i) programs[i].group = i / per_file;
    // A file is written only when its text is not what the folder holds: build tools (ninja) go by time stamps, so a file written again
    // with the same text would be compiled again. The files that a run no longer makes are removed.
    std::set<std::string> written;
    const auto put = [&](const std::string &file, const std::string &text) {
        written.insert(file);
        const fs::path path = out_dir / file;
        std::string before;
        if (std::ifstream in(path, std::ios::binary); in) before.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if (before != text || !fs::exists(path)) std::ofstream(path, std::ios::binary) << text;
    };
    std::map<std::size_t, std::string> files;
    for (std::size_t i = 0; i < programs.size(); ++i) files[programs[i].group] += bodies[i];
    for (const auto &[group, bodies_text] : files) {
        std::string text = "#include \"ps2/vu_ops.hpp\"\n";
        if (bodies_text.find("offsetof(Vu0Regs, acc)") != std::string::npos) text += "#include <cstddef>\n";
        text += "#include <cstdio>\n\nnamespace gen {\n\nusing namespace ps2;\nusing namespace ps2::vuops;\n\n";
        text += bodies_text;
        text += "}\n";
        put(std::format("vu0_{:03}.cpp", group), text);
    }
    std::string table = "#include \"ps2/vu_ops.hpp\"\n\nnamespace gen {\n";
    for (const auto &n : names) table += std::format("void {}(ps2::Vu0Regs &r, std::uint8_t *mem);\n", n);
    table += "\nconst ps2::vu::Program kVuPrograms[] = {\n";
    for (std::size_t i = 0; i < programs.size(); ++i) table += std::format("    {{0x{:016X}ull, {}}},\n", programs[i].key, names[i]);
    if (programs.empty()) table += "    {0, nullptr},\n";
    table += "};\n\n}\n\n";
    table += std::format("void register_generated_vu0() {{ ps2::vu::register_programs(gen::kVuPrograms, {}u); }}\n", programs.size());
    put("vu0_table.cpp", table);
    for (const auto &e : fs::directory_iterator(out_dir)) {
        const std::string name = ps2::os::utf8(e.path().filename());
        if (e.is_regular_file() && e.path().extension() == ".cpp" &&
            ((name.rfind("vu0_", 0) == 0 && !written.count(name)) || name.rfind("vu1_", 0) == 0)) fs::remove(e.path());
    }
    result.programs = programs.size();
    for (const Program &p : programs) result.keys.push_back(p.key);
    return result;
}

}  // namespace ps2::vurecomp


