#include "at1_pointer.hpp"
#include <cmath>
#include <limits>

namespace ps2::at1_pointer {
namespace {
constexpr std::uint32_t ram_size = 32u * 1024u * 1024u;
constexpr std::uint32_t choice_template = 0x73b2e0;
bool span_ok(std::span<const std::uint8_t> ram, std::uint64_t a, unsigned n) {
    return a != 0 && a <= ram_size && n <= ram_size - a && a + n <= ram.size();
}
bool u16(std::span<const std::uint8_t> r, std::uint64_t a, unsigned &v) {
    if (!span_ok(r, a, 2)) return false;
    v = r[a] | (unsigned(r[a + 1]) << 8); return true;
}
bool u32(std::span<const std::uint8_t> r, std::uint64_t a, std::uint32_t &v) {
    if (!span_ok(r, a, 4)) return false;
    v = r[a] | (std::uint32_t(r[a + 1]) << 8) |
        (std::uint32_t(r[a + 2]) << 16) | (std::uint32_t(r[a + 3]) << 24); return true;
}
bool eq16(std::span<const std::uint8_t> r, std::uint64_t a, unsigned expected) {
    unsigned v; return u16(r, a, v) && v == expected;
}
bool eq32(std::span<const std::uint8_t> r, std::uint64_t a, std::uint32_t expected) {
    std::uint32_t v; return u32(r, a, v) && v == expected;
}
bool viewport_ok(Viewport v) {
    return v.revision && std::isfinite(v.left) && std::isfinite(v.top) &&
        std::isfinite(v.width) && std::isfinite(v.height) && v.width > 0 && v.height > 0 &&
        std::isfinite(v.left + v.width) && std::isfinite(v.top + v.height);
}
bool same(Rect a, Rect b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}
// This is the narrow, fully visible, settled EVD layout, NOT generic menu discovery.
bool layout(std::span<const std::uint8_t> r, Binding b, Rect bounds, Snapshot &s) {
    const std::uint64_t d = b.descriptor, m = d + 0x53f0;
    if (!b.generation || b.group < 0 || !span_ok(r, d, 0x5abc)) return false;
    unsigned groups;
    if (!u16(r, d + 0x330, groups) || b.group >= int(groups) || b.group >= 20) return false;
    if (r[d + 1110] != 1 || !eq32(r, m, choice_template) ||
        !eq32(r, m + 16, 4) || !eq32(r, m + 24, std::uint32_t(d + 0x5828)) ||
        !eq32(r, m + 1076, 0x3f800000) || r[m + 1070] != 128) return false;
    std::uint32_t count, x, y;
    unsigned flags;
    if (!u32(r, m + 12, count) || count < 1 || count > 9 ||
        !u32(r, m + 4, x) || x > 640 || !u32(r, m + 8, y) || y > 448 ||
        !u16(r, m + 1064, flags) || (flags & 0x300) != 0x300 ||
        !eq16(r, m + 1052, count) || !eq16(r, m + 1054, 1) ||
        !eq16(r, m + 1056, 0)) return false;
    unsigned selected;
    if (!u16(r, m + 1058, selected) || selected >= count) return false;
    // Source 11dc80 uses inclusive x+width, y+height. Row pitch is bottom-top+1.
    if (bounds.left != 0 || bounds.top != 0 || bounds.right <= 1 || bounds.right > 641 ||
        bounds.bottom != 26) return false;
    const unsigned width = unsigned(bounds.right - 1);
    // Template is mutable shared guest data; do not trust an old stack rect after reuse.
    constexpr std::array<std::uint32_t, 3> sprites{0x412270, 0x4122c0, 0x412220};
    for (unsigned i = 0; i != 3; ++i) {
        const auto a = choice_template + i * 48;
        if (!eq32(r, a, sprites[i]) || !eq16(r, a + 4, 0) || !eq16(r, a + 6, 0) || !eq16(r, a + 12, 25) ||
            !eq32(r, a + 16, width) || !eq32(r, a + 20, i == 2 ? 23 : 25)) return false;
    }
    if (!eq32(r, choice_template + 3 * 48, 0x411100) ||
        !eq16(r, choice_template + 3 * 48 + 4, 10) ||
        !eq16(r, choice_template + 3 * 48 + 6, 2) ||
        !eq16(r, choice_template + 3 * 48 + 12, 15) ||
        !eq32(r, choice_template + 4 * 48, 0)) return false;
    if (std::uint64_t(x) + bounds.right > 640 || std::uint64_t(y) + count * 26 > 448) return false;
    const auto strings = d + 16 + std::uint64_t(b.group) * 40;
    if (!eq32(r, strings + count * 4, 0)) return false;
    s.binding = b; s.menu = std::uint32_t(m); s.native_bounds = bounds;
    s.count = int(count); s.selected = int(selected);
    for (unsigned i = 0; i != count; ++i) {
        const auto item = d + 0x5828 + i * 32;
        std::uint32_t source;
        if (!u32(r, strings + i * 4, source) || !span_ok(r, source, 2) ||
            !eq16(r, d + 0x5aa8 + i * 2, i) || !eq16(r, item, 3) ||
            !eq16(r, item + 2, 3) || !eq32(r, item + 4, source)) return false;
        // Original setup gives every row the same three frame widths.
        for (unsigned k = 1; k <= 3; ++k)
            if (!eq16(r, item + k * 8, k == 3 ? 2 : k - 1) ||
                !eq16(r, item + k * 8 + 2, 1) || !eq32(r, item + k * 8 + 4, width)) return false;
        const unsigned bits = r[m + 28 + i];
        s.items[i] = {{int(x), int(y + i * 26), int(x) + bounds.right,
                       int(y + (i + 1) * 26)}, source, bool(bits & 1), bool(bits & 2)};
    }
    return true;
}
int hit(Event e, const Snapshot &s) {
    if (!std::isfinite(e.x) || !std::isfinite(e.y) || !viewport_ok(s.viewport)) return -1;
    const double x = (e.x - s.viewport.left) / s.viewport.width * 640;
    const double y = (e.y - s.viewport.top) / s.viewport.height * 448;
    if (!(x >= 0 && x < 640 && y >= 0 && y < 448)) return -1;
    for (int i = 0; i != s.count; ++i) {
        const auto b = s.items[i].rect;
        if (x >= b.left && x < b.right && y >= b.top && y < b.bottom) return i;
    }
    return -1;
}
}
Bridge::Bridge(std::string_view hash) : enabled_(hash == retail_sha256) {}
void Bridge::cancel() { armed_ = {}; armed_item_ = -1; armed_viewport_ = 0; }
bool Bridge::capture(std::span<const std::uint8_t> r, Binding b,
                     DrawCapture draw, Viewport v, Snapshot &out) const {
    out = {}; // never leave an older clickable snapshot on refusal
    if (!enabled_ || draw.pc != 0x2bee10 || !draw.frame || !viewport_ok(v) ||
        std::uint64_t(b.descriptor) + 0x53f0 != draw.menu) return false;
    unsigned a, c, d, e;
    const std::uint64_t sp = draw.stack;
    if (!u16(r, sp, a) || !u16(r, sp + 2, c) || !u16(r, sp + 4, d) || !u16(r, sp + 6, e)) return false;
    Snapshot result;
    const Rect bounds{int(std::int16_t(a)), int(std::int16_t(c)),
                      int(std::int16_t(d)) + 1, int(std::int16_t(e)) + 1};
    if (!layout(r, b, bounds, result)) return false;
    result.frame = draw.frame; result.viewport = v; out = result; return true;
}
Action Bridge::handle(Event e, const Snapshot &s, Binding live,
                      std::span<std::uint8_t> r, std::uint32_t selector) {
    if (e.kind == EventKind::cancel) { cancel(); return {}; }
    Snapshot now;
    if (!enabled_ || !(live == s.binding) || e.frame != s.frame ||
        e.viewport_revision != s.viewport.revision || selector != s.menu + 28 ||
        !layout(r, live, s.native_bounds, now) || now.count != s.count) { cancel(); return {}; }
    for (int i = 0; i != s.count; ++i)
        if (!same(now.items[i].rect, s.items[i].rect) || now.items[i].source != s.items[i].source ||
            now.items[i].selectable != s.items[i].selectable ||
            now.items[i].confirmable != s.items[i].confirmable) { cancel(); return {}; }
    const int i = hit(e, s);
    if (i < 0 || !now.items[i].selectable) { cancel(); return {}; }
    bool confirm = false;
    if (e.kind == EventKind::primary_down) {
        // Repeated down is not a new click and must not re-arm after a transition.
        if (armed_item_ != -1) { cancel(); return {}; }
        armed_ = live; armed_item_ = i; armed_viewport_ = s.viewport.revision;
    } else if (e.kind == EventKind::primary_up) {
        confirm = armed_ == live && armed_item_ == i && armed_viewport_ == s.viewport.revision &&
                  now.items[i].confirmable;
        cancel();
        if (!confirm) return {};
    }
    const auto address = s.menu + 1058;
    r[address] = std::uint8_t(i); r[address + 1] = 0; // exact native current row, NOT result/VM
    return {confirm ? ActionKind::confirm : ActionKind::focus, i, selector,
            address, confirm ? 0x2000u : 0u};
}
} // namespace ps2::at1_pointer
