#include "at1_system_menu.hpp"
#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include "desktop_pointer.hpp"
#include "at1_input_prompts.hpp"
#include "at1_pc_layout.hpp"
#include <cstddef>
#include <cstdlib>
#include <cstdio>
#include <mutex>
#include <stdexcept>
#include <string>
#ifdef _WIN32
#include "at1_font_raster.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace at1::system_menu {
Prepared prepare(const Layout &layout, const Values &values) {
    Prepared result{};
    for (std::size_t i = 0; i < result.visibility.size(); ++i)
        result.visibility[i] = i == values.selected ? 0 : 0xffff;
    result.choices = values.choices;
    result.levels = values.levels;
    for (std::size_t i = 0; i < result.fills.size(); ++i) {
        result.fills[i] = values.levels[i] * layout.extent / layout.divisor;
        result.knobs[i] = static_cast<std::uint16_t>(
            values.origins[i] + result.fills[i] + layout.knob_bias);
    }
    result.mode = values.mode;
    return result;
}
}

namespace ps2::at1_system_menu {
namespace {
bool span(std::uint32_t address, std::uint32_t bytes) {
    return address < kRamSize && bytes <= kRamSize - address;
}
template <class T> T read(std::uint32_t address) {
    return ps2::load<T>(PS2_RAM + address);
}
template <class T> void write(std::uint32_t address, T value) {
    ps2::store(PS2_RAM + address, value);
}
bool overlap(std::uint32_t a, std::uint32_t na, std::uint32_t b, std::uint32_t nb) {
    return a < b + nb && b < a + na;
}
}

bool prepare(Cpu &c, const Binding &binding) {
    const auto &layout = binding.layout;
    const auto owner = c.r[4].w[0];
    // The original function can yield inside its six-row loop. Do not steal
    // that scheduling boundary, or bypass a debugger's watched stores.
    if (g_watch_on || c.budget < 0 ||
        std::uint32_t(c.budget) < binding.instruction_budget ||
        c.r[4].d[0] != owner || (owner & 15u) ||
        c.r[31].d[0] != binding.continuation ||
        c.r[28].d[0] != binding.global_pointer ||
        c.r[29].d[0] + binding.caller_stack_bytes != owner ||
        !span(owner, binding.owner_bytes) ||
        binding.selected_offset + 2u > binding.owner_bytes ||
        !span(binding.widgets, binding.widget_bytes) || !span(binding.settings, 6) ||
        !span(binding.selection_table, 24) || !span(binding.arrow_table, 24) ||
        !layout.divisor || layout.extent > 65535 ||
        overlap(owner, binding.owner_bytes, binding.widgets, binding.widget_bytes) ||
        overlap(binding.settings, 6, binding.widgets, binding.widget_bytes) ||
        read<std::uint32_t>(owner) != binding.widgets)
        return false;

    const auto selected = read<std::uint16_t>(owner + binding.selected_offset);
    if (selected >= layout.selection.size()) return false;
    at1::system_menu::Values values{};
    values.selected = selected;
    // These tables belong to the original menu. A modified table is a different
    // contract; retain its original AOT behavior instead of using stale indices.
    for (std::size_t i = 0; i < layout.selection.size(); ++i) {
        if (read<std::uint32_t>(binding.selection_table + 4u * i) != layout.selection[i] ||
            read<std::uint32_t>(binding.arrow_table + 4u * i) != layout.arrows[i])
            return false;
    }
    for (std::size_t i = 0; i < values.choices.size(); ++i) {
        const auto choice = read<std::uint8_t>(binding.settings + i);
        if (choice > 1 || !span(binding.choice_tables[i], 8)) return false;
        for (std::uint32_t j = 0; j < 2; ++j)
            if (read<std::uint32_t>(binding.choice_tables[i] + j * 4) != binding.choice_sources[i][j])
                return false;
        values.choices[i] = binding.choice_sources[i][choice];
    }
    for (std::size_t i = 0; i < values.levels.size(); ++i) {
        values.levels[i] = read<std::uint8_t>(binding.settings + layout.meters[i].setting);
        if (values.levels[i] > layout.divisor) return false;
        values.origins[i] = read<std::uint16_t>(binding.widgets + layout.meters[i].origin_offset);
    }
    values.mode = read<std::uint8_t>(binding.settings + 5);
    if (values.mode > 2) return false;
    const auto result = at1::system_menu::prepare(layout, values);

    // Admission gives a normal RAM view, so native work needs no MMIO dispatch.
    // All admission checks finish before the first write. Only original widget
    // fields are changed; the source settings, input and save bytes stay intact.
    for (std::size_t i = 0; i < result.visibility.size(); ++i) {
        write<std::uint16_t>(binding.widgets + layout.selection[i] * layout.stride + layout.visibility_offset,
             result.visibility[i]);
        write<std::uint16_t>(binding.widgets + layout.arrows[i] * layout.stride + layout.visibility_offset,
             result.visibility[i]);
        write<std::uint16_t>(binding.widgets + (layout.arrows[i] + 1u) * layout.stride + layout.visibility_offset,
             result.visibility[i]);
    }
    for (std::size_t i = 0; i < result.choices.size(); ++i)
        write<std::uint32_t>(binding.widgets + layout.choices[i], result.choices[i]);
    for (std::size_t i = 0; i < result.fills.size(); ++i) {
        const auto &meter = layout.meters[i];
        write<std::uint32_t>(binding.widgets + meter.baseline_offset, meter.baseline);
        write<std::uint32_t>(binding.widgets + meter.fill_offset, result.fills[i]);
        write<std::uint16_t>(binding.widgets + meter.knob_offset, result.knobs[i]);
        write<std::uint32_t>(binding.widgets + meter.value_offset, result.levels[i]);
    }
    for (auto offset : layout.modes) write<std::uint16_t>(binding.widgets + offset, result.mode);

    // Compatibility boundary: match even caller-saved registers and HI/LO,
    // preserving upper 64-bit lanes and the exact original instruction charge.
    c.r[3].sd[0] = binding.selection_table;
    c.r[5].sd[0] = binding.arrow_table;
    c.r[6].sd[0] = binding.selection_table;
    c.r[7].sd[0] = binding.arrow_table;
    c.r[8].sd[0] = binding.settings;
    c.r[9].sd[0] = layout.stride;
    c.r[10].sd[0] = layout.stride;
    c.r[11].sd[0] = binding.widgets;
    c.r[12].sd[0] = layout.extent;
    c.r[13].sd[0] = layout.divisor;
    c.r[14].sd[0] = result.fills.back();
    c.r[15].sd[0] = result.mode;
    c.lo.sd[0] = result.fills.back();
    c.hi.sd[0] = values.levels.back() * layout.extent % layout.divisor;
    c.budget -= static_cast<std::int32_t>(binding.instruction_budget);
    c.pc = binding.continuation;
    return true;
}
}

