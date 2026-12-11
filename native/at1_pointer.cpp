#include "at1_pointer.hpp"

namespace ps2::at1_pointer {
namespace {
constexpr std::uint32_t choice_template = 0x73b2e0;
// This is the narrow, fully visible, settled EVD layout, NOT generic menu discovery.
bool layout(::at1::source_ui::SourceRamView r, Binding b, Rect bounds, Snapshot &s) {
    const std::uint64_t d = b.descriptor, m = d + 0x53f0;
    if (!b.generation || b.group < 0 || !r.range(d, 0x5abc)) return false;
    unsigned groups;
    if (!r.read_u16(d + 0x330, groups) || b.group >= int(groups) || b.group >= 20) return false;
    if (r[d + 1110] != 1 || !r.eq32(m, choice_template) ||
        !r.eq32(m + 16, 4) || !r.eq32(m + 24, std::uint32_t(d + 0x5828)) ||
        !r.eq32(m + 1076, 0x3f800000) || r[m + 1070] != 128) return false;
    std::uint32_t count, x, y;
    unsigned flags;
    if (!r.read_u32(m + 12, count) || count < 1 || count > 9 ||
        !r.read_u32(m + 4, x) || x > 640 || !r.read_u32(m + 8, y) || y > 448 ||
        !r.read_u16(m + 1064, flags) || (flags & 0x300) != 0x300 ||
        !r.eq16(m + 1052, count) || !r.eq16(m + 1054, 1) ||
        !r.eq16(m + 1056, 0)) return false;
    unsigned selected;
    if (!r.read_u16(m + 1058, selected) || selected >= count) return false;
    // Source 11dc80 uses inclusive x+width, y+height. Row pitch is bottom-top+1.
    if (bounds.left != 0 || bounds.top != 0 || bounds.right <= 1 || bounds.right > 641 ||
        bounds.bottom != 26) return false;
    const unsigned width = unsigned(bounds.right - 1);
    // Template is mutable shared guest data; do not trust an old stack rect after reuse.
    if (!row_template(r,choice_template,width)) return false;
    if (std::uint64_t(x) + bounds.right > 640 || std::uint64_t(y) + count * 26 > 448) return false;
    const auto strings = d + 16 + std::uint64_t(b.group) * 40;
    if (!r.eq32(strings + count * 4, 0)) return false;
    s.binding = b; s.menu = std::uint32_t(m); s.native_bounds = bounds;
    s.count = int(count); s.selected = int(selected);
    for (unsigned i = 0; i != count; ++i) {
        const auto item = d + 0x5828 + i * 32;
        std::uint32_t source;
        if (!r.read_u32(strings + i * 4, source) || !r.range(source, 2) ||
            !r.eq16(d + 0x5aa8 + i * 2, i) || !r.eq16(item, 3) ||
            !r.eq16(item + 2, 3) || !r.eq32(item + 4, source)) return false;
        // Original setup gives every row the same three frame widths.
        for (unsigned k = 1; k <= 3; ++k)
            if (!r.eq16(item + k * 8, k == 3 ? 2 : k - 1) ||
                !r.eq16(item + k * 8 + 2, 1) || !r.eq32(item + k * 8 + 4, width)) return false;
        const unsigned bits = r[m + 28 + i];
        s.items[i] = {{int(x), int(y + i * 26), int(x) + bounds.right,
                       int(y + (i + 1) * 26)}, source, bool(bits & 1), bool(bits & 2)};
    }
    return true;
}
}
Bridge::Bridge(std::string_view hash) : enabled_(hash == retail_sha256) {}
void Bridge::cancel() { armed_item_ = -1; }
bool Bridge::capture(::at1::source_ui::SourceRamView r, Binding b,
                     DrawCapture draw, Viewport v, Snapshot &out) const {
    out = {}; // never leave an older clickable snapshot on refusal
    if (!enabled_ || draw.pc != 0x2bee10 || !draw.frame || !::at1::ui_coordinates::source::valid(v) ||
        std::uint64_t(b.descriptor) + 0x53f0 != draw.menu) return false;
    Snapshot result;
    Rect bounds;
    if (!row_bounds(r,draw.stack,bounds) || !layout(r,b,bounds,result)) return false;
    result.frame = draw.frame; result.viewport = v; out = result; return true;
}
Action Bridge::handle(Event e, const Snapshot &s, Binding live,
                      ::at1::source_ui::WritableSourceRamView r, std::uint32_t selector) {
    if (e.kind == EventKind::cancel) { cancel(); return {}; }
    Snapshot now;
    if (!enabled_ || live!=s.binding || !s.frame || e.frame!=s.frame ||
        e.viewport_revision!=s.viewport.revision || selector!=s.menu+28 ||
        !layout(r,live,s.native_bounds,now)) { cancel(); return {}; }
    now.viewport=s.viewport;
    if (!same_surface(now,s)) { cancel(); return {}; }
    const int i=hit_row(e,s);
    if (i < 0 || !now.items[i].selectable) { cancel(); return {}; }
    bool confirm = false;
    if (e.kind == EventKind::primary_down) {
        // Repeated down is not a new click and must not re-arm after a transition.
        if (armed_item_ != -1) { cancel(); return {}; }
        armed_=s;
        armed_item_=i;
    } else if (e.kind == EventKind::primary_up) {
        confirm = armed_item_==i && same_surface(armed_,s) && now.items[i].confirmable;
        cancel();
        if (!confirm) return {};
    }
    const auto address = s.menu + 1058;
    if (now.selected!=i) r.store_u16(address, static_cast<std::uint16_t>(i)); // exact native current row, NOT result/VM
    return {confirm ? ActionKind::confirm : ActionKind::focus, i, selector,
            address, confirm ? 0x2000u : 0u};
}
} // namespace ps2::at1_pointer