// The page owns only an extension of the original wrapper's guest stack. There
// is no global template edit, guest heap reservation, host-rendered overlay, or
// untracked pointer that survives a guest save-state restore.
namespace ps2::at1_system_menu {
namespace {
struct PcSettingsText {
    ::at1::pc_settings_text::Catalog catalog;
    ::at1::native_ui::Raster bitmap;
};
std::shared_ptr<const PcSettingsText> pc_settings_text;
constexpr std::uint32_t extra_bytes = 6144, magic = 0x31504353;
constexpr std::uint32_t root_offset = 64, widget_bytes = 48, string_bytes = 128;
// Keep the parent and its existing string slots at their serialized offsets.
// The child list is private, and rebuilt on entry (including after host reset).
constexpr std::uint32_t strings_offset = root_offset + (49 + 11) * widget_bytes;
constexpr std::uint32_t child_offset = strings_offset + 10 * string_bytes;
constexpr unsigned rows = ::at1::pc_settings::row_count, plates = rows + 1;
constexpr unsigned highlight_slot = plates, bezel_slot = highlight_slot + 1;
constexpr unsigned arrow_slot = bezel_slot + plates, text_slot = arrow_slot + 2;
constexpr std::uint32_t child_text_offset = child_offset + text_slot * widget_bytes;
constexpr unsigned text_lines = rows + 2;
constexpr unsigned line_glyphs = 30, glyph_pixels = 14;
constexpr unsigned compact_glyph_pixels = 10;
struct Plate { std::uint16_t x, y, width, height; };
constexpr Plate row_plate(unsigned row) {
    return {std::uint16_t(56 + 6 * row), std::uint16_t(27 + 29 * row), 322, 26};
}
constexpr Plate help_plate{96, 235, 322, 30};
// Compose the wide child in displayed GS pixels, not in the retail 4:3
// safe area. Keep the city artwork to the left and align both columns and
// the help strip to one panel. The original owner still supplies its origin.
constexpr int wide_left = 43, wide_width = 352, wide_inset = 16;
constexpr Plate child_plate(unsigned i, bool wide) {
    auto p = i == rows ? help_plate : row_plate(i);
    if (wide) { p.x = wide_left; p.width = wide_width; }
    return p;
}
// Invert only the column anchors. The glyph packet's existing 3/4 X sampling
// still preserves the physical aspect of the 14px font at 16:9.
constexpr int wide_text_left(int origin) { return (4*(origin+wide_left+wide_inset)-320+2)/3; }
constexpr int wide_text_right(int origin) { return (4*(origin+wide_left+wide_width-wide_inset)-320)/3; }
static_assert((wide_width-2*wide_inset)*4/3 <= 432);

constexpr int aspect_width(int width) { return (3*width+2)/4; }
constexpr int arrow_width = 16, arrow_height = 20, wide_arrow_gap = 4;
constexpr Plate child_arrow(Plate p, bool right, bool wide) {
    const int w = wide ? aspect_width(arrow_width) : arrow_width;
    const int x = wide ? (right ? p.x+p.width+wide_arrow_gap : p.x-wide_arrow_gap-w)
                       : (right ? p.x+p.width+4 : p.x-21);
    return {std::uint16_t(x), std::uint16_t(p.y+3), std::uint16_t(w), arrow_height};
}
struct TextStyle { std::uint16_t x, y; unsigned size; };
constexpr TextStyle text_style(unsigned i) {
    if (i == text_lines) return {20,232,glyph_pixels}; // unchanged parent entry
    if (i == 0) return {12,4,glyph_pixels};
    const auto plate = i == text_lines - 1 ? help_plate : row_plate(i-1);
    return {std::uint16_t(plate.x + 10),std::uint16_t(plate.y + 8),compact_glyph_pixels};
}
static_assert(line_glyphs==::at1::pc_settings::source_line_glyphs);
enum Chrome : unsigned { plate, selection, bezel, arrow_left, arrow_right };
constexpr unsigned sprite_bytes = 20, slice_bytes = 9 * sprite_bytes;
// Only the zero word is read after the final widget. Use its tail and the
// remaining extension for private scaled chrome descriptors. Offsets of the
// guest list, strings, wrapper and original stack restoration do not change.
constexpr auto child_art_offset = child_text_offset + text_lines * widget_bytes + 4;
static_assert(child_art_offset + 3*slice_bytes + sprite_bytes <= extra_bytes);
static_assert(20 + compact_glyph_pixels * line_glyphs <= help_plate.width);
static_assert(2 * line_glyphs + 1 <= string_bytes);
// Printable host ASCII is an input protocol, NOT native display encoding.
// All 95 mapped pairs are in the exact retail bank-0 FontList. Space/quotes/
// hyphen use its original Japanese typography; other characters are fullwidth.
// The actual 132fec classifier, 13153c lookup and 131440 bitmap-copy consumer
// are exercised for every pair, with the optional translated provider disabled.
constexpr std::array<std::uint16_t, 95> page_glyphs{{
    0x8140, 0x8149, 0x8168, 0x8194, 0x8190, 0x8193, 0x8195, 0x8166,
    0x8169, 0x816a, 0x8196, 0x817b, 0x8143, 0x815c, 0x8144, 0x815e,
    0x824f, 0x8250, 0x8251, 0x8252, 0x8253, 0x8254, 0x8255, 0x8256,
    0x8257, 0x8258, 0x8146, 0x8147, 0x8183, 0x8181, 0x8184, 0x8148,
    0x8197, 0x8260, 0x8261, 0x8262, 0x8263, 0x8264, 0x8265, 0x8266,
    0x8267, 0x8268, 0x8269, 0x826a, 0x826b, 0x826c, 0x826d, 0x826e,
    0x826f, 0x8270, 0x8271, 0x8272, 0x8273, 0x8274, 0x8275, 0x8276,
    0x8277, 0x8278, 0x8279, 0x816d, 0x815f, 0x816e, 0x814f, 0x8151,
    0x814d, 0x8281, 0x8282, 0x8283, 0x8284, 0x8285, 0x8286, 0x8287,
    0x8288, 0x8289, 0x828a, 0x828b, 0x828c, 0x828d, 0x828e, 0x828f,
    0x8290, 0x8291, 0x8292, 0x8293, 0x8294, 0x8295, 0x8296, 0x8297,
    0x8298, 0x8299, 0x829a, 0x816f, 0x8162, 0x8170, 0x8160,
}};
// Header: magic, owner, incoming SP, phase, epoch(u64), pending(u64), command.
std::mutex host_mutex;
HostView host_view;
HostRequest request;
std::uint64_t epoch = 1, sequence = 0, completed = 0;
bool queued = false, taken = false, completion_ok = false;
PointerSnapshot pointer_draw{}, pointer_shown{};
PageBinding pointer_binding{};
std::uint64_t pointer_serial{}, pointer_surface{};
bool pointer_pending_draw=false;
struct NavigationOwner {std::uint32_t owner{},header{},phase{};std::uint64_t epoch{},viewport{};bool wide{},advanced{},audio{},controls{},packs{},packs_available{};unsigned controls_page{};bool key_capture{};} navigation_owner;
void navigation_reset(){navigation_owner={};desktop_input::keyboard_navigation().revoke();}
void navigation_renew(std::uint32_t,std::uint32_t,const PageBinding &,bool admit=false);
struct RootDraw {PointerSnapshot snapshot{};std::uint32_t context{},stack{},widget{};int slot=-1;} root_draw;
struct MouseAdjustment { std::uint32_t owner{},header{},row{},mask{};std::uint64_t epoch{},frame{},viewport{};bool wide{}; int level=-1; RootTarget source{}; } mouse_adjustment,level_adjustment;
void pointer_reset() { navigation_reset();root_draw={};mouse_adjustment={};level_adjustment={};pointer_draw={}; pointer_shown={}; pointer_surface=0; pointer_pending_draw=false; }
bool pointer_take(unsigned &, bool &, int * = nullptr,int * = nullptr);
bool root_source(std::uint32_t,const PageBinding &,unsigned,RootTarget &);
struct HostState { HostView view; std::uint64_t epoch, completed; bool accepted; };
HostState view() {
    std::lock_guard lock(host_mutex);
    return {host_view, epoch, completed, completion_ok};
}
std::uint64_t submit(Command command, int step) {
    std::lock_guard lock(host_mutex);
    if (queued || taken || !host_view.available) return 0;
    request = {++sequence, command, step};
    queued = true;
    return request.id;
}
template<class T> void put(std::uint32_t address, T value) {
    if constexpr (sizeof(T) == 1) st8(address, std::uint8_t(value));
    else if constexpr (sizeof(T) == 2) st16(address, std::uint16_t(value));
    else if constexpr (sizeof(T) == 4) st32(address, std::uint32_t(value));
    else st64(address, std::uint64_t(value));
}
void copy(std::uint32_t address, const std::uint8_t *source, std::uint32_t size) {
    for (std::uint32_t i = 0; i < size; ++i) put(address + i, source[i]);
}
bool title_options_origin(std::uint32_t sp,const PageBinding &b) {
    if(b.title_wrapper_caller!=0x2d3d4c || b.owner_bytes!=1600 || (sp&15) || !span(sp,80+2464))return false;
    const auto o=sp+80;
    constexpr std::uint32_t source[][2]={{0x2d3db0,0x27bdf660},{0x2d3e58,0xc04f30e},{0x2d3d44,0xc0b36a9},{0x2cdaa4,0x27bdf9c0}};
    for(const auto &pair:source)if(read<std::uint32_t>(pair[0])!=pair[1])return false;
    if(read<std::uint64_t>(sp+16)!=0x13cd18 || read<std::uint64_t>(o-16)!=0x2d3e60 ||
       read<std::uint64_t>(o+2448)!=0x14377c || read<std::uint16_t>(o)!=3 || read<std::uint16_t>(o+2)!=3 ||
       read<std::uint32_t>(o+8)!=o || read<std::uint32_t>(o+28)!=4 || read<std::uint32_t>(o+1032)!=1)return false;
    constexpr std::uint32_t callbacks[]={0x2d333c,0x2d3448,0,0x2d3504};
    constexpr std::uint32_t init[]={0x2d379c,0x2d3834,0x2d3940,0x2d3a00},update[]={0x2d37f4,0x2d3868,0x2d395c,0x2d3bec};
    for(unsigned i=0;i<4;++i)if(read<std::uint32_t>(o+12+4*i)!=callbacks[i] ||
        read<std::uint32_t>(o+32+4*i)!=init[i] || read<std::uint32_t>(o+432+4*i)!=update[i])return false;
    const auto count=read<std::uint32_t>(o+2408),selected=unsigned(read<std::uint16_t>(o+2378));
    if(count<2 || count>4 || selected!=count-1 || read<std::uint32_t>(o+2392)!=0 ||
       read<std::uint32_t>(o+2392+selected*4)!=3 || read<std::uint16_t>(o+2372)!=count || read<std::uint16_t>(o+2374)!=1 || (read<std::uint16_t>(o+2384)&0x700)!=0x300)return false;
    for(unsigned i=0;i<count;++i)if((read<std::uint8_t>(o+1348+i)&3)!=3)return false;
    unsigned last=0;
    for(unsigned i=1;i<selected;++i){const auto action=read<std::uint32_t>(o+2392+i*4);if(action<=last||action>2)return false;last=action;}
    return true;
}
std::uint32_t header(std::uint32_t owner, const PageBinding &b) {
    if ((owner & 15u) || !span(owner, b.owner_bytes + extra_bytes)) return 0;
    const auto h = owner + b.owner_bytes;
    if (read<std::uint32_t>(h) != magic || read<std::uint32_t>(h + 4) != owner ||
        read<std::uint32_t>(h + 8) != h + extra_bytes ||
        read<std::uint64_t>(owner + b.wrapper_return_offset) != read<std::uint64_t>(h+40)) return 0;
    const auto caller=read<std::uint64_t>(h+40);
    if(caller!=b.wrapper_caller && (caller!=b.title_wrapper_caller || !title_options_origin(h+extra_bytes,b)))return 0;
    return h;
}
void string(std::uint32_t h, unsigned index, const char *value) {
    const auto address = h + strings_offset + index * string_bytes;
    // Never let host bytes enter the native command grammar (CR/IM/CL/etc.).
    // Emit complete supported ordinary pairs, including spaces/punctuation;
    // bound by visible glyphs as well as byte capacity, never split a pair.
    unsigned i = 0;
    for (; i < line_glyphs && value[i]; ++i) {
        const auto ch = static_cast<unsigned char>(value[i]);
        const auto pair = page_glyphs[ch >= 32 && ch < 127 ? ch - 32 : '?' - 32];
        put(address + 2 * i, std::uint8_t(pair >> 8));
        put(address + 2 * i + 1, std::uint8_t(pair));
    }
    put(address + 2 * i, std::uint8_t(0));
}
std::uint16_t fallback_text_x(unsigned index, const PageBinding &b, bool wide) {
    // Keep the authentic original renderer as a fallback inside the same
    // wide panel (its font packets already apply the widescreen affine).
    return wide ? std::uint16_t(wide_text_left(int(b.pc_origin_x)) - int(b.pc_origin_x)) : text_style(index).x;
}
std::array<std::uint8_t,widget_bytes> text_record(std::uint32_t h, unsigned index, const PageBinding &b, bool wide = false) {
    auto record = b.text_widget;
    const auto style = text_style(index);
    ps2::store(record.data() + 4, fallback_text_x(index,b,wide)); ps2::store(record.data() + 6, style.y);
    ps2::store(record.data() + 8, std::uint16_t(0));
    // Type-15 +20 is native glyph size (default18); +16 low byte is N.
    // One spare column avoids the original final-NUL wrap at an exact N.
    ps2::store(record.data() + 16, std::uint32_t(line_glyphs + 1));
    ps2::store(record.data() + 20, std::uint32_t(style.size));
    ps2::store(record.data() + 24, h + strings_offset + index * string_bytes);
    // PS2 textured color is modulation, with 128 neutral (255 overbright).
    // The real type-15 consumer takes alpha from the original global fade.
    ps2::store(record.data() + 28, std::uint32_t(0x80808080));
    return record;
}
void text_widget(std::uint32_t address, std::uint32_t h, unsigned index, const PageBinding &b) {
    const auto record = text_record(h, index, b);
    copy(address, record.data(), widget_bytes);
}
std::uint32_t chrome_source(const PageBinding &b, Chrome art) {
    return ps2::load<std::uint32_t>(b.pc_chrome.data() + art*widget_bytes);
}
constexpr unsigned chrome_bytes(Chrome art) { return art < arrow_left ? slice_bytes : sprite_bytes; }
constexpr auto chrome_copy(std::uint32_t h, Chrome art) { return h+child_art_offset+std::min(art,arrow_left)*slice_bytes; }
bool chrome_can_scale(std::uint32_t source, Chrome art) {
    return source && span(source,chrome_bytes(art));
}
void clone_wide_chrome(std::uint32_t h, const PageBinding &b) {
    // Both arrows use the same sprite, flipped by the right arrow's existing
    // widget type. Keep all UVs and heights; scale only destination widths.
    for (auto art : {plate, selection, bezel, arrow_left}) {
        const auto source = chrome_source(b,art), dest = chrome_copy(h,art);
        if (!chrome_can_scale(source,art)) continue;
        copy(dest,PS2_RAM+source,chrome_bytes(art));
        for (unsigned i=0;i<chrome_bytes(art);i+=sprite_bytes) {
            const auto width=read<std::uint16_t>(source+i+10);
            put(dest+i+10,std::uint16_t(aspect_width(width)));
        }
    }
}
void place_chrome(std::uint32_t addr, Plate p, bool visible) {
    put(addr + 4, p.x); put(addr + 6, p.y);
    put(addr + 8, std::uint16_t(visible ? 0 : 0xffff));
}
void create_child(std::uint32_t h, const PageBinding &b) {
    const auto list = h + child_offset;
    const auto skin_widget = [&](unsigned slot, Chrome art, Plate p, bool visible) {
        const auto addr = list + slot * widget_bytes;
        copy(addr, b.pc_chrome.data() + art * widget_bytes, widget_bytes);
        place_chrome(addr, p, visible);
        if (art < arrow_left) {
            put(addr + 16, std::uint32_t(p.width)); put(addr + 20, std::uint32_t(p.height));
        }
    };
    // Render the game sprites first; the checked native hook only replaces
    // the text suffix. The game's original draw owns blends and packets.
    for (unsigned i = 0; i < plates; ++i) {
        const auto p = i == rows ? help_plate : row_plate(i);
        skin_widget(i, plate, p, true);
        skin_widget(bezel_slot + i, bezel, p, true);
    }
    skin_widget(highlight_slot, selection, row_plate(0), false);
    skin_widget(arrow_slot, arrow_left, {}, false);
    skin_widget(arrow_slot + 1, arrow_right, {}, false);
    for (unsigned i = 0; i < text_lines; ++i)
        text_widget(h + child_text_offset + i * widget_bytes, h, i, b);
    put(h + child_text_offset + text_lines * widget_bytes, std::uint32_t(0));
    clone_wide_chrome(h,b);
}
bool child_adjustable(const HostView &v, unsigned selected, bool waiting) {
    const auto commands = row_commands(v.advanced,v.audio,v.walls_available,v.soundtrack_available,v.controls,v.packs,v.packs_available);
    return !v.controls && !v.packs && !waiting && !v.preview && !v.recovery && selected < commands.size() && !navigation_command(commands[selected]);
}
bool child_chrome_at(std::uint32_t h,unsigned slot,Plate p,bool arrow) {
    const auto addr=h+child_offset+slot*widget_bytes;
    if (read<std::uint16_t>(addr+4)!=p.x || read<std::uint16_t>(addr+6)!=p.y || read<std::uint16_t>(addr+8)) return false;
    if (!arrow) return read<std::uint32_t>(addr+16)==p.width && read<std::uint32_t>(addr+20)==p.height;
    const auto sprite=read<std::uint32_t>(addr);
    return chrome_can_scale(sprite,arrow_left) && read<std::uint16_t>(sprite+10)==p.width &&
        read<std::uint16_t>(sprite+12)==p.height;
}
constexpr std::array<int,4> plate_box(Plate p,int x,int y) {
    return {pointer_units*(x+p.x),pointer_units*(y+p.y),
            pointer_units*(x+p.x+p.width),pointer_units*(y+p.y+p.height)};
}
void decorate_child_chrome(std::uint32_t h, const PageBinding &b, const HostView &v,
                           unsigned selected, bool waiting) {
    const auto list = h + child_offset;
    const auto place = [&](unsigned slot, Chrome art, Plate p, bool visible) {
        const auto addr = list + slot * widget_bytes;
        const auto source = chrome_source(b,art);
        const bool scaled = v.widescreen && chrome_can_scale(source,art) &&
            (art!=arrow_right || source==chrome_source(b,arrow_left));
        put(addr,scaled ? chrome_copy(h,art) : source);
        if (art < arrow_left) put(addr + 16, std::uint32_t(p.width));
        place_chrome(addr, p, visible);
    };
    for (unsigned i = 0; i < plates; ++i) {
        const auto p = child_plate(i,v.widescreen);
        place(i,plate,p,true);
        place(bezel_slot+i,bezel,p,true);
    }
    const auto p = child_plate(selected < rows ? selected : 0,v.widescreen);
    place(highlight_slot,selection,p,selected < rows);
    const bool adjust = child_adjustable(v,selected,waiting);
    place(arrow_slot,arrow_left,child_arrow(p,false,v.widescreen),adjust);
    place(arrow_slot+1,arrow_right,child_arrow(p,true,v.widescreen),adjust);
    for (unsigned i=0;i<text_lines;++i)
        put(h+child_text_offset+i*widget_bytes+4,fallback_text_x(i,b,v.widescreen));
}
void root(std::uint32_t owner, std::uint32_t h, const PageBinding &b) {
    pointer_reset();
    put(owner, h + root_offset);
    put(owner + b.selected_offset, std::uint16_t(6));
    put(h + 12, std::uint32_t(1));
}
void send(std::uint32_t h, Command command, int step) {
    if (const auto id = submit(command, step)) {
        put(h + 24, id); put(h + 32, std::uint32_t(command));
    }
}
}

void host_set_pc_settings_text(::at1::pc_settings_text::Catalog catalog, ::at1::native_ui::Raster fallback) {
    std::shared_ptr<const PcSettingsText> next;
    if (!catalog.empty()) next = std::make_shared<PcSettingsText>(PcSettingsText{std::move(catalog), fallback});
    std::atomic_store_explicit(&pc_settings_text, std::move(next), std::memory_order_release);
}

void host_publish(const HostView &value) {
    std::lock_guard lock(host_mutex);
    host_view = value;
    host_view.note.back() = 0;
}
bool host_take(HostRequest &value) {
    std::lock_guard lock(host_mutex);
    if (!queued) return false;
    value = request; queued = false; taken = true; return true;
}
bool host_complete(const HostRequest &value, const HostView &snapshot, bool accepted) {
    std::lock_guard lock(host_mutex);
    if (!taken || value.id != request.id || value.command != request.command ||
        value.step != request.step) return false;
    completed = value.id; completion_ok = accepted; taken = false;
    host_view = snapshot; host_view.note.back() = 0; return true;
}
void host_reset() {
    desktop_input::keyboard_navigation().revoke();
    std::lock_guard lock(host_mutex);
    ++epoch; queued = taken = false; completed = 0; host_view = {};
}

void reserve_page(Cpu &c, const PageBinding &b) {
    const auto sp = c.r[29].w[0];
    const auto state = view();
    if (!state.view.available || g_watch_on || c.r[29].d[0] != sp ||
        (c.r[31].d[0] != b.wrapper_caller && (c.r[31].d[0]!=b.title_wrapper_caller || !title_options_origin(sp,b))) || c.r[28].d[0] != b.global_pointer ||
        sp < b.owner_bytes + extra_bytes || sp - b.owner_bytes - extra_bytes < b.stack_floor ||
        (sp & 15u) ||
        !span(sp - b.owner_bytes - extra_bytes, b.owner_bytes + extra_bytes)) return;
    const auto h = sp - extra_bytes, owner = h - b.owner_bytes;
    // Original prologue still allocates and initializes its own 1600 bytes.
    put(h, magic); put(h + 4, owner); put(h + 8, sp); put(h + 12, std::uint32_t(0));
    put(h + 16, state.epoch); put(h + 24, std::uint64_t(0));
    put(h+40,c.r[31].d[0]); // immutable admitted wrapper origin, rechecked by every page operation
    c.r[29].sd[0] = static_cast<std::int32_t>(h);
}

void initialize_page(Cpu &c, const PageBinding &b) {
    const auto owner = c.r[16].w[0], h = header(owner, b);
    if (!h || c.r[16].d[0] != owner || c.r[29].d[0] + 16 != owner ||
        c.r[31].d[0] != b.init_continuation ||
        read<std::uint64_t>(c.r[29].w[0] + 8) != b.init_caller ||
        c.r[28].d[0] != b.global_pointer || read<std::uint32_t>(owner) != b.widgets ||
        read<std::uint16_t>(owner + b.rows_offset) != 6 ||
        read<std::uint16_t>(owner + b.selected_offset) != 0 ||
        !span(b.widgets, b.widget_bytes)) return;
    copy(h + root_offset, PS2_RAM + b.widgets, b.widget_bytes);
    text_widget(h + root_offset + b.widget_bytes, h, 9, b);
    for (unsigned i = 0; i < 48; ++i) put(h + root_offset + b.widget_bytes + 48 + i, std::uint8_t(0));

    string(h, 0, "PC SETTINGS"); string(h, 8, ""); string(h, 9, "PC settings");
    put(owner, h + root_offset);
    put(owner + b.rows_offset, std::uint16_t(7));
    // Real selector initializer already established its 1024-cell storage.
    // Enable only the new cell; retain original cells, repeat state and flags.
    put(owner + b.selector_offset + 6, std::uint8_t(3));
    put(owner + b.flags_offset, std::uint16_t(read<std::uint16_t>(owner + b.flags_offset) | 512));
    put(h + 12, std::uint32_t(1));
}

namespace {
void navigation_renew(std::uint32_t owner,std::uint32_t h,const PageBinding &b,bool admit) {
    const auto n=navigation_owner;const auto state=view();const auto env=desktop_input::pointer_bridge().environment();
    if(!n.owner)return;
    if((!admit && !desktop_input::keyboard_navigation().active(ps2::frame_count(),env)) ||
       n.owner!=owner || n.header!=h || !h || header(owner,b)!=h ||
       state.epoch!=n.epoch || !state.view.available || state.view.widescreen!=n.wide ||
       (n.phase==2&&(state.view.advanced!=n.advanced||state.view.audio!=n.audio||state.view.controls!=n.controls||state.view.packs!=n.packs||state.view.packs_available!=n.packs_available||state.view.controls_page!=n.controls_page||state.view.key_capture!=n.key_capture)) ||
       read<std::uint32_t>(h+12)!=n.phase || read<std::uint32_t>(owner)!=h+(n.phase==1?root_offset:child_offset) ||
       read<std::uint64_t>(h+24) || ps2::frame_count()!=ps2::frames_run() || g_watch_on ||
       !env.published || !env.focused || env.viewport_revision!=n.viewport || env.widescreen!=n.wide) {
        navigation_reset();return;
    }
    desktop_input::keyboard_navigation().publish(ps2::frame_count(),n.viewport);
}
}

std::uint32_t mouse_pressed(Cpu &c,const PageBinding &b,std::uint32_t original,std::uint32_t tested_mask) {
    const auto p=mouse_adjustment;
    const auto env=desktop_input::pointer_bridge().environment();
    if(!p.mask)return original;
    if(original || g_watch_on || !env.published || !env.focused ||
       env.viewport_revision!=p.viewport || env.widescreen!=p.wide ||
       (tested_mask!=32 && tested_mask!=128) ||
       c.r[16].d[0]!=p.owner || c.r[29].d[0]+32!=p.owner ||
       c.r[28].d[0]!=b.global_pointer || c.r[14].d[0]!=b.input ||
       read<std::uint64_t>(p.owner-16)!=b.update_caller ||
       header(p.owner,b)!=p.header || read<std::uint32_t>(p.header+12)!=1 ||
       read<std::uint32_t>(p.owner)!=p.header+root_offset ||
       read<std::uint16_t>(p.owner+b.selected_offset)!=p.row ||
       view().epoch!=p.epoch || ps2::frame_count()<p.frame || ps2::frame_count()-p.frame>2) {
        mouse_adjustment={};return original;
    }
    if(tested_mask!=p.mask)return original;
    if(p.level>=0)level_adjustment=p;
    mouse_adjustment={};return original|p.mask;
}

std::uint32_t mouse_level(Cpu &c,const PageBinding &b,std::uint32_t original,unsigned setting) {
    const auto p=level_adjustment;level_adjustment={};
    if(p.level<0)return original;
    const auto env=desktop_input::pointer_bridge().environment();RootTarget now;
    if(p.level>100 || p.row<3 || p.row>4 || setting!=(p.row==3?4u:3u) ||
       g_watch_on || !env.published || !env.focused || env.viewport_revision!=p.viewport ||
       env.widescreen!=p.wide || c.r[13].d[0]!=b.settings || c.r[16].d[0]!=p.owner ||
       c.r[29].d[0]+32!=p.owner || c.r[28].d[0]!=b.global_pointer ||
       read<std::uint64_t>(p.owner-16)!=b.update_caller || header(p.owner,b)!=p.header ||
       read<std::uint32_t>(p.header+12)!=1 || read<std::uint32_t>(p.owner)!=p.header+root_offset ||
       read<std::uint16_t>(p.owner+b.selected_offset)!=p.row || view().epoch!=p.epoch ||
       ps2::frame_count()<p.frame || ps2::frame_count()-p.frame>2 ||
       !root_source(p.header,b,18+p.row-3,now) || now.source!=p.source.source)return c.r[15].w[0];
    return unsigned(p.level); // original store, clamp and feedback remain in AOT
}

bool update_page(Cpu &c, const PageBinding &b) {
    mouse_adjustment={};level_adjustment={};
    const auto owner = c.r[16].w[0], h = header(owner, b);
    if (!h || c.r[16].d[0] != owner || c.r[29].d[0] + 32 != owner ||
        c.r[31].d[0] != b.update_continuation || c.r[28].d[0] != b.global_pointer ||
        read<std::uint64_t>(c.r[29].w[0] + 16) != b.update_caller ||
        read<std::uint32_t>(h + 12) == 0) return false;
    auto selected = read<std::uint16_t>(owner + b.selected_offset);
    const auto phase = read<std::uint32_t>(h + 12);
    navigation_renew(owner,h,b);
    const auto state = view();
    if (read<std::uint64_t>(h + 16) != state.epoch) {
        // A host-reset invalidates the transaction, not the stack allocation.
        put(h + 16, state.epoch); put(h + 24, std::uint64_t(0)); root(owner, h, b);
        c.r[2].sd[0] = 0; return true;
    }
    if (phase == 1 && pointer_shown.owner==owner && pointer_shown.header==h) {
        unsigned row=0;bool cancel=false;int step=0,level=-1;
        if(c.r[2].d[0] || read<std::uint32_t>(b.input+8) || read<std::uint16_t>(b.input+26) || read<std::uint16_t>(b.input+30)) {
            pointer_revoke();desktop_input::pointer_bridge().clear();
        } else if(pointer_take(row,cancel,&step,&level) && !cancel) {
            selected=row?std::uint16_t(row-1):6;put(owner+b.selected_offset,selected);
            if(!row)c.r[2].sd[0]=1;
            else if(step)mouse_adjustment={owner,h,selected,step<0?128u:32u,state.epoch,ps2::frame_count(),pointer_draw.viewport,pointer_draw.wide};
            if(level>=0 && selected>=3 && selected<=4) {
                mouse_adjustment.level=level;mouse_adjustment.source=pointer_draw.original[18+selected-3];
            }
            at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
        }
    }
    if (phase == 1 && selected < 6) return false; // complete original handlers
    if (selected >= 7) throw std::runtime_error("System page selector drift");
    if (phase == 1) {
        if (c.r[2].d[0] == 1 && state.view.available) {
            send(h, Command::begin, 1);
            if (read<std::uint64_t>(h + 24)) {
                pointer_reset();
                create_child(h, b);
                put(h + 12, std::uint32_t(2)); put(owner, h + child_offset);
                put(owner + b.selected_offset, std::uint16_t(0));
            }
            c.r[2].sd[0] = 0;
        }
        return true; // root cancel result 2 still reaches original cleanup
    }
    if (phase != 2) throw std::runtime_error("System page lifetime drift");
    auto result = c.r[2].d[0]; c.r[2].sd[0] = 0;
    if (const auto pending = read<std::uint64_t>(h + 24)) {
        if(pointer_shown.owner==owner) {pointer_revoke();desktop_input::pointer_bridge().clear();}
        if (pending == state.completed) {
            const auto command = Command(read<std::uint32_t>(h + 32));
            put(h + 24, std::uint64_t(0));
            if (command == Command::cancel && state.accepted) root(owner, h, b);
            else if (state.accepted&&navigation_command(command)) {
                put(owner+b.selected_offset,std::uint16_t(0));
                pointer_reset();desktop_input::pointer_bridge().clear();
            }
        }
        return true; // never replay the input that preceded an acknowledgement
    }
    if (!state.view.available) {
        // Parent must restore preview before withdrawing availability/reset.
        root(owner, h, b); return true;
    }
    bool mouse=false, cancel=false;unsigned row=0;int mouse_step=1;
    const bool pointer_owner=pointer_shown.owner==owner && pointer_shown.header==h;
    // Original selector repeats can move the row without a new button edge.
    // Keep their priority and discard the click instead of replaying it later.
    const bool original_input=result || read<std::uint32_t>(b.input+8) ||
        read<std::uint16_t>(b.input+26) || read<std::uint16_t>(b.input+30);
    if (pointer_owner && original_input) {
        pointer_revoke();desktop_input::pointer_bridge().clear();
    }
    if (pointer_owner && !original_input && pointer_take(row,cancel,&mouse_step)) {
        mouse=true;result=cancel?2:1;
        if (!cancel) { selected=std::uint16_t(row);put(owner+b.selected_offset,selected); }
    }
    if(state.view.controls) {
        if(state.view.key_capture)return true;
        if(result==2 || (result==1&&selected==6))send(h,Command::controls_back,1);
        else if(result==1&&selected==5)send(h,Command::key_save,1);
        else if(result==1&&selected<4)send(h,Command::key_edit,int(selected)+1);
        else if(selected==4) {
            const auto buttons=read<std::uint32_t>(b.input+8);
            const int step=mouse?mouse_step:(buttons&128)?-1:(buttons&32)||result==1?1:0;
            if(step)send(h,Command::key_page,step);
        }
        return true;
    }
    if ((result == 2 || (result == 1 && selected == 6)) &&
        state.view.advanced&&(!state.view.audio||state.view.packs_available)&&!state.view.preview&&!state.view.recovery)
        send(h,state.view.packs?Command::packs_back:Command::basic,1);
    else if (result == 2 || (result == 1 && selected == 6)) send(h, Command::cancel, 1);
    else if (result == 1 && selected == 5) send(h, Command::apply, 1);
    else if (selected < 5) {
        const auto buttons = read<std::uint32_t>(b.input + 8);
        const int step = mouse ? mouse_step : (buttons & 128) ? -1 : (buttons & 32) || result == 1 ? 1 : 0;
        const auto commands=row_commands(state.view.advanced,state.view.audio,state.view.walls_available,state.view.soundtrack_available,false,state.view.packs,state.view.packs_available);
        const auto command=commands[selected];
        if (step && ((!state.view.packs&&!navigation_command(command))||result==1)) send(h, command, step);
    }
    if (mouse && read<std::uint64_t>(h+24))
        at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
    return true;
}

bool prepare_page(Cpu &c, const Binding &original, const PageBinding &b) {
    const auto owner = c.r[4].w[0], h = header(owner, b);
    if (!h || c.r[4].d[0] != owner || c.r[29].d[0] + 32 != owner ||
        c.r[31].d[0] != b.prepare_continuation || c.r[28].d[0] != b.global_pointer) return false;
    const auto phase = read<std::uint32_t>(h + 12);
    navigation_renew(owner,h,b);
    if (phase == 1 && read<std::uint32_t>(owner) == h + root_offset) {
        auto clone = original; clone.widgets = h + root_offset;
        return prepare(c, clone); // seventh row / small budget: original AOT
    }
    if (phase != 2 || read<std::uint32_t>(owner) != h + child_offset) return false;
    // New child semantics: do not run the six-row values loop over text widgets.
    // The checked generated handled branch returns immediately to the real draw.
    c.pc = b.prepare_continuation;
    c.budget -= static_cast<std::int32_t>(original.instruction_budget);
    return true;
}

void decorate_page(Cpu &c, const PageBinding &b) {
    const auto owner = c.r[17].w[0], h = header(owner, b);
    if (!h || c.r[17].d[0] != owner || c.r[29].d[0] + 32 != owner ||
        c.r[31].d[0] != b.prepare_continuation || c.r[28].d[0] != b.global_pointer) return;
    const auto selected = read<std::uint16_t>(owner + b.selected_offset);
    if (read<std::uint32_t>(h + 12) == 1) {
        string(h, 9, selected == 6 ? "> PC settings" : "  PC settings"); return;
    }
    if (read<std::uint32_t>(h + 12) != 2 || read<std::uint32_t>(owner) != h + child_offset) return;
    const auto state = view();
    const bool waiting = read<std::uint64_t>(h+24)!=0;
    decorate_child_chrome(h,b,state.view,selected,waiting);
    const auto page=::at1::pc_settings::build(state.view,selected,waiting);
    for(unsigned i=0;i<page.rows.size();++i)string(h,i+1,page.rows[i].c_str());
    string(h,8,page.note.c_str());
}

namespace {
bool pc_line(unsigned index, const std::string &source, std::u32string &out,
             const ::at1::pc_settings_text::Catalog *catalog = nullptr) {
    return ::at1::pc_settings::russian_line(index, source, out, catalog);
}
bool draw_pc_row(std::u32string_view text,int left,int right,int y,at1::native_ui::Raster raster,
                 std::vector<at1::native_ui::Quad> &out) {
    namespace ui = at1::native_ui;
    // Selection is the original purple plate, not an ASCII caret. Align
    // values against a common inset; action rows have no fake setting value.
    text.remove_prefix(2); // validated by pc_line
    const auto split = text.find(U": ");
    std::vector<ui::Quad> name, value;
    if (!ui::line(text.substr(0,split),0,y,raster,name) || name.empty()) return false;
    const auto name_width = ui::right24(name.back());
    if (split != text.npos && !ui::line(text.substr(split+2),0,y,raster,value)) return false;
    const auto value_width = value.empty()?0:ui::right24(value.back());
    if (name_width + (value_width ? 10*24 + value_width : 0) > (right-left)*24) return false;
    // A 14px tile advances by even fixed24 units, so centered labels also
    // retain an exact position. Right-aligned values keep their fractional pen.
    const auto name_x = value_width ? left*24 : ((left+right)*24-name_width)/2;
    for (auto &q : name) { ui::position24(q,ui::origin24(q)+name_x); out.push_back(std::move(q)); }
    for (auto &q : value) { ui::position24(q,ui::origin24(q)+right*24-value_width); out.push_back(std::move(q)); }
    return true;
}
}

namespace {
template<int em>
bool rasterize_independent_pc_glyph(char32_t scalar, at1::native_ui::Glyph &out) {
#ifdef _WIN32
    // The edit catalog uses the same licensed PC face as the host menu.
    // Its atlas is independent of the game and the old caption bridge.
    struct Atlas {
        bool ready = false;
        std::array<at1::native_ui::Glyph, 161> glyphs{};
        Atlas() {
            std::wstring exe(32768, L'\0');
            const auto n = GetModuleFileNameW(nullptr, exe.data(), DWORD(exe.size()));
            if (!n || n >= exe.size()) return;
            exe.resize(n);
            at1_text::NativeFontConfig font;
            font.file = std::filesystem::path(exe).parent_path() / "assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf";
            font.face = "Rounded Mplus 1c Medium"; font.weight = 500;
            font.em = em; font.baseline = em == 16 ? 16 : 19; font.proportional = true;
            for (unsigned i = 0; i < glyphs.size(); ++i) {
                const char32_t c = i < 95 ? 32 + i : i < 159 ? 0x410 + i - 95 : i == 159 ? U'Ё' : U'ё';
                at1_text::NativeGlyphMetrics metrics;
                std::string error;
                if (!at1_text::font_backend::rasterize(c, font, glyphs[i].alpha4, error, &metrics, 1)) {
                    std::fprintf(stderr, "[at1-native-ui] bundled glyph U+%04X refused: %s; original widgets retained\n", unsigned(c), error.c_str());
                    return;
                }
                glyphs[i].advance = metrics.advance;
            }
            ready = true;
        }
    };
    static const Atlas atlas;
    const int index = scalar >= 32 && scalar < 127 ? int(scalar - 32) :
        scalar >= 0x410 && scalar <= 0x44f ? int(95 + scalar - 0x410) :
        scalar == U'Ё' ? 159 : scalar == U'ё' ? 160 : -1;
    if (!atlas.ready || index < 0) return false;
    out = atlas.glyphs[index]; return true;
#else
    (void)scalar; (void)out; return false;
#endif
}
}

bool rasterize_pc_glyph(char32_t scalar, at1::native_ui::Glyph &out) {
    if (const auto caption = at1::native_ui::pc_caption_rasterizer.load(std::memory_order_acquire))
        return caption(scalar, out);
    return rasterize_independent_pc_glyph<20>(scalar, out);
}

namespace {
std::uint32_t root_index(const PageBinding &b,unsigned slot) {
    return slot<6?b.root_label_indices[slot]:slot<18?b.root_arrow_indices[slot-6]:b.root_meter_indices[slot-18];
}
bool root_source(std::uint32_t h,const PageBinding &b,unsigned slot,RootTarget &target) {
    if(slot>=20 || root_index(b,slot)>=b.widget_bytes/48)return false;
    const auto address=h+root_offset+root_index(b,slot)*48;
    const auto *expected=slot<6?b.root_label_widgets.data()+slot*48:slot<18?b.root_arrow_widgets.data()+(slot-6)*48:b.root_meter_widgets.data()+(slot-18)*48;
    const auto *descriptor=slot<6?b.root_label_sprites.data()+slot*20:slot<18?b.root_arrow_sprites.data()+(slot-6)*20:b.root_meter_sprites.data()+(slot-18)*180;
    auto widget=std::array<std::uint8_t,48>{};std::copy_n(expected,48,widget.begin());
    // Original preparation toggles arrow visibility. Only the selected row's
    // actually visible arrows may be admitted, never its hidden neighbours.
    if(slot>=6 && slot<18){
        if(read<std::uint16_t>(h-b.owner_bytes+b.selected_offset)!=(slot-6)/2)return false;
        widget[8]=widget[9]=0;
    }
    if(!std::equal(widget.begin(),widget.end(),PS2_RAM+address))return false;
    const auto sprite=read<std::uint32_t>(address);
    const unsigned type=slot>=18?11:slot>=6 && (slot-6)%2?3:0;
    const unsigned descriptor_bytes=slot>=18?180:20;
    if(!sprite || !span(sprite,descriptor_bytes) || read<std::uint16_t>(address+8)!=0 ||
       read<std::uint16_t>(address+10)!=0 || read<std::uint16_t>(address+12)!=type ||
       !std::equal(descriptor,descriptor+descriptor_bytes,PS2_RAM+sprite))return false;
    std::copy_n(PS2_RAM+address,48,target.source.begin());
    std::copy_n(PS2_RAM+sprite,descriptor_bytes,target.source.begin()+48);return true;
}
void root_list_step(Cpu &c,const PageBinding &b) {
    const auto list=c.r[16].w[0],offset=root_offset+b.owner_bytes;
    if(c.r[16].d[0]!=list)return;
    const auto owner=list>=offset?list-offset:0,h=owner?header(owner,b):0;
    if(h && read<std::uint32_t>(h+12)==1 && read<std::uint32_t>(owner)==list) {
        root_draw={};root_draw.snapshot.owner=owner;root_draw.snapshot.header=h;
        root_draw.snapshot.frame=ps2::frame_count()+1;root_draw.snapshot.epoch=view().epoch;
        const auto env=desktop_input::pointer_bridge().environment();
        root_draw.snapshot.viewport=env.viewport_revision;root_draw.snapshot.wide=env.widescreen;
        root_draw.context=c.r[19].w[0];root_draw.stack=c.r[29].w[0];
    }
    root_draw.slot=-1;
    const auto &p=root_draw.snapshot;
    if(!p.owner || p.frame!=ps2::frame_count()+1 || c.r[29].d[0]!=root_draw.stack ||
       c.r[19].d[0]!=root_draw.context || c.r[28].d[0]!=b.global_pointer ||
       header(p.owner,b)!=p.header || read<std::uint32_t>(p.owner)!=p.header+root_offset)return;
    for(unsigned i=0;i<20;++i)if(list==p.header+root_offset+root_index(b,i)*48) {
        RootTarget target;if(!root_source(p.header,b,i,target))return;
        root_draw.snapshot.original[i]=target;root_draw.widget=list;root_draw.slot=int(i);return;
    }
}
}
namespace {
RootTarget root_display_target(RootTarget source, bool wide) {
    if (!source.shown) return source;
    const auto &r=source.bounds16;
    // The native scene renderer applies this affine without rounding source
    // XYZ16. Preserve its quarter-step residue in fixed64 display coordinates.
    const auto x=[&](int value) {
        return wide ? int(::at1::ui_coordinates::source::wide_numerator(value,320*16)) : 4*value;
    };
    source.bounds64={x(r[0]),4*r[1],x(r[2]),4*r[3]};
    return source;
}
void capture_root_packet(const PageBinding &,unsigned slot,std::uint32_t packet,RootTarget target) {
    const std::uint8_t *bytes=nullptr;
    if(read<std::uint32_t>(root_draw.context)!=packet+80)return;
    if(span(packet,80))bytes=PS2_RAM+packet;
    else if(packet>=kScratchpadBase && packet-kScratchpadBase<=kScratchpadSize-80)bytes=g_spr+packet-kScratchpadBase;
    if(!bytes)return;
    const auto word=[&](unsigned off){return ps2::load<std::uint64_t>(bytes+off);};
    // Exact original sprite packet, not cached widget dimensions or a guessed
    // selection rectangle. Alpha must be fully visible. These are unchanged
    // source coordinates; meter admission and insets happen before display mapping.
    if(word(0)!=0x8400000000008001ull || word(8)!=0xf5353160ull || word(16)!=342 ||
       ((word(32)>>24)&255)!=128 || !word(24))return;
    const auto a=word(48),z=word(64);
    const int x0=int(a&65535)-1728*16,y0=int((a>>16)&65535)-1824*16;
    const int x1=int(z&65535)-1728*16,y1=int((z>>16)&65535)-1824*16;
    if(x0<0 || y0<0 || x1<=x0 || y1<=y0 || x1>640*16 || y1>448*16)return;
    target.shown=true;target.bounds16={x0,y0,x1,y1};target.tex0=word(24);
    root_draw.snapshot.original[unsigned(slot)]=target;root_draw.slot=-1;
}
}
void observe_root_sprite(Cpu &c,const PageBinding &b) {
    const auto slot=root_draw.slot;const auto &p=root_draw.snapshot;
    if(slot<0 || slot>=18 || !p.owner || p.frame!=ps2::frame_count()+1 || g_watch_on ||
       c.r[29].d[0]+2320!=root_draw.stack || c.r[16].d[0]!=root_draw.context ||
       c.r[28].d[0]!=b.global_pointer || header(p.owner,b)!=p.header ||
       read<std::uint32_t>(p.header+12)!=1 || read<std::uint32_t>(p.owner)!=p.header+root_offset ||
       !span(root_draw.context,104) || read<std::int32_t>(root_draw.context+100)<0)return;
    RootTarget target;if(!root_source(p.header,b,unsigned(slot),target))return;
    const auto sprite=read<std::uint32_t>(root_draw.widget);
    if(c.r[17].d[0]!=sprite || !read<std::uint16_t>(sprite+10) || !read<std::uint16_t>(sprite+12))return;
    if(c.r[13].d[0]!=c.r[13].w[0])return;
    capture_root_packet(b,unsigned(slot),c.r[13].w[0],target);
}
void observe_root_arrow(Cpu &c,const PageBinding &b) {
    const auto slot=root_draw.slot;const auto &p=root_draw.snapshot;
    if(slot<6 || slot>=18 || !(slot&1) || !p.owner || p.frame!=ps2::frame_count()+1 || g_watch_on ||
       c.r[29].d[0]+2256!=root_draw.stack || c.r[28].d[0]!=b.global_pointer ||
       header(p.owner,b)!=p.header || read<std::uint32_t>(p.header+12)!=1 ||
       read<std::uint32_t>(p.owner)!=p.header+root_offset || !span(root_draw.context,104) ||
       read<std::int32_t>(root_draw.context+100)<0 || c.r[31].d[0]!=0x1147c8 ||
       !span(c.r[29].w[0],32) || read<std::uint64_t>(c.r[29].w[0]+16)!=0x1167ec)return;
    RootTarget target;if(!root_source(p.header,b,unsigned(slot),target))return;
    if(c.r[16].d[0]!=read<std::uint32_t>(root_draw.widget) || c.r[13].d[0]!=c.r[13].w[0])return;
    capture_root_packet(b,unsigned(slot),c.r[13].w[0],target);
}

void observe_root_meter(Cpu &c,const PageBinding &b) {
    const auto slot=root_draw.slot;const auto &p=root_draw.snapshot;
    // Only the central emitted packet from the actual nine-slice background.
    // The other eight slices, arbitrary scaled sprites and fill widths are not
    // a whole-volume range. Authenticate the full source descriptor family.
    if(slot<18 || slot>=20 || !p.owner || p.frame!=ps2::frame_count()+1 || g_watch_on ||
       c.r[29].d[0]+2560!=root_draw.stack || c.r[16].d[0]!=root_draw.context ||
       c.r[28].d[0]!=b.global_pointer || header(p.owner,b)!=p.header ||
       read<std::uint32_t>(p.header+12)!=1 || read<std::uint32_t>(p.owner)!=p.header+root_offset ||
       !span(c.r[29].w[0],336) || read<std::uint64_t>(c.r[29].w[0]+96)!=0x120d88 ||
       read<std::uint64_t>(c.r[29].w[0]+328)!=0x11715c ||
       !span(root_draw.context,104) || read<std::int32_t>(root_draw.context+100)<0)return;
    RootTarget target;if(!root_source(p.header,b,unsigned(slot),target))return;
    if(c.r[17].d[0]!=read<std::uint32_t>(root_draw.widget)+80 || c.r[12].d[0]!=c.r[12].w[0])return;
    capture_root_packet(b,unsigned(slot),c.r[12].w[0],target);
    auto &out=root_draw.snapshot.original[slot];if(!out.shown)return;
    const auto *layout=b.root_meter_layout.data()+4*(slot-18);
    // Admit only the fully open source size; animated scale is intentionally
    // non-interactive. The source-derived fill interval lies inside this packet.
    const auto &r=out.bounds16;
    if(!layout[0] || !layout[1] || !layout[3] || layout[2]+layout[3]>layout[0] ||
       r[2]-r[0]!=int(layout[0]*16) || r[3]-r[1]!=int(layout[1]*16)) {out={};return;}
    out.bounds16[0]+=int(layout[2]*16);
    out.bounds16[2]=out.bounds16[0]+int(layout[3]*16);
}

int draw_native_list(Cpu &c, const PageBinding &b) {
    root_list_step(c,b);
    namespace ui = at1::native_ui;
    const auto list = c.r[16].w[0], sp = c.r[29].w[0], context = c.r[19].w[0];
    // Only replace the text suffix; the root widgets and the child's retail
    // plates, bezels and arrows have already used the original sprite path.
    const auto root_delta=root_offset+b.widget_bytes+b.owner_bytes;
    const auto root_owner=list>=root_delta?list-root_delta:0;
    const auto root_h=root_owner?header(root_owner,b):0;
    const bool is_root=root_h && read<std::uint32_t>(root_h+12)==1 &&
        read<std::uint32_t>(root_owner)==root_h+root_offset;
    const bool modern_child=!is_root && ::at1::window_ui::available();
    const auto list_offset=is_root?root_offset+b.widget_bytes:child_text_offset;
    // At most one diagnostic per guard, only for our authenticated child.
    // The normal accepted path does not do extra guest reads for diagnostics.
    const auto refuse = [&](unsigned reason) {
        static unsigned seen = 0;
        static const bool trace = std::getenv("PS2_AT1_SOURCE_TRACE") != nullptr;
        const auto trace_owner = list >= list_offset + b.owner_bytes ? list - list_offset - b.owner_bytes : 0;
        const auto trace_h = trace_owner ? header(trace_owner, b) : 0;
        if(trace_h && pointer_draw.owner==trace_owner) pointer_pending_draw=false;
        // Our extra original DMA flush is a real call and clobbers a0. On a
        // refused post-flush draw, restore the argument that 1163e4 originally
        // received. The durable RA and original saved caller authenticate it.
        if (trace_h && c.r[31].d[0] == b.native_list_resume &&
            c.r[29].d[0] == sp && !(sp & 15u) && span(sp, 48) &&
            read<std::uint64_t>(sp + 32) == b.native_list_caller)
            c.r[4].d[0] = c.r[19].d[0];
        if (!trace || (seen & (1u << reason))) return 0;
        if (trace_h && read<std::uint32_t>(trace_h + 12) == 2 &&
            read<std::uint32_t>(trace_owner) == trace_h+child_offset) {
            seen |= 1u << reason;
            std::fprintf(stderr, "[at1-native-ui] child refusal=%u available=%d watch=%d budget=%d gp=%llx list=%llx sp=%llx context=%llx xy=%lld,%lld ra=%llx",
                reason, int(ui::available()), int(g_watch_on), int(c.budget),
                (unsigned long long)c.r[28].d[0], (unsigned long long)c.r[16].d[0],
                (unsigned long long)c.r[29].d[0], (unsigned long long)c.r[19].d[0],
                (long long)c.r[18].sd[0], (long long)c.r[17].sd[0], (unsigned long long)c.r[31].d[0]);
            if (span(context, 104)) std::fprintf(stderr, " buffers=%08x,%08x count=%u suppress=%d",
                read<std::uint32_t>(context), read<std::uint32_t>(context + 4),
                read<std::uint32_t>(context + 48), read<std::int32_t>(context + 100));
            std::fprintf(stderr, "\n");
        }
        return 0;
    };
    if ((!ui::available()&&!modern_child) || g_watch_on || c.budget < 0 || !b.native_list_resume || !b.native_list_caller ||
        c.r[28].d[0] != b.global_pointer || c.r[16].d[0] != c.r[16].w[0]) return refuse(0);
    // The context itself is ordinary RAM, but the retail 1068c0/1069d0
    // producer selects packet buffers 70000000/70002000 from gp-32408.
    // They are EE scratchpad, not MMIO or RAM aliases. Keep the real 10694c
    // flush (including its SPR DMA source flag); never dereference them as RAM.
    const auto packet_pointer = [](std::uint32_t address) {
        return span(address, 0) ||
            (address >= kScratchpadBase && address - kScratchpadBase < kScratchpadSize);
    };
    if (c.r[19].d[0] != context || (context & 15u) || !span(context, 104) ||
        read<std::int32_t>(context + 100) < 0 || read<std::uint32_t>(context + 48) >= 512 ||
        !packet_pointer(read<std::uint32_t>(context)) || !packet_pointer(read<std::uint32_t>(context + 4))) return refuse(1);
    if (list < list_offset + b.owner_bytes || c.r[29].d[0] != sp || (sp & 15u) || !span(sp, 48) ||
        read<std::uint64_t>(sp + 32) != b.native_list_caller) return refuse(2);
    const auto owner = list - list_offset - b.owner_bytes, h = header(owner, b);
    if (!h || read<std::uint32_t>(h + 12) != (is_root?1u:2u) || read<std::uint32_t>(owner) != h+(is_root?root_offset:child_offset) ||
        read<std::uint64_t>(h + 16) != view().epoch || !span(b.fade, 1)) return refuse(3);
    const auto fx = c.r[18].sd[0], fy = c.r[17].sd[0];
    if (fx % 16 || fy % 16 || fx < 1728 * 16 || fy < 1824 * 16 ||
        fx > (1728 + 1616) * 16 || fy > (1824 + 1780) * 16) return refuse(4);
    const auto capture_view=view();
    const bool wide_child = !is_root && capture_view.view.widescreen;
    const int origin_x=int(fx/16-1728), origin_y=int(fy/16-1824);
    const int canvas_x=wide_child ? wide_text_left(origin_x) : origin_x;
    const auto canvas_width=wide_child ? unsigned(wide_text_right(origin_x)-canvas_x) : 432u;
    ui::Canvas canvas{canvas_x,origin_y,canvas_width,268,{},2};
    std::vector<ui::Quad> quads;
    const auto language = std::atomic_load_explicit(&pc_settings_text, std::memory_order_acquire);
    const auto original_raster = ui::rasterizer.load();
    ui::Glyph probe;
    const bool licensed = language && rasterize_independent_pc_glyph<16>(U' ', probe);
    const auto raster = !language ? original_raster :
        licensed ? rasterize_independent_pc_glyph<16> : language->bitmap;
    ::at1::pc_layout::Text modern_text;
    std::array<std::string,text_lines> modern_source;
    PointerSnapshot pointer;pointer.owner=owner;pointer.header=h;pointer.root=is_root;
    pointer.epoch=capture_view.epoch;pointer.wide=capture_view.view.widescreen;pointer.advanced=!is_root&&capture_view.view.advanced;pointer.audio=!is_root&&capture_view.view.audio;pointer.controls=!is_root&&capture_view.view.controls;pointer.controls_page=capture_view.view.controls_page;pointer.key_capture=capture_view.view.key_capture;
    pointer.walls_available=!is_root&&capture_view.view.walls_available;
    pointer.soundtrack_available=!is_root&&capture_view.view.soundtrack_available;
    pointer.packs=!is_root&&capture_view.view.packs;pointer.packs_available=!is_root&&capture_view.view.packs_available;
    pointer.frame=ps2::frame_count()+1;
    const auto pointer_environment=desktop_input::pointer_bridge().environment();
    pointer.viewport=pointer_environment.viewport_revision;
    if(is_root && root_draw.snapshot.owner==owner && root_draw.snapshot.header==h &&
       root_draw.snapshot.frame==pointer.frame && root_draw.snapshot.epoch==pointer.epoch &&
       root_draw.snapshot.viewport==pointer.viewport && root_draw.snapshot.wide==pointer.wide &&
       root_draw.context==context && root_draw.stack==sp) {
        for(unsigned slot=0;slot<pointer.original.size();++slot)
            pointer.original[slot]=root_display_target(root_draw.snapshot.original[slot],pointer.wide);
    }
    for (unsigned slot = 0; slot < (is_root?1u:text_lines); ++slot) {
        const unsigned i=is_root?text_lines:slot;
        const auto [x,y,size] = text_style(i);
        const auto expected = text_record(h,i,b,wide_child);
        const auto source = h + strings_offset + i * string_bytes;
        if (!std::equal(expected.begin(), expected.end(), PS2_RAM + list + slot * widget_bytes)) return refuse(5);
        std::string ascii;
        unsigned j = 0;
        for (; j < line_glyphs && read<std::uint8_t>(source + j * 2); ++j) {
            const auto pair = std::uint16_t(read<std::uint8_t>(source + j * 2) * 256 + read<std::uint8_t>(source + j * 2 + 1));
            const auto match = std::find(page_glyphs.begin(), page_glyphs.end(), pair);
            if (match == page_glyphs.end()) return refuse(6);
            ascii += char(32 + match - page_glyphs.begin());
        }
        if (read<std::uint8_t>(source + j * 2)) return refuse(7);
        std::u32string text;
        const auto first=quads.size();
        const bool row = !is_root && i>=1 && i<=rows;
        const auto draw_line = [&] {
            if (!row) return ui::line(text, wide_child ? 0 : x, y, raster, quads);
            const auto plate = child_plate(i - 1, wide_child);
            const int left = wide_child ? 0 : plate.x + 10;
            const int right = wide_child ? int(canvas.width) : plate.x + plate.width - 10;
            return draw_pc_row(text, left, right, y, raster, quads);
        };
        if (!pc_line(i, ascii, text, language ? &language->catalog : nullptr)) return refuse(8);
        if (modern_child) {
            modern_source[i]=ascii;
            if(i==0)modern_text.title=text;
            else if(i==text_lines-1)modern_text.note=text;
            else modern_text.rows[i-1]=text;
        } else if (!draw_line()) {
            if (!language) return refuse(8);
            // An edited line can exceed its pixel budget even with 30 glyphs.
            // Retry the built-in line with the same independent face.
            if (licensed) {
                if (!pc_line(i, ascii, text) || !draw_line()) return refuse(8);
            } else {
                // The host bitmap covers our built-in ASCII add-on text.
                text.assign(ascii.begin(), ascii.end());
                if (!draw_line()) return refuse(8);
            }
        }
        if (is_root || row) {
            if(!modern_child) {
                if (quads.size()==first) return refuse(8);
                auto &box=pointer.bounds[is_root?0:i-1];
                if (wide_child) box=plate_box(child_plate(i-1,true),origin_x,origin_y);
                else {
                    const auto left=canvas.x*24+ui::origin24(quads[first]),right=canvas.x*24+ui::right24(quads.back());
                    const auto screen_x=[&](std::int64_t x24) {
                        return int(pointer.wide?::at1::ui_coordinates::source::wide_numerator(x24,320*24):4*x24);
                    };
                    box={screen_x(left),pointer_units*(canvas.y+y),
                         screen_x(right),pointer_units*(canvas.y+y+14)};
                }
            }
            std::copy_n(PS2_RAM+source,61,pointer.text[is_root?0:i-1].begin());
        }
    }
    if (wide_child) {
        const auto selected=read<std::uint16_t>(owner+b.selected_offset);
        if (child_adjustable(capture_view.view,selected,read<std::uint64_t>(h+24)!=0)) {
            const auto p=child_plate(selected,true), left=child_arrow(p,false,true), right=child_arrow(p,true,true);
            if (child_chrome_at(h,arrow_slot,left,true) && child_chrome_at(h,arrow_slot+1,right,true)) {
                pointer.arrow_row=selected;
                pointer.arrows={plate_box(left,origin_x,origin_y),plate_box(right,origin_x,origin_y)};
            }
        }
    }
    if (read<std::uint32_t>(list + (is_root?1u:text_lines) * widget_bytes) || read<std::uint8_t>(b.fade) > 128) return refuse(9);
    if(modern_child) {
        namespace coordinates=::at1::ui_coordinates;
        if(!pointer_environment.published)return refuse(10);
        const auto space=coordinates::make_canvas({pointer_environment.client_width,pointer_environment.client_height,
            pointer_environment.drawable_width,pointer_environment.drawable_height,pointer.viewport});
        const auto selected=read<std::uint16_t>(owner+b.selected_offset);
        const bool adjustable=child_adjustable(capture_view.view,selected,read<std::uint64_t>(h+24)!=0);
        ::at1::window_ui::Canvas modern;
        ::at1::pc_layout::Layout layout;
        const auto compose=[&] {return ::at1::pc_layout::compose(space,pointer.frame,pointer.epoch,
            modern_text,selected,adjustable,read<std::uint8_t>(b.fade),raster,modern,layout);};
        if(!compose()) {
            if(!language)return refuse(10);
            // An edited label may exceed the native width or chosen alphabet.
            // Retry the complete built-in page with the same immutable face.
            for(unsigned i=0;i<text_lines;++i) {
                std::u32string text;
                if(licensed) {if(!pc_line(i,modern_source[i],text))return refuse(10);}
                else text.assign(modern_source[i].begin(),modern_source[i].end());
                if(i==0)modern_text.title=std::move(text);
                else if(i==text_lines-1)modern_text.note=std::move(text);
                else modern_text.rows[i-1]=std::move(text);
            }
            if(!compose())return refuse(10);
        }
        // The authenticated source hook retains its original flush/resume
        // protocol. Only the final owned layer is expressed in window units.
        if(c.r[31].d[0]!=b.native_list_resume)return 1;
        if(!::at1::window_ui::submit(modern)){pointer_pending_draw=false;return refuse(11);}
        pointer.native_canvas=true;pointer.canvas_space=space;
        pointer.logical_bounds=layout.rows;pointer.logical_arrows=layout.arrows;pointer.arrow_row=layout.arrow_row;
        const bool same=pointer_draw.native_canvas &&
            ::at1::pc_layout::same_space(pointer_draw.canvas_space,space) &&
            ::at1::pc_layout::same_rects(pointer_draw.logical_bounds,pointer.logical_bounds) &&
            ::at1::pc_layout::same_rects(pointer_draw.logical_arrows,pointer.logical_arrows) &&
            pointer_draw.arrow_row==pointer.arrow_row && pointer_draw.owner==pointer.owner &&
            pointer_draw.header==pointer.header && pointer_draw.epoch==pointer.epoch &&
            pointer_draw.wide==pointer.wide && pointer_draw.controls==pointer.controls &&
            pointer_draw.packs==pointer.packs && pointer_draw.packs_available==pointer.packs_available &&
            pointer_draw.controls_page==pointer.controls_page && pointer_draw.key_capture==pointer.key_capture &&
            pointer_draw.advanced==pointer.advanced && pointer_draw.audio==pointer.audio &&
            pointer_draw.walls_available==pointer.walls_available && pointer_draw.soundtrack_available==pointer.soundtrack_available &&
            pointer_draw.text==pointer.text;
        if(!same) {
            if(pointer_serial==UINT64_MAX){pointer_reset();return 2;}
            ++pointer_serial;
        }
        pointer.generation=pointer_serial;pointer_draw=pointer;pointer_binding=b;
        pointer_pending_draw=read<std::uint8_t>(b.fade)==128;
        return 2;
    }
    canvas.glyphs = std::move(quads);
    canvas.glyph_opacity = read<std::uint8_t>(b.fade);
    canvas.glyph_mode = true;
    if(ui::high_glyphs(canvas)) canvas.raster_scale=4;
    // This affine shapes the glyphs at the display aspect, not the layout.
    // The GPU integrates fractional coverage rather than rounding letters.
    canvas.wide_pc = pointer.wide;
    if (!ui::valid(canvas)) return refuse(10);
    // Caller-saved RA is a durable continuation marker. The real list saved its
    // original caller before this hook; no native pending pointer survives yield.
    if (c.r[31].d[0] != b.native_list_resume) return 1;
    const auto submit = ui::submitter.load();
    if (!submit || !submit(canvas)) { pointer_pending_draw=false;return refuse(11); }
    const bool same=!pointer_draw.native_canvas && pointer_draw.controls==pointer.controls && pointer_draw.packs==pointer.packs && pointer_draw.packs_available==pointer.packs_available && pointer_draw.controls_page==pointer.controls_page && pointer_draw.key_capture==pointer.key_capture && pointer_draw.advanced==pointer.advanced && pointer_draw.audio==pointer.audio && pointer_draw.walls_available==pointer.walls_available && pointer_draw.soundtrack_available==pointer.soundtrack_available &&
        pointer_draw.root==pointer.root && pointer_draw.owner==pointer.owner && pointer_draw.epoch==pointer.epoch &&
        pointer_draw.viewport==pointer.viewport && pointer_draw.wide==pointer.wide &&
        pointer_draw.bounds==pointer.bounds && pointer_draw.arrows==pointer.arrows && pointer_draw.arrow_row==pointer.arrow_row &&
        pointer_draw.text==pointer.text && pointer_draw.original==pointer.original;
    if (!same) {
        if (pointer_serial==UINT64_MAX) { pointer_reset();return 2; }
        ++pointer_serial;
    }
    pointer.generation=pointer_serial;pointer_draw=pointer;pointer_binding=b;
    pointer_pending_draw=canvas.glyph_opacity==128;
    return 2;
}

void release_page(Cpu &c, const PageBinding &b) {
    const auto h = c.r[29].w[0];
    if (h < b.owner_bytes || !header(h - b.owner_bytes, b) ||
        c.r[31].d[0] != read<std::uint64_t>(h+40)) return;
    pointer_reset();
    put(h, std::uint32_t(0));
    c.r[29].sd[0] = static_cast<std::int32_t>(h + extra_bytes);
}
bool pointer_live() {
    const auto &p=pointer_draw;const auto state=view();
    return p.generation && state.view.available && state.epoch==p.epoch &&
        state.view.widescreen==p.wide && (p.root||(state.view.controls==p.controls&&state.view.packs==p.packs&&state.view.packs_available==p.packs_available&&state.view.controls_page==p.controls_page&&state.view.key_capture==p.key_capture&&state.view.advanced==p.advanced&&state.view.audio==p.audio&&state.view.walls_available==p.walls_available&&state.view.soundtrack_available==p.soundtrack_available)) && header(p.owner,pointer_binding)==p.header &&
        read<std::uint32_t>(p.header+12)==(p.root?1u:2u) &&
        read<std::uint32_t>(p.owner)==p.header+(p.root?root_offset:child_offset);
}
namespace {
bool native_pointer_space_matches(const PointerSnapshot &p) {
    if(!p.native_canvas)return true;
    const auto env=desktop_input::pointer_bridge().environment();
    const auto current=::at1::ui_coordinates::make_canvas({env.client_width,env.client_height,
        env.drawable_width,env.drawable_height,env.viewport_revision});
    return !p.root && env.published && ::at1::ui_coordinates::valid(current) &&
        ::at1::pc_layout::same_space(current,p.canvas_space);
}
bool pointer_matches(const PointerSnapshot &p) {
    if (g_watch_on || !pointer_live() || p.generation!=pointer_draw.generation ||
        p.native_canvas!=pointer_draw.native_canvas || !native_pointer_space_matches(p) ||
        (p.native_canvas&&(!::at1::pc_layout::same_space(p.canvas_space,pointer_draw.canvas_space) ||
            !::at1::pc_layout::same_rects(p.logical_bounds,pointer_draw.logical_bounds) ||
            !::at1::pc_layout::same_rects(p.logical_arrows,pointer_draw.logical_arrows))) ||
        p.viewport!=pointer_draw.viewport || read<std::uint64_t>(p.header+24) ||
        !span(pointer_binding.fade,1) || read<std::uint8_t>(pointer_binding.fade)!=128) return false;
    for(unsigned i=0;i<(p.root?1u:7u);++i)if(!std::equal(p.text[i].begin(),p.text[i].end(),
        PS2_RAM+p.header+strings_offset+(p.root?9:i+1)*string_bytes))return false;
    if (!p.root && p.wide) {
        for(unsigned i=0;i<rows;++i)if(!child_chrome_at(p.header,i,child_plate(i,true),false))return false;
        if (p.arrow_row<rows) {
            const auto selected=read<std::uint16_t>(p.owner+pointer_binding.selected_offset);
            if (selected!=p.arrow_row || !child_adjustable(view().view,selected,false))return false;
            const auto plate=child_plate(selected,true);
            if(!child_chrome_at(p.header,arrow_slot,child_arrow(plate,false,true),true) ||
               !child_chrome_at(p.header,arrow_slot+1,child_arrow(plate,true,true),true))return false;
        }
    }
    if(p.root)for(unsigned i=0;i<20;++i)if(p.original[i].shown) {
        RootTarget now;if(!root_source(p.header,pointer_binding,i,now) || now.source!=p.original[i].source)return false;
    }
    return true;
}
bool pointer_take(unsigned &row,bool &cancel,int *step,int *level) {
    auto &bridge=desktop_input::pointer_bridge();const auto env=bridge.environment();
    const auto frame=ps2::frame_count();const auto p=pointer_shown;
    if (!pointer_surface) return false;
    if (frame!=ps2::frames_run() || !pointer_matches(p) || !env.focused ||
        (p.native_canvas&&!::at1::window_ui::presented(p.frame,p.viewport,p.epoch)) ||
        env.widescreen!=p.wide || env.viewport_revision!=p.viewport || frame<p.frame || frame-p.frame>2) {
        pointer_revoke();bridge.clear();return false; // never replay a refused click later
    }
    desktop_input::PointerCommand cmd;
    while(bridge.take(frame,pointer_surface,cmd)) {
        if(cmd.action==desktop_input::PointerAction::position) {
            if(!p.root || !level || !cmd.gesture || cmd.target<4 || cmd.target>5)continue;
            const auto &target=p.original[18+cmd.target-4];if(!target.shown)continue;
            const auto &r=target.bounds64;
            const auto x=std::int64_t(cmd.x)*640*64-std::int64_t(r[0])*65536;
            const auto extent=std::int64_t(r[2]-r[0])*65536;
            if(extent<=0)continue;
            *level=int(std::clamp((x*100+extent/2)/extent,std::int64_t(0),std::int64_t(100)));
            row=cmd.target;cancel=false;if(step)*step=1;
            pointer_revoke();return true;
        }
        if(cmd.action==desktop_input::PointerAction::cancel){if(p.root)continue;cancel=true;pointer_revoke();bridge.clear();return true;}
        // Compare fixed-point intervals directly in the normalized viewport.
        const auto within=[&](const std::array<int,4> &r) {
            return ::at1::ui_coordinates::source::normalized_hit(cmd.x,cmd.y,r,pointer_units);
        };
        if(cmd.action==desktop_input::PointerAction::activate && p.arrow_row<rows)
            for(unsigned i=0;i<p.arrows.size();++i)if(p.native_canvas?
                ::at1::pc_layout::hit(p.canvas_space,p.logical_arrows[i],cmd.x,cmd.y):within(p.arrows[i])) {
                row=p.arrow_row;cancel=false;if(step)*step=i?1:-1;pointer_revoke();bridge.clear();return true;
            }
        for(unsigned i=0;i<(p.root?1u:7u);++i){const auto &r=p.bounds[i];
            const bool adjustment=cmd.action==desktop_input::PointerAction::increment || cmd.action==desktop_input::PointerAction::decrement;
            if(adjustment && (p.packs || (p.controls && i<4) || p.root || i>=5 || navigation_command(row_commands(p.advanced,p.audio,p.walls_available,p.soundtrack_available,p.controls,p.packs,p.packs_available)[i])))continue; // never scroll Apply/Back/page navigation
            if(p.native_canvas?::at1::pc_layout::hit(p.canvas_space,p.logical_bounds[i],cmd.x,cmd.y):within(r)){
                row=i;cancel=false;if(step)*step=cmd.action==desktop_input::PointerAction::decrement?-1:1;pointer_revoke();bridge.clear();return true;
            }
        }
        if(p.root)for(unsigned i=0;i<18;++i)if(p.original[i].shown) {
            const auto &r=p.original[i].bounds64;
            if(::at1::ui_coordinates::source::normalized_hit(cmd.x,cmd.y,r,64)) {
                row=(i<6?i:(i-6)/2)+1;cancel=false;if(step)*step=cmd.action==desktop_input::PointerAction::decrement?-1:
                    cmd.action==desktop_input::PointerAction::increment?1:i<6?0:(i%2?1:-1);
                pointer_revoke();bridge.clear();return true;
            }
        }
    }
    return false;
}
}
bool pointer_collect(std::uint64_t frame,std::uint64_t viewport,PointerSnapshot &out) {
    const bool valid=pointer_pending_draw && pointer_draw.frame==frame && pointer_draw.viewport==viewport && pointer_matches(pointer_draw);
    pointer_pending_draw=false;if(valid)out=pointer_draw;return valid;
}
bool pointer_present(const PointerSnapshot &p,std::uint64_t surface) {
    if(!surface || !pointer_matches(p))return false;
    // A game-picture ACK cannot grant clicks to a missing/rejected native
    // layer. Render records this exact ticket only after successful present.
    if(p.native_canvas&&!::at1::window_ui::presented(p.frame,p.viewport,p.epoch)) {
        pointer_revoke();navigation_revoke();return false;
    }
    pointer_shown=p;pointer_surface=surface;
    navigation_owner={p.owner,p.header,p.root?1u:2u,p.epoch,p.viewport,p.wide,p.advanced,p.audio,p.controls,p.packs,p.packs_available,p.controls_page,p.key_capture};
    navigation_renew(p.owner,p.header,pointer_binding,true);return true;
}
void pointer_revoke(){pointer_shown={};pointer_surface=0;}
void navigation_revoke(){navigation_reset();}

}
