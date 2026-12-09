#include "at1_text_renderer.hpp"
#include "at1_system_menu.hpp"
#include "at1_pc_settings_model.hpp"
#include "at1_source_menu_registry.hpp"
#include "ps2/cpu.hpp"
#include "ps2/mmi.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include "desktop_pointer.hpp"
#include "at1_input_prompts.hpp"
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <cstdio>
#include <memory>
#include <optional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include "at1_font_profiles.hpp"
#include "at1_caption_outline.hpp"
#ifdef _WIN32
#include "at1_font_raster.hpp"
#endif

namespace ps2::at1_system_menu {
namespace {
bool span(std::uint32_t address, std::uint32_t bytes) {
    return address < kRamSize && bytes <= kRamSize - address;
}
template <class T> T read(std::uint32_t address) {
    T result;
    std::memcpy(&result,ram_access_range(address,sizeof result),sizeof result);
    return result;
}
template <class T> void write(std::uint32_t address, T value) {
    ps2::store_ram(address, value);
}
}

void resume_widgets(Cpu &c, const Binding &binding) {
    const auto &layout = binding.layout;
    const auto widgets = c.r[11].w[0];
    for (;;) {
        const bool selected = c.r[13].d[0] == c.r[15].d[0];
        const auto row = 4 * c.r[13].w[0];
        const auto visibility = selected ? std::uint16_t(0) : c.r[12].h[0];
        const auto stride = c.r[selected ? 9 : 10].w[0];
        const auto highlight = c.r[selected ? 3 : 6].w[0] + row;
        const auto arrow = c.r[selected ? 5 : 7].w[0] + row;
        st16(widgets + ld32(highlight) * stride + layout.visibility_offset, visibility);
        st16(widgets + ld32(arrow) * stride + layout.visibility_offset, visibility);
        const auto last_arrow = ld32(arrow);
        mmi::mult(c, 0, last_arrow, stride);
        st16(widgets + c.lo.w[0] + layout.stride + layout.visibility_offset, visibility);
        c.r[14].sd[0] = std::int32_t(arrow);
        c.r[13].sd[0] = std::int32_t(c.r[13].w[0] + 1);
        c.budget -= selected ? 21 : 20;
        if (c.r[13].sd[0] >= 6) break;
        c.r[15].sd[0] = std::int16_t(ld16(c.r[4].w[0] + binding.selected_offset));
        if (c.budget < 0 && preempt(c)) {
            c.pc = 0x002cd898u | kUnwind;
            return;
        }
    }
    const auto settings = c.r[8].w[0];
    for (unsigned i = 0; i < layout.choices.size(); ++i) {
        const auto table = c.r[28].w[0] + binding.choice_tables[i] - binding.global_pointer;
        st32(widgets + layout.choices[i], ld32(table + 4 * ld8(settings + i)));
    }
    const auto extent = std::int32_t(layout.extent), divisor = std::int32_t(layout.divisor);
    c.r[12].sd[0] = extent;
    c.r[13].sd[0] = divisor;
    for (const auto &meter : layout.meters) {
        st32(widgets + meter.baseline_offset, meter.baseline);
        const auto level = [&] { return std::int8_t(ld8(settings + meter.setting)); };
        st32(widgets + meter.fill_offset, level() * extent / divisor);
        const auto scaled = level() * extent;
        c.r[14].sd[0] = c.lo.sd[0] = scaled / divisor;
        c.hi.sd[0] = scaled % divisor;
        st16(widgets + meter.knob_offset, ld16(widgets + meter.origin_offset) +
             std::uint32_t(c.r[14].w[0]) + layout.knob_bias);
        st32(widgets + meter.value_offset, level());
    }
    for (auto offset : layout.modes) {
        c.r[15].sd[0] = std::int8_t(ld8(settings + 5));
        st16(widgets + offset, c.r[15].h[0]);
    }
    c.budget -= 70;
    c.pc = c.r[31].w[0];
}

void prepare(Cpu &c, const Binding &binding) {
    c.r[11].sd[0] = std::int32_t(ld32(c.r[4].w[0]));
    c.r[8].sd[0] = binding.settings;
    c.r[13].d[0] = 0;
    c.r[3].sd[0] = c.r[6].sd[0] = binding.selection_table;
    c.r[5].sd[0] = c.r[7].sd[0] = binding.arrow_table;
    c.r[9].sd[0] = c.r[10].sd[0] = binding.layout.stride;
    c.r[12].sd[0] = -1;
    c.r[15].sd[0] = std::int16_t(ld16(c.r[4].w[0] + binding.selected_offset));
    c.budget -= 14;
    resume_widgets(c, binding);
}
}

// The page owns only an extension of the original wrapper's guest stack. There
// is no global template edit, guest heap reservation, host-rendered overlay, or
// untracked pointer that survives a guest save-state restore.
namespace ps2::at1_system_menu {
// One EE preparation owns the values, derived guest witnesses and action map
// that will be drawn together. A late host publication affects the next page,
// never half of a page already travelling toward the presentation ACK. Retail
// list traversal may yield across VBlank: the draw owns the source frame, while
// this page remains valid with its admitted owner/epoch and guest witnesses.
struct PreparedPage {
    ::at1::pc_settings::Page model;
    std::uint32_t owner{},header{};
    std::uint64_t epoch{},completed{};
};
namespace {
using PcSettingsText = ::at1::pc_settings_text::Catalog;
std::mutex pc_settings_text_mutex;
std::shared_ptr<const PcSettingsText> pc_settings_text;
constexpr std::uint32_t extra_bytes = 6144, magic = 0x32504353;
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
constexpr unsigned help_index = rows + 1, entry_index = text_lines;
constexpr unsigned line_glyphs = 30;
// One logical face size throughout the native menu. The quad ABI maps both
// 24px and 96px atlases onto this cell; neither the raster grid nor the width
// of a localized label is allowed to change it.
constexpr unsigned glyph_pixels = 14;
// Reserve a consistent footer below all seven possible rows, clear of the
// final type-25 bezel (30 logical pixels tall, versus the 26px fill).
constexpr unsigned help_y = 302, help_pitch = glyph_pixels, child_canvas_y = 4, canvas_height = 342;
constexpr unsigned help_caption_inset_y = 8; // inside the unscaled Sound-frame caps
// The source surface is 640 pixels wide even at a 16:9 presentation.
constexpr unsigned child_canvas_width = 432, wide_child_canvas_width = 456;
struct Plate { std::uint16_t x, y, width, height; };
// Widget 40, the retail STEREO information card, is (142,190,262,126).
// Center the seventh entry beneath it, leaving the full Sound frame intact.
constexpr Plate entry_plate{142+(262-132)/2,190+126+10,132,26};
constexpr int wide_left = 43, wide_step = 4, wide_width = 384;
constexpr Plate row_plate(unsigned row) {
    return {std::uint16_t(56 + 6 * row), std::uint16_t(27 + 38 * row), 322, 26};
}
constexpr Plate help_plate(const PageBinding &b, bool wide = false) {
    return {std::uint16_t(wide ? wide_left + wide_step*(rows-1) : b.pc_help[0]),
            help_y, std::uint16_t(wide ? wide_width : b.pc_help[1]),
            std::uint16_t(2*help_caption_inset_y + help_pitch + glyph_pixels)};
}

constexpr bool help_layout_valid(const PageBinding &b) {
    const auto [x,width,inset_x,inset_y] = b.pc_help;
    return x < 432 && width <= 432-x && inset_x <= width/2 &&
        width-2*inset_x >= ((line_glyphs+1)/2)*glyph_pixels &&
        inset_y >= help_caption_inset_y;
}
// Keep the original chrome and a shallow stagger in source coordinates.
// The native scene projects these sprites and the glyph canvas together.
constexpr Plate child_plate(unsigned i, bool wide) {
    auto p = row_plate(i);
    if (wide) {
        p.x = std::uint16_t(wide_left + wide_step * i);
        p.width = wide_width;
    }
    return p;
}
constexpr int arrow_width = 16, arrow_height = 20, wide_arrow_gap = 4;
constexpr Plate child_arrow(Plate p, bool right, bool wide) {
    const int x = right ? p.x+p.width+wide_arrow_gap :
        (wide ? p.x-wide_arrow_gap-arrow_width : p.x-21);
    return {std::uint16_t(x), std::uint16_t(p.y+3), arrow_width, arrow_height};
}
enum class TextRole { entry, heading, row, help };
struct TextStyle { std::uint16_t x, y; unsigned size; TextRole role; };
constexpr TextStyle text_style(unsigned i, const PageBinding &b, bool wide = false) {
    if (i == entry_index)
        return {entry_plate.x+10, entry_plate.y+(entry_plate.height-glyph_pixels)/2,
                glyph_pixels,TextRole::entry};
    if (i == 0) return {std::uint16_t(child_plate(0,wide).x + 10),child_canvas_y,glyph_pixels,TextRole::heading};
    constexpr unsigned size = glyph_pixels;
    if (i == help_index)
        return {std::uint16_t(help_plate(b,wide).x + b.pc_help[2]),
                std::uint16_t(help_y + help_caption_inset_y), size, TextRole::help};
    const auto plate = child_plate(i-1,wide);
    return {std::uint16_t(plate.x + 10),std::uint16_t(plate.y + (plate.height-size)/2),size,TextRole::row};
}

static_assert(line_glyphs==::at1::pc_settings::source_line_glyphs);
enum Chrome : unsigned { plate, selection, bezel, arrow_left, arrow_right };
constexpr unsigned sprite_bytes = 20, slice_bytes = 9 * sprite_bytes;
constexpr auto help_frame_offset = child_text_offset + text_lines * widget_bytes + 4;
static_assert(help_frame_offset + slice_bytes <= extra_bytes);
static_assert(help_y + help_caption_inset_y + help_pitch + glyph_pixels <= child_canvas_y + canvas_height);
static_assert(help_layout_valid(PageBinding{}));
static_assert(line_glyphs + 1 <= string_bytes);
// Japanese PC punctuation and ASCII value glyphs use the retail bank-0 ink.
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
// Executable-bound 24x24 bank 0 (see the original 13153c/131440 lookup/copy).
// This covers only authored PC-menu Japanese; it is not a replacement locale
// or bank for gameplay. Indices are checked against the original byte pairs.
struct RetailGlyph { char32_t scalar; std::uint16_t pair, index; };
constexpr RetailGlyph pc_japanese_glyphs[]{
    {U'×',0x817e,293}, {U'…',0x8163,266}, {U'□',0x81a0,325}, {U'△',0x81a2,327},
    {U'○',0x819b,320}, {U'、',0x8141,233}, {U'。',0x8142,234}, {U'あ',0x82a0,11},
    {U'い',0x82a2,13}, {U'え',0x82a6,17}, {U'か',0x82a9,20}, {U'が',0x82aa,21},
    {U'き',0x82ab,22}, {U'く',0x82ad,24}, {U'け',0x82af,26}, {U'こ',0x82b1,28},
    {U'さ',0x82b3,30}, {U'し',0x82b5,32}, {U'じ',0x82b6,33}, {U'す',0x82b7,34},
    {U'ず',0x82b8,35}, {U'せ',0x82b9,36}, {U'た',0x82bd,40}, {U'だ',0x82be,41},
    {U'ち',0x82bf,42}, {U'て',0x82c4,47}, {U'で',0x82c5,48}, {U'と',0x82c6,49},
    {U'ど',0x82c7,50}, {U'な',0x82c8,51}, {U'に',0x82c9,52}, {U'の',0x82cc,55},
    {U'は',0x82cd,56}, {U'へ',0x82d6,65}, {U'ほ',0x82d9,68}, {U'ま',0x82dc,71},
    {U'み',0x82dd,72}, {U'め',0x82df,74}, {U'も',0x82e0,75}, {U'や',0x82e2,77},
    {U'ら',0x82e7,82}, {U'り',0x82e8,83}, {U'る',0x82e9,84}, {U'れ',0x82ea,85},
    {U'わ',0x82ed,88}, {U'を',0x82f0,91}, {U'ん',0x82f1,92}, {U'ァ',0x8340,93},
    {U'ア',0x8341,94}, {U'ィ',0x8342,95}, {U'イ',0x8343,96}, {U'ウ',0x8345,98},
    {U'ォ',0x8348,101}, {U'オ',0x8349,102}, {U'カ',0x834a,103}, {U'キ',0x834c,105},
    {U'ク',0x834e,107}, {U'ゲ',0x8351,110}, {U'サ',0x8354,113}, {U'シ',0x8356,115},
    {U'ジ',0x8357,116}, {U'ス',0x8358,117}, {U'ズ',0x8359,118}, {U'ソ',0x835c,121},
    {U'タ',0x835e,123}, {U'ダ',0x835f,124}, {U'ッ',0x8362,127}, {U'テ',0x8365,130},
    {U'デ',0x8366,131}, {U'ド',0x8368,133}, {U'ナ',0x8369,134}, {U'バ',0x836f,140},
    {U'フ',0x8374,145}, {U'ペ',0x8379,150}, {U'ム',0x8380,156}, {U'リ',0x838a,166},
    {U'ル',0x838b,167}, {U'ロ',0x838d,169}, {U'ン',0x8393,175}, {U'ー',0x815b,176},
    {U'一',0x88ea,488}, {U'上',0x8fe3,726}, {U'下',0x89ba,597}, {U'不',0x9573,894},
    {U'中',0x9286,383}, {U'了',0x97b9,1031}, {U'他',0x91bc,810}, {U'以',0x88c8,901},
    {U'体',0x91cc,380}, {U'作',0x8dec,471}, {U'使',0x8e67,446}, {U'保',0x95db,1545},
    {U'倍',0x947b,493}, {U'値',0x926c,978}, {U'側',0x91a4,1297}, {U'像',0x919c,1348},
    {U'元',0x8cb3,669}, {U'先',0x90e6,550}, {U'全',0x9153,433}, {U'内',0x93e0,632},
    {U'再',0x8dc4,450}, {U'処',0x8f88,1394}, {U'出',0x8f6f,461}, {U'分',0x95aa,799},
    {U'切',0x90d8,503}, {U'別',0x95ca,425}, {U'前',0x914f,710}, {U'力',0x97cd,412},
    {U'加',0x89c1,746}, {U'効',0x8cf8,448}, {U'動',0x93ae,612}, {U'原',0x8cb4,859},
    {U'取',0x8ee6,653}, {U'可',0x89c2,456}, {U'右',0x8945,400}, {U'合',0x8d87,436},
    {U'同',0x93af,706}, {U'名',0x96bc,445}, {U'器',0x8aed,407}, {U'回',0x89f1,621},
    {U'基',0x8aee,913}, {U'場',0x8fea,462}, {U'壁',0x95c7,609}, {U'声',0x90ba,864},
    {U'変',0x95cf,458}, {U'大',0x91e5,600}, {U'存',0x91b6,798}, {U'定',0x92e8,397},
    {U'寸',0x90a1,1928}, {U'対',0x91ce,755}, {U'小',0x8fac,633}, {U'少',0x8fad,583},
    {U'左',0x8db6,926}, {U'序',0x8f98,1502}, {U'度',0x9378,704}, {U'式',0x8eae,1368},
    {U'待',0x91d2,918}, {U'復',0x959c,737}, {U'必',0x954b,943}, {U'応',0x899e,1045},
    {U'戻',0x96df,485}, {U'択',0x91f0,1264}, {U'押',0x899f,979}, {U'拡',0x8a67,2103},
    {U'持',0x8e9d,480}, {U'指',0x8e77,396}, {U'描',0x9560,1604}, {U'操',0x9180,1005},
    {U'数',0x9094,473}, {U'新',0x9056,658}, {U'方',0x95fb,809}, {U'日',0x93fa,750},
    {U'明',0x96be,386}, {U'時',0x8e9e,404}, {U'曲',0x8bc8,1492}, {U'更',0x8d58,862},
    {U'替',0x91d6,1357}, {U'最',0x8dc5,495}, {U'有',0x974c,1023}, {U'期',0x8afa,501},
    {U'未',0x96a2,803}, {U'本',0x967b,594}, {U'枚',0x9687,1396}, {U'果',0x89ca,449},
    {U'枠',0x9867,2076}, {U'柄',0x95bf,1508}, {U'楽',0x8a79,838}, {U'標',0x9557,1181},
    {U'機',0x8b40,883}, {U'次',0x8e9f,699}, {U'正',0x90b3,721}, {U'比',0x94e4,1363},
    {U'消',0x8fc1,482}, {U'済',0x8dcf,915}, {U'減',0x8cb8,937}, {U'準',0x8f80,763},
    {U'無',0x96b3,642}, {U'率',0x97a6,494}, {U'理',0x979d,643}, {U'生',0x90b6,464},
    {U'用',0x9770,447}, {U'画',0x89e6,837}, {U'略',0x97aa,1648}, {U'直',0x92bc,722},
    {U'省',0x8fc8,1944}, {U'確',0x8a6d,1116}, {U'示',0x8ea6,1148}, {U'秒',0x9562,1199},
    {U'移',0x88da,1034}, {U'章',0x8fcd,402}, {U'等',0x9399,1150}, {U'細',0x8dd7,1272},
    {U'終',0x8f49,785}, {U'絵',0x8a47,964}, {U'維',0x88db,1570}, {U'縮',0x8f6b,1425},
    {U'自',0x8ea9,733}, {U'行',0x8d73,678}, {U'表',0x955c,781}, {U'補',0x95e2,1459},
    {U'要',0x9776,944}, {U'解',0x89f0,738}, {U'言',0x8cbe,664}, {U'設',0x90dd,1010},
    {U'試',0x8e8e,717}, {U'詳',0x8fda,1271}, {U'認',0x9446,1195}, {U'語',0x8cea,1857},
    {U'起',0x8b4e,782}, {U'軽',0x8c79,1672}, {U'追',0x92c7,603}, {U'途',0x9372,772},
    {U'速',0x91ac,1248}, {U'進',0x9069,1017}, {U'遅',0x9278,1302}, {U'適',0x934b,1318},
    {U'選',0x9149,1263}, {U'部',0x9594,613}, {U'量',0x97ca,1241}, {U'開',0x8a4a,707},
    {U'間',0x8ad4,405}, {U'限',0x8cc0,502}, {U'非',0x94f1,1175}, {U'面',0x96ca,774},
    {U'音',0x89b9,620}, {U'頻',0x9570,1557}, {U'（',0x8169,272}, {U'）',0x816a,273},
    {U'／',0x815e,261},
};
bool rasterize_japanese_pc_glyph(char32_t scalar, at1::native_ui::Glyph &out) {
    constexpr unsigned list_pointer=0x58de80, bank_pointer=0x58dea8;
    constexpr unsigned retail_list=0x644ef0, retail_bank=0x6460c0, count=2279;
    if (!span(list_pointer,4) || !span(bank_pointer,4) ||
        read<std::uint32_t>(list_pointer)!=retail_list || read<std::uint32_t>(bank_pointer)!=retail_bank ||
        !span(retail_list,count*2) || !span(retail_bank,count*288)) return false;
    unsigned index, pair;
    const auto at = [](unsigned i) {
        const auto *pair=ram_access_range(retail_list+2*i,2);
        return unsigned(pair[0])*256 + pair[1];
    };
    const bool ascii = scalar >= 32 && scalar < 127;
    if (ascii) {
        pair = page_glyphs[scalar-32];
        for (index=0; index<count && at(index)!=pair; ++index) {}
        if (index==count) return false;
    } else {
        const auto glyph=std::lower_bound(std::begin(pc_japanese_glyphs),std::end(pc_japanese_glyphs),scalar,
            [](RetailGlyph g,char32_t value){return g.scalar<value;});
        if (glyph==std::end(pc_japanese_glyphs) || glyph->scalar!=scalar || glyph->index>=count || at(glyph->index)!=glyph->pair)
            return false;
        index=glyph->index;
    }
    out={};
    const auto *tile=ram_access_range(retail_bank+288*index,288);
    if (!ascii) {
        std::copy_n(tile,288,out.alpha4.begin());
        out.advance=24;
        return true;
    }
    // Retail fullwidth digits/Latin still have excess side bearings in the
    // new value columns. Trim only their horizontal whitespace; never resize
    // ink or alter the common source baseline. Japanese retains cell advances.
    const auto px = [tile](int x,int y) { return (tile[12*y+x/2]>>(4*(x%2)))&15u; };
    int left=24,right=0;
    for (int y=0;y<24;++y) for (int x=0;x<24;++x) if(px(x,y)) { left=std::min(x,left);right=std::max(x+1,right); }
    if (left==24) { out.advance=8; return true; }
    const int ink=right-left;
    for (int y=0;y<24;++y) for (int x=0;x<ink;++x)
        out.alpha4[12*y+x/2]|=std::uint8_t(px(x+left,y)<<(4*(x%2)));
    out.advance=std::min(24,ink+3);
    return true;
}
// Header: magic, owner, incoming SP, phase, epoch(u64), pending(u64), command.
std::mutex host_mutex;
HostView host_view;
HostRequest request;
std::uint64_t epoch = 1, sequence = 0, completed = 0;
bool queued = false, taken = false, completion_ok = false;
std::shared_ptr<const PreparedPage> prepared_page;
PointerSnapshot pointer_draw{}, pointer_shown{};
PageBinding pointer_binding{};
std::uint64_t pointer_serial{}, pointer_surface{};
bool pointer_pending_draw=false;
// Consecutive, completed source frames sharing the same native action map.
// Unchanged pages can outlive the short queue of individual EE submissions.
struct PointerRun { std::uint64_t first{}, last{}, generation{}; };
PointerRun pointer_run{};
std::uint64_t pointer_shown_through{}, pointer_focus_frame{};
std::optional<unsigned> pointer_hover_selection;
struct NavigationOwner {std::shared_ptr<const PreparedPage> page;std::uint64_t viewport{};} navigation_owner;
void navigation_reset(){navigation_owner={};desktop_input::keyboard_navigation().revoke();}
void navigation_renew(std::uint32_t,std::uint32_t,const PageBinding &,bool admit=false);
struct RootDraw {PointerSnapshot snapshot{};std::uint32_t context{},stack{},widget{};int slot=-1;} root_draw;
struct MouseAdjustment { std::uint32_t owner{},header{},row{},mask{};std::uint64_t epoch{},frame{},viewport{};bool wide{}; int level=-1; RootTarget source{}; } mouse_adjustment,level_adjustment;
void pointer_reset() { prepared_page.reset();pointer_run={};pointer_shown_through=pointer_focus_frame=0;pointer_hover_selection.reset();navigation_reset();root_draw={};mouse_adjustment={};level_adjustment={};pointer_draw={}; pointer_shown={}; pointer_surface=0; pointer_pending_draw=false; }
bool pointer_take(unsigned &, bool &, int * = nullptr,int * = nullptr, bool * = nullptr);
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
       !::at1::source_ui::title_object(o,read<std::uint32_t>))return false;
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
constexpr std::uint32_t string_address(std::uint32_t h, unsigned index) {
    return h + strings_offset + index * string_bytes;
}
void string(std::uint32_t h, unsigned index, std::string_view value) {
    const auto address = string_address(h,index);
    for (unsigned i=0; i<=2*line_glyphs; ++i) {
        const auto ch = i>=line_glyphs || i>=value.size() ? 0 : static_cast<unsigned char>(value[i]);
        put(address+i,std::uint8_t(ch==0 ? 0 : ch>=32 && ch<127 ? ch : '?'));
    }
}
constexpr std::uint16_t native_text_marker = 0xffff;
std::array<std::uint8_t,widget_bytes> text_record(std::uint32_t h, unsigned index, const PageBinding &b, bool wide = false) {
    auto record = b.text_widget;
    const auto style = text_style(index,b,wide);
    ps2::store(record.data() + 4, style.x); ps2::store(record.data() + 6, style.y);
    // Original list still owns order and its terminating zero pointer. These
    // private records are invisible to that dispatcher even when the native
    // compositor refuses; neither their type nor their bytes are guest text.
    ps2::store(record.data() + 8, native_text_marker);
    ps2::store(record.data() + 12, native_text_marker);
    ps2::store(record.data() + 20, std::uint32_t(style.size));
    ps2::store(record.data() + 24, string_address(h,index));
    ps2::store(record.data() + 28, std::uint32_t(0));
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
bool chrome_descriptor_valid(std::uint32_t source, Chrome art) {
    return source && span(source,chrome_bytes(art));
}
void place_chrome(std::uint32_t addr, Plate p, bool visible) {
    put(addr + 4, p.x); put(addr + 6, p.y);
    put(addr + 8, std::uint16_t(visible ? 0 : 0xffff));
}
void prepare_root_entry(std::uint32_t h, const PageBinding &b, bool selected) {
    const auto address=h+root_offset+b.widget_bytes;
    const auto art=selected ? selection : plate;
    copy(address,b.pc_chrome.data()+art*widget_bytes,widget_bytes);
    place_chrome(address,entry_plate,true);
    put(address+16,std::uint32_t(entry_plate.width));
    put(address+20,std::uint32_t(entry_plate.height));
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
        const auto p = i == rows ? help_plate(b) : row_plate(i);
        skin_widget(i, plate, p, true);
        skin_widget(bezel_slot + i, bezel, p, i != rows);
    }
    // Keep the original fill and layer the independently authored Sound
    // edge above it. The private nine-slice never references speaker art.
    if (ps2::load<std::uint16_t>(b.pc_help_frame.data())) {
        const auto address = list + (bezel_slot + rows) * widget_bytes;
        skin_widget(bezel_slot + rows, plate, help_plate(b), true);
        copy(h + help_frame_offset, b.pc_help_frame.data(), slice_bytes);
        put(address, h + help_frame_offset);
    }
    skin_widget(highlight_slot, selection, row_plate(0), false);
    skin_widget(arrow_slot, arrow_left, {}, false);
    skin_widget(arrow_slot + 1, arrow_right, {}, false);
    for (unsigned i = 0; i < text_lines; ++i)
        text_widget(h + child_text_offset + i * widget_bytes, h, i, b);
    put(h + child_text_offset + text_lines * widget_bytes, std::uint32_t(0));
    string(h,help_index,{});
}
bool child_adjustable(const HostView &v, unsigned selected, bool waiting) {
    const auto p=::at1::pc_settings::layout(v);
    return v.section != Section::controls && !waiting && !v.preview && !v.recovery && selected+1<p.count &&
        p.actions[selected]!=Command::apply && adjustment_command(p.actions[selected]) &&
        setting_enabled(p.actions[selected],v.fullscreen);
}
bool child_chrome_at(std::uint32_t h,unsigned slot,Plate p,bool arrow) {
    const auto addr=h+child_offset+slot*widget_bytes;
    if (read<std::uint16_t>(addr+4)!=p.x || read<std::uint16_t>(addr+6)!=p.y || read<std::uint16_t>(addr+8)) return false;
    if (!arrow) return read<std::uint32_t>(addr+16)==p.width && read<std::uint32_t>(addr+20)==p.height;
    const auto sprite=read<std::uint32_t>(addr);
    return chrome_descriptor_valid(sprite,arrow_left) && read<std::uint16_t>(sprite+10)==p.width &&
        read<std::uint16_t>(sprite+12)==p.height;
}
constexpr int presented_x24(std::int64_t x24,bool wide,float x_scale=::at1::camera::active_x_scale()) {
    // Map only the hit edge in fixed96, not the size of the authored widget.
    return int(wide ? ::at1::ui_coordinates::source::wide_numerator(x24,320*24,x_scale) : 4*x24);
}
constexpr std::array<int,4> plate_box(Plate p,int x,int y,bool wide,float x_scale) {
    return {presented_x24(24*(x+p.x),wide,x_scale),pointer_units*(y+p.y),
            presented_x24(24*(x+p.x+p.width),wide,x_scale),pointer_units*(y+p.y+p.height)};
}
void decorate_child_chrome(std::uint32_t h, const PageBinding &b, const HostView &v,
                           unsigned selected, bool waiting) {
    const auto list = h + child_offset;
    const auto place = [&](unsigned slot, Chrome art, Plate p, bool visible) {
        const auto addr = list + slot * widget_bytes;
        const auto source = chrome_source(b,art);
        put(addr,source);
        if (art < arrow_left) put(addr + 16, std::uint32_t(p.width));
        place_chrome(addr, p, visible);
    };
    const auto count=::at1::pc_settings::layout(v).count;
    for (unsigned i = 0; i < rows; ++i) {
        const auto p = child_plate(i,v.widescreen);
        place(i,plate,p,i<count);
        place(bezel_slot+i,bezel,p,i<count);
    }
    const auto help=help_plate(b,v.widescreen);
    for (const auto slot:{rows,bezel_slot+rows}) {
        const auto address=list+slot*widget_bytes;
        const bool visible=slot==rows || ps2::load<std::uint16_t>(b.pc_help_frame.data())!=0;
        place_chrome(address,help,visible);
        put(address+16,std::uint32_t(help.width));
    }
    const auto p = child_plate(selected < rows ? selected : 0,v.widescreen);
    place(highlight_slot,selection,p,selected < count);
    const bool adjust = child_adjustable(v,selected,waiting);
    place(arrow_slot,arrow_left,child_arrow(p,false,v.widescreen),adjust);
    place(arrow_slot+1,arrow_right,child_arrow(p,true,v.widescreen),adjust);
    for (unsigned i=0;i<text_lines;++i)
        put(h+child_text_offset+i*widget_bytes+4,text_style(i,b,v.widescreen).x);
}
void root(std::uint32_t owner, std::uint32_t h, const PageBinding &b) {
    desktop_input::keyboard_navigation().close_settings(h);
    pointer_reset();
    put(owner, h + root_offset);
    put(owner+b.rows_offset,std::uint16_t(rows));
    put(owner + b.selected_offset, std::uint16_t(6));
    put(h + 12, std::uint32_t(1));
}
void send(std::uint32_t h, Command command, int step) {
    if (const auto id = submit(command, step)) {
        put(h + 24, id); put(h + 32, std::uint32_t(command));
    }
}
}

void host_set_pc_settings_text(::at1::pc_settings_text::Catalog catalog) {
    std::shared_ptr<const PcSettingsText> next;
    if (!catalog.empty()) next = std::make_shared<PcSettingsText>(std::move(catalog));
    {
        std::lock_guard lock(pc_settings_text_mutex);
        pc_settings_text.swap(next);
    }
}

void host_publish(const HostView &value) {
    std::lock_guard lock(host_mutex);
    host_view = value;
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
    host_view = snapshot; return true;
}
void host_reset() {
    desktop_input::keyboard_navigation().revoke_context();
    std::lock_guard lock(host_mutex);
    ++epoch; queued = taken = false; completed = 0; host_view = {};
}

void reserve_page(Cpu &c, const PageBinding &b) {
    const auto sp = c.r[29].w[0];
    const auto state = view();
    if (!state.view.available || !help_layout_valid(b) || c.r[29].d[0] != sp ||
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
    copy(h + root_offset, ram_access_range(b.widgets,b.widget_bytes), b.widget_bytes);
    prepare_root_entry(h,b,false);
    text_widget(h + root_offset + b.widget_bytes + widget_bytes, h, entry_index, b);
    put(h + root_offset + b.widget_bytes + 2*widget_bytes, std::uint32_t(0));

    string(h, 0, "PC SETTINGS"); string(h, entry_index, "  PC settings");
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
    if(!n.page)return;
    const auto &p=*n.page;const auto &v=p.model.view;
    const auto phase=p.model.root?1u:2u;
    if((!admit && !desktop_input::keyboard_navigation().active(ps2::frame_count(),env)) ||
       p.owner!=owner || p.header!=h || !h || header(owner,b)!=h ||
       state.epoch!=p.epoch || !state.view.available || state.view.widescreen!=v.widescreen ||
       (phase==2&&(state.view.section!=v.section||state.view.packs_available!=v.packs_available||state.view.controls_page!=v.controls_page||state.view.key_capture!=v.key_capture)) ||
       read<std::uint32_t>(h+12)!=phase || read<std::uint32_t>(owner)!=h+(phase==1?root_offset:child_offset) ||
       read<std::uint64_t>(h+24) || ps2::frame_count()!=ps2::frames_run() || !env.published || !env.focused || env.viewport_revision!=n.viewport || env.widescreen!=v.widescreen) {
        navigation_reset();return;
    }
    const auto settings=admit && phase==2 ? desktop_input::SettingsKeyboardScope{h,p.epoch} : desktop_input::SettingsKeyboardScope{};
    desktop_input::keyboard_navigation().publish(ps2::frame_count(),n.viewport,settings);
}
}

std::uint32_t mouse_pressed(Cpu &c,const PageBinding &b,std::uint32_t original,std::uint32_t tested_mask) {
    const auto p=mouse_adjustment;
    const auto env=desktop_input::pointer_bridge().environment();
    if(!p.mask)return original;
    if(original || !env.published || !env.focused ||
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
       !env.published || !env.focused || env.viewport_revision!=p.viewport ||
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
    // 11EDE4 returns 5 on ordinary idle updates when the selector has
    // no pending confirm. Actual buttons and repeat counters still win.
    const auto selector_result=c.r[2].d[0];
    const bool original_input=(selector_result!=0 && selector_result!=5) ||
        read<std::uint32_t>(b.input+8) || read<std::uint16_t>(b.input+26) || read<std::uint16_t>(b.input+30);
    if (phase == 1 && pointer_shown.owner==owner && pointer_shown.header==h) {
        unsigned row=0;bool cancel=false, hover=false;int step=0,level=-1;
        if(original_input) {
            pointer_revoke();desktop_input::pointer_bridge().clear();
        } else if(pointer_take(row,cancel,&step,&level,&hover) && !cancel) {
            selected=row?std::uint16_t(row-1):6;put(owner+b.selected_offset,selected);
            if(!row && !hover)c.r[2].sd[0]=1;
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
            if (state.accepted && (command==Command::cancel || command==Command::finish)) root(owner,h,b);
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
    bool mouse=false, cancel=false, hover=false;unsigned row=0;int mouse_step=1;
    const bool pointer_owner=pointer_shown.owner==owner && pointer_shown.header==h;
    // Original selector repeats can move the row without a new button edge.
    // Keep their priority and discard the click instead of replaying it later.
    if (pointer_owner && original_input) {
        pointer_revoke();desktop_input::pointer_bridge().clear();
    }
    if (pointer_owner && !original_input && pointer_take(row,cancel,&mouse_step,nullptr,&hover)) {
        if (!cancel) { selected=std::uint16_t(row);put(owner+b.selected_offset,selected); }
        if (hover) {
            at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
            return true;
        }
        mouse=true;result=cancel?2:1;
    }
    if(state.view.section == Section::controls && state.view.key_capture)return true;
    // Apply a coordinate command already accepted for this picture first.
    // The modal keeps Escape until the corresponding host edit has settled.
    if (!mouse && desktop_input::keyboard_navigation().take_settings_finish({h,state.epoch})) {
        const auto command=state.view.section == Section::controls ? ::at1::pc_settings::back_action(state.view).command : Command::finish;
        send(h,command,1);
        at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
        return true;
    }
    const auto layout=::at1::pc_settings::layout(state.view);
    if(result==2)send(h,::at1::pc_settings::back_action(state.view).command,1);
    else if(selected<layout.count) {
        const auto command=layout.actions[selected];
        const auto buttons=read<std::uint32_t>(b.input+8);
        const int step=mouse?mouse_step:(buttons&128)?-1:(buttons&32)||result==1?1:0;
        if(command==Command::key_edit) {
            if(result==1)send(h,command,int(selected)+1);
        } else if(command==Command::key_page) {
            if(step)send(h,command,step);
        } else if(selected+1u==layout.count || command==Command::apply || command==Command::key_save ||
                  !adjustment_command(command)) {
            if(result==1)send(h,command,1);
        } else if(step && setting_enabled(command,state.view.fullscreen))send(h,command,step);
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
        prepare(c, original);
        return true;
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
    const auto phase=read<std::uint32_t>(h+12);
    const bool is_root=phase==1;
    if((!is_root&&phase!=2) || read<std::uint32_t>(owner)!=h+(is_root?root_offset:child_offset))return;
    const auto state=view();
    auto selected=read<std::uint16_t>(owner+b.selected_offset);
    const bool waiting=read<std::uint64_t>(h+24)!=0;
    if(!is_root) {
        const auto layout=::at1::pc_settings::layout(state.view);
        put(owner+b.rows_offset,std::uint16_t(layout.count));
        if(selected>=layout.count) {
            selected=std::uint16_t(layout.count-1);
            put(owner+b.selected_offset,selected);
        }
        decorate_child_chrome(h,b,state.view,selected,waiting);
    } else prepare_root_entry(h,b,selected==6);
    auto next=std::make_shared<PreparedPage>(PreparedPage{
        ::at1::pc_settings::build(state.view,selected,waiting,is_root),
        owner,h,state.epoch,state.completed});
    const auto &page=next->model;
    if(is_root)string(h,entry_index,page.entry);
    else {
        string(h,0,page.title);
        for(unsigned i=0;i<page.rows.size();++i)string(h,i+1,page.rows[i]);
        string(h,help_index,page.note);
    }
    prepared_page=std::move(next);
}

namespace {
std::string_view page_source(const ::at1::pc_settings::Page &page,unsigned index) {
    if(index==0)return page.title;
    if(index==help_index)return page.note;
    if(index==entry_index)return page.entry;
    return index>=1&&index<=rows?std::string_view(page.rows[index-1]):std::string_view{};
}
bool source_matches(std::uint32_t source,std::string_view expected) {
    for(unsigned i=0;i<=2*line_glyphs;++i) {
        const auto ch=i<line_glyphs&&i<expected.size()?static_cast<unsigned char>(expected[i]):0;
        if(read<std::uint8_t>(source+i)!=ch)return false;
    }
    return true;
}
// Measure rendered ink in the quad stream's fixed24 units, not the trailing
// transparent part of a storage tile. Preserve the pen's source advance and
// round the 96px atlas coverage outward, never dropping an edge sample.
std::int64_t ink_right24(const at1::native_ui::Quad &q) {
    int right=0;
    if (q.glyph.high) {
        right=at1::native_ui::high_ink_bounds(*q.glyph.high).x1;
        return right ? at1::native_ui::origin24(q)+(right*q.size+3)/4 : 0;
    }
    for (int y=0; y<24; ++y) for (int b=11; b>=right/2; --b) {
        const auto coverage=q.glyph.alpha4[y*12+b];
        if (coverage) {
            right=std::max(right,2*b+(coverage&0xf0?2:1));
            break;
        }
    }
    return right ? at1::native_ui::origin24(q)+right*q.size : 0;
}
std::int64_t run_right24(std::span<const at1::native_ui::Quad> line) {
    std::int64_t right=0;
    // The pen is monotonic; a previous glyph can overhang the last glyph.
    for (auto q=line.rbegin(); q!=line.rend() && at1::native_ui::right24(*q)>right; ++q)
        right=std::max(right,ink_right24(*q));
    return right;
}
bool draw_pc_help(std::u32string_view text, int x, int y, int width, at1::native_ui::Raster raster,
                  std::vector<at1::native_ui::Quad> &out) {
    namespace ui = at1::native_ui;
    std::vector<ui::Quad> line;
    if (!::at1::text_renderer::line(text,0,y,raster,line)) return false;
    if (line.empty()) return true;
    const auto right = run_right24(line), fit = std::int64_t(width) * 24;
    std::size_t end = line.size(), next = end;
    if (right > fit) {
        // Choose the last word break which fits both lines. A long device
        // name or error token can break between glyphs instead of clipping.
        end = 0;
        for (std::size_t i = line.size()-1; i && !end; --i) {
            if (text[i] != U' ' || text[i-1] == U' ') continue;
            auto after = i+1;
            while (after < text.size() && text[after] == U' ') ++after;
            if (after < text.size() && run_right24(std::span(line).first(i)) <= fit && right-ui::origin24(line[after]) <= fit) {
                end = i; next = after;
            }
        }
        for (std::size_t i = line.size()-1; i && !end; --i)
            if (run_right24(std::span(line).first(i)) <= fit && right-ui::origin24(line[i]) <= fit) end = next = i;
        if (!end) return false;
    }
    const auto continuation_x = next < line.size() ? ui::origin24(line[next]) : 0;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (i >= end && i < next) continue;
        auto &q = line[i];
        ui::position24(q,x*24 + ui::origin24(q) - (i >= next ? continuation_x : 0));
        if (i >= next) q.y += help_pitch;
        out.push_back(std::move(q));
    }
    return true;
}
bool draw_pc_row(std::u32string_view text,int left,int right,int y,at1::native_ui::Raster raster,
                 std::vector<at1::native_ui::Quad> &out) {
    namespace ui = at1::native_ui;
    // Selection is the original purple plate, not an ASCII caret. Align
    // values against a common inset; action rows have no fake setting value.
    text.remove_prefix(2); // validated by pc_line
    const auto split = text.find(U": ");
    std::vector<ui::Quad> name, value;
    if (!::at1::text_renderer::line(text.substr(0,split),0,y,raster,name)) return false;
    const auto name_width = run_right24(name);
    if (!name_width) return false;
    if (split != text.npos && !::at1::text_renderer::line(text.substr(split+2),0,y,raster,value)) return false;
    const auto value_width = run_right24(value);
    if (split != text.npos && !value_width) return false;
    if (name_width + (value_width ? 10*24 + value_width : 0) > (right-left)*24) return false;
    // Right-align visible ink, keeping the same scale/pen for every value.
    const auto name_x = value_width ? left*24 : ((left+right)*24-name_width)/2;
    for (auto &q : name) { ui::position24(q,ui::origin24(q)+name_x); out.push_back(std::move(q)); }
    for (auto &q : value) { ui::position24(q,ui::origin24(q)+right*24-value_width); out.push_back(std::move(q)); }
    return true;
}
}

namespace {
using PcAtlas = std::array<at1::native_ui::Glyph, at1::caption_outline::glyph_count>;
// Prepared during window initialization, before the EE thread starts.
std::unique_ptr<const PcAtlas> bundled_pc_font;

#ifdef AT1_PC_FONT_SHA256
bool bundled_face(const at1::identity::Hash &hash) {
    constexpr char hex[] = "0123456789abcdef";
    std::string digest;
    for (const auto byte : hash) {
        digest.push_back(hex[byte >> 4]);
        digest.push_back(hex[byte & 15]);
    }
    constexpr std::string_view pins = "/" AT1_PC_FONT_SHA256 "/";
    return pins.find("/" + digest + "/") != std::string_view::npos;
}

std::vector<std::uint8_t> read_face(const std::filesystem::path &path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto size = file.tellg();
    if (size <= 0 || size > (16u << 20)) throw std::runtime_error(path.string() + ": missing or oversized settings TTF");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    if (!file.seekg(0).read(reinterpret_cast<char *>(bytes.data()), size))
        throw std::runtime_error(path.string() + ": cannot read settings TTF");
    return bytes;
}
#endif
}

void prepare_pc_font(const std::filesystem::path &root) {
    const auto catalog = at1::font_profiles::load(root);
    const auto &profile = *catalog.find({});
    auto atlas = std::make_unique<PcAtlas>();
#ifdef _WIN32
    auto config = profile.config<at1_text::NativeFontConfig>(root);
    config.proportional = true;
    at1_text::font_backend::ColdRasterScope batch;
    std::string error;
    for (unsigned i = 0; i < atlas->size(); ++i) {
        auto &tile = (*atlas)[i];
        at1_text::NativeGlyphMetrics metrics;
        if (!at1_text::font_backend::rasterize(at1::caption_outline::scalar(i), config, tile.alpha4, error, &metrics, 1))
            throw std::runtime_error(profile.file + ": " + error);
        tile.advance = metrics.advance;
    }
    if (!batch.finish(error)) throw std::runtime_error(profile.file + ": " + error);
#elif defined(AT1_PC_FONT_SHA256)
    const auto bytes = read_face(root / profile.file);
    const at1::caption_outline::Font face(bytes, bundled_face);
    for (unsigned i = 0; i < atlas->size(); ++i) {
        const auto scalar = at1::caption_outline::scalar(i);
        auto &tile = (*atlas)[i];
        const auto glyph = face.rasterize_pixels(scalar, profile.em);
        const int x = 1 + glyph.x, y = profile.baseline + glyph.y;
        tile.advance = (glyph.advance + 32) / 64;
        if (tile.advance < 1 || tile.advance > 24 || x < 0 || y < 0 ||
            x + int(glyph.width) > 24 || y + int(glyph.height) > 24)
            throw std::runtime_error(profile.file + ": settings glyph exceeds its tile");
        for (unsigned row = 0; row < glyph.height; ++row) {
            for (unsigned col = 0; col < glyph.width; ++col) {
                const auto alpha = (glyph.alpha[row * glyph.width + col] * 15 + 127) / 255;
                const auto px = x + col;
                tile.alpha4[(y + row) * 12 + px / 2] |= std::uint8_t(alpha << ((px & 1) * 4));
            }
        }
    }
#else
    throw std::runtime_error(profile.file + ": window build lacks its settings font inventory");
#endif
    bundled_pc_font = std::move(atlas);
}

const at1::native_ui::Glyph *bundled_pc_glyph(char32_t scalar) {
    const int index = scalar >= 32 && scalar < 127 ? int(scalar - 32) :
        scalar == U'Ё' ? 95 : scalar >= U'А' && scalar <= U'я' ? int(scalar - U'А' + 96) :
        scalar == U'ё' ? 160 : -1;
    return bundled_pc_font && index >= 0 ? &(*bundled_pc_font)[index] : nullptr;
}

bool rasterize_pc_glyph(char32_t scalar, at1::native_ui::Glyph &out) {
    if (const auto caption = at1::native_ui::pc_caption_rasterizer.load(std::memory_order_acquire))
        return caption(scalar, out);
    const auto *glyph = bundled_pc_glyph(scalar);
    if (!glyph) return false;
    out = *glyph;
    return true;
}

// A Japanese settings page uses the retail 24px atlas. A Cyrillic edit uses
// the prepared PC family's matching 24px tile for that row, not a different
// language or raster density for every other row.
static bool pc_edit_tile(char32_t scalar, at1::native_ui::Glyph &out) {
    const auto face = at1::native_ui::rasterizer.load();
    if (!face || !face(scalar,out)) return false;
    out.high.reset();
    return true;
}

namespace {
constexpr std::array<unsigned,4> value_panel_rows{0,1,2,5};
std::uint32_t root_index(const PageBinding &b,unsigned slot) {
    if (slot<6) return b.root_label_indices[slot];
    if (slot<18) return b.root_arrow_indices[slot-6];
    if (slot<20) return b.root_meter_indices[slot-18];
    return b.root_label_indices[value_panel_rows[slot-20]]+1;
}
bool root_source(std::uint32_t h,const PageBinding &b,unsigned slot,RootTarget &target) {
    if(slot>=20+value_panel_rows.size() || root_index(b,slot)>=b.widget_bytes/48)return false;
    const auto address=h+root_offset+root_index(b,slot)*48;
    const auto record=b.widgets+root_index(b,slot)*48;
    if (slot>=20 && (!span(record,48) || read<std::uint32_t>(record)!=ps2::load<std::uint32_t>(b.root_meter_widgets.data()))) return false;
    const auto *expected=slot>=20 ? ram_access_range(record,48) : slot<6?b.root_label_widgets.data()+slot*48:slot<18?b.root_arrow_widgets.data()+(slot-6)*48:b.root_meter_widgets.data()+(slot-18)*48;
    const auto *descriptor=slot<6?b.root_label_sprites.data()+slot*20:slot<18?b.root_arrow_sprites.data()+(slot-6)*20:b.root_meter_sprites.data()+(slot<20?slot-18:0)*180;
    auto widget=std::array<std::uint8_t,48>{};std::copy_n(expected,48,widget.begin());
    // Original preparation toggles arrow visibility. Only the selected row's
    // actually visible arrows may be admitted, never its hidden neighbours.
    if(slot>=6 && slot<18){
        if(read<std::uint16_t>(h-b.owner_bytes+b.selected_offset)!=(slot-6)/2)return false;
        widget[8]=widget[9]=0;
    }
    if(!std::equal(widget.begin(),widget.end(),ram_access_range(address,widget.size())))return false;
    const auto sprite=read<std::uint32_t>(address);
    const unsigned type=slot>=18?11:slot>=6 && (slot-6)%2?3:0;
    const unsigned descriptor_bytes=slot>=18?180:20;
    if(!sprite || !span(sprite,descriptor_bytes) || read<std::uint16_t>(address+8)!=0 ||
       read<std::uint16_t>(address+10)!=0 || read<std::uint16_t>(address+12)!=type ||
       !std::equal(descriptor,descriptor+descriptor_bytes,ram_access_range(sprite,descriptor_bytes)))return false;
    std::copy_n(ram_access_range(address,48),48,target.source.begin());
    std::copy_n(ram_access_range(sprite,descriptor_bytes),descriptor_bytes,target.source.begin()+48);return true;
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
    for(unsigned i=0;i<p.original.size();++i)if(list==p.header+root_offset+root_index(b,i)*48) {
        RootTarget target;if(!root_source(p.header,b,i,target))return;
        root_draw.snapshot.original[i]=target;root_draw.widget=list;root_draw.slot=int(i);return;
    }
}
}
namespace {
RootTarget root_display_target(RootTarget source, bool wide, float x_scale=::at1::camera::active_x_scale()) {
    if (!source.shown) return source;
    const auto &r=source.bounds16;
    // The native scene renderer applies this affine without rounding source
    // XYZ16. Preserve subpixel hit edges in fixed64 display coordinates.
    const auto x=[&](int value) {
        return wide ? int(::at1::ui_coordinates::source::wide_numerator(value,320*16,x_scale)) : 4*value;
    };
    source.bounds64={x(r[0]),4*r[1],x(r[2]),4*r[3]};
    return source;
}
void capture_root_source(unsigned slot,const screen_source::Draw &draw,RootTarget target) {
    if(draw.count!=2 || draw.topology!=scene_source::WorldTopology::rectangle ||
       !draw.textured || !draw.blend || !draw.fixed_uv || !draw.texture ||
       (draw.vertices[0].rgba>>24)!=128)return;
    const auto &a=draw.vertices[0],&z=draw.vertices[1];
    const int x0=int(a.x)-1728*16,y0=int(a.y)-1824*16;
    const int x1=int(z.x)-1728*16,y1=int(z.y)-1824*16;
    if(x0<0 || y0<0 || x1<=x0 || y1<=y0 || x1>640*16 || y1>448*16)return;
    target.shown=true;target.bounds16={x0,y0,x1,y1};target.tex0=draw.texture.tex0;
    root_draw.snapshot.original[slot]=target;root_draw.slot=-1;
}
}
void observe_root_sprite(Cpu &c,const PageBinding &b,const screen_source::Draw &draw) {
    const auto slot=root_draw.slot;const auto &p=root_draw.snapshot;
    if(slot<0 || slot>=18 || !p.owner || p.frame!=ps2::frame_count()+1 || c.r[29].d[0]+2320!=root_draw.stack || c.r[16].d[0]!=root_draw.context ||
       c.r[28].d[0]!=b.global_pointer || header(p.owner,b)!=p.header ||
       read<std::uint32_t>(p.header+12)!=1 || read<std::uint32_t>(p.owner)!=p.header+root_offset ||
       !span(root_draw.context,104) || read<std::int32_t>(root_draw.context+100)<0)return;
    RootTarget target;if(!root_source(p.header,b,unsigned(slot),target))return;
    const auto sprite=read<std::uint32_t>(root_draw.widget);
    if(c.r[17].d[0]!=sprite || !read<std::uint16_t>(sprite+10) || !read<std::uint16_t>(sprite+12))return;
    capture_root_source(unsigned(slot),draw,target);
}
void observe_root_arrow(Cpu &c,const PageBinding &b,const screen_source::Draw &draw) {
    const auto slot=root_draw.slot;const auto &p=root_draw.snapshot;
    if(slot<6 || slot>=18 || !(slot&1) || !p.owner || p.frame!=ps2::frame_count()+1 || c.r[29].d[0]+2400!=root_draw.stack || c.r[28].d[0]!=b.global_pointer ||
       header(p.owner,b)!=p.header || read<std::uint32_t>(p.header+12)!=1 ||
       read<std::uint32_t>(p.owner)!=p.header+root_offset || !span(root_draw.context,104) ||
       read<std::int32_t>(root_draw.context+100)<0 || !span(c.r[29].w[0],176) ||
       read<std::uint64_t>(c.r[29].w[0]+88)!=0x11477c || read<std::uint64_t>(c.r[29].w[0]+128)!=0x1147c8 ||
       read<std::uint64_t>(c.r[29].w[0]+160)!=0x1167ec)return;
    RootTarget target;if(!root_source(p.header,b,unsigned(slot),target))return;
    if(read<std::uint64_t>(c.r[29].w[0]+16)!=read<std::uint32_t>(root_draw.widget))return;
    capture_root_source(unsigned(slot),draw,target);
}

void observe_root_meter(Cpu &c,const PageBinding &b,const screen_source::Draw &draw) {
    const auto slot=root_draw.slot;const auto &p=root_draw.snapshot;
    // Only the central emitted packet from the actual nine-slice background.
    // The other eight slices, arbitrary scaled sprites and fill widths are not
    // a whole-volume range. Authenticate the full source descriptor family.
    if(slot<18 || unsigned(slot)>=p.original.size() || !p.owner || p.frame!=ps2::frame_count()+1 || c.r[29].d[0]+2560!=root_draw.stack || c.r[16].d[0]!=root_draw.context ||
       c.r[28].d[0]!=b.global_pointer || header(p.owner,b)!=p.header ||
       read<std::uint32_t>(p.header+12)!=1 || read<std::uint32_t>(p.owner)!=p.header+root_offset ||
       !span(c.r[29].w[0],336) || read<std::uint64_t>(c.r[29].w[0]+96)!=0x120d88 ||
       read<std::uint64_t>(c.r[29].w[0]+328)!=0x11715c ||
       !span(root_draw.context,104) || read<std::int32_t>(root_draw.context+100)<0)return;
    RootTarget target;if(!root_source(p.header,b,unsigned(slot),target))return;
    if(c.r[17].d[0]!=read<std::uint32_t>(root_draw.widget)+80)return;
    capture_root_source(unsigned(slot),draw,target);
    auto &out=root_draw.snapshot.original[slot];if(!out.shown)return;
    if (slot>=20) {
        // These four rows use the same type-11 nine-slice as the two meters.
        // The body is the actual drawn center quad of the unselected or
        // selected value panel. Its border and the adjacent arrows are separate.
        const auto widget=root_draw.widget,sprite=read<std::uint32_t>(widget);
        const auto width=std::int64_t(read<std::uint32_t>(widget+16))-read<std::uint16_t>(sprite+10)-read<std::uint16_t>(sprite+50);
        const auto height=std::int64_t(read<std::uint32_t>(widget+20))-read<std::uint16_t>(sprite+12)-read<std::uint16_t>(sprite+132);
        const auto &r=out.bounds16;
        if (width<=0 || width>640 || height<=0 || height>448 || r[2]-r[0]!=width*16 || r[3]-r[1]!=height*16) out={};
        return;
    }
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
    // Only replace the text suffix. Never cover the retail System artwork:
    // the background, plates, bezels and arrows use the original sprite path.
    const auto root_text=root_offset+b.widget_bytes+widget_bytes;
    const auto root_delta=root_text+b.owner_bytes;
    const auto root_owner=list>=root_delta?list-root_delta:0;
    const auto root_h=root_owner?header(root_owner,b):0;
    const bool is_root=root_h && read<std::uint32_t>(root_h+12)==1 &&
        read<std::uint32_t>(root_owner)==root_h+root_offset;

    const auto list_offset=is_root?root_text:child_text_offset;
    // At most one diagnostic per guard, only for our authenticated child.
    // The normal accepted path does not do extra guest reads for diagnostics.
    const auto refuse = [&](unsigned reason) {
        static unsigned seen = 0;
        static const bool trace = std::getenv("PS2_AT1_SOURCE_TRACE") != nullptr;
        const auto trace_owner = list >= list_offset + b.owner_bytes ? list - list_offset - b.owner_bytes : 0;
        const auto trace_h = trace_owner ? header(trace_owner, b) : 0;
        if(trace_h && pointer_draw.owner==trace_owner) pointer_pending_draw=false;
        if (!trace || (seen & (1u << reason))) return 0;
        if (trace_h && read<std::uint32_t>(trace_h + 12) == 2 &&
            read<std::uint32_t>(trace_owner) == trace_h+child_offset) {
            seen |= 1u << reason;
            std::fprintf(stderr, "[at1-native-ui] child refusal=%u available=%d budget=%d gp=%llx list=%llx sp=%llx context=%llx xy=%lld,%lld ra=%llx",
                reason, int(ui::available()), int(c.budget),
                (unsigned long long)c.r[28].d[0], (unsigned long long)c.r[16].d[0],
                (unsigned long long)c.r[29].d[0], (unsigned long long)c.r[19].d[0],
                (long long)c.r[18].sd[0], (long long)c.r[17].sd[0], (unsigned long long)c.r[31].d[0]);
            if (span(context, 104)) std::fprintf(stderr, " suppress=%d",read<std::int32_t>(context+100));
            std::fprintf(stderr, "\n");
        }
        return 0;
    };
    // The retail dispatcher admits its first item even when the caller
    // exhausted its budget. Its loop preempts only between items.
    if ((is_root && c.budget<0) || !b.native_list_caller ||
        c.r[28].d[0] != b.global_pointer || c.r[16].d[0] != c.r[16].w[0]) return refuse(0);
    if (c.r[19].d[0] != context || (context & 15u) || !span(context, 104) ||
        read<std::int32_t>(context + 100) < 0) return refuse(1);
    if (list < list_offset + b.owner_bytes || c.r[29].d[0] != sp || (sp & 15u) || !span(sp, 48) ||
        read<std::uint64_t>(sp + 32) != b.native_list_caller) return refuse(2);
    const auto owner = list - list_offset - b.owner_bytes, h = header(owner, b);
    const auto prepared=prepared_page;
    if (!h || !prepared || prepared->owner!=owner || prepared->header!=h ||
        prepared->model.root!=is_root ||
        prepared->model.selected!=read<std::uint16_t>(owner+b.selected_offset) ||
        prepared->model.waiting!=(read<std::uint64_t>(h+24)!=0) ||
        read<std::uint32_t>(h + 12) != (is_root?1u:2u) || read<std::uint32_t>(owner) != h+(is_root?root_offset:child_offset) ||
        read<std::uint64_t>(h + 16)!=prepared->epoch || prepared->epoch!=view().epoch || !span(b.fade, 1)) return refuse(3);
    if (!ui::available()) throw std::runtime_error("owned native System renderer is unavailable");
    const auto fx = c.r[18].sd[0], fy = c.r[17].sd[0];
    if (fx % 16 || fy % 16 || fx < 1728 * 16 || fy < 1824 * 16 ||
        fx > (1728 + 1616) * 16 || fy > (1824 + 1780) * 16) return refuse(4);
    const auto &capture_view=prepared->model.view;
    const bool wide_child = !is_root && capture_view.widescreen;
    const int origin_x=int(fx/16-1728), origin_y=int(fy/16-1824);
    const int canvas_y = is_root ? 0 : child_canvas_y;
    ui::Canvas canvas{origin_x,origin_y+canvas_y,wide_child ? wide_child_canvas_width : child_canvas_width,
                      is_root ? entry_plate.y+entry_plate.height : canvas_height,{},2};
    canvas.visual_owner={ui::VisualProducer::system_menu,owner,is_root ? 0u : 1u};
    std::vector<ui::Quad> quads;
    const auto language = [] {
        std::lock_guard lock(pc_settings_text_mutex);
        return pc_settings_text;
    }();
    const bool japanese = capture_view.japanese;
    const auto page_raster = japanese ? rasterize_japanese_pc_glyph : ui::rasterizer.load();

    PointerSnapshot pointer;pointer.owner=owner;pointer.header=h;pointer.root=is_root;
    const auto x_scale=::at1::camera::active_x_scale();
    pointer.epoch=prepared->epoch;pointer.page=prepared;pointer.wide=capture_view.widescreen;
    const auto layout=::at1::pc_settings::layout(capture_view);
    pointer.frame=ps2::frame_count()+1;
    const auto pointer_environment=desktop_input::pointer_bridge().environment();
    pointer.viewport=pointer_environment.viewport_revision;
    if(is_root && root_draw.snapshot.owner==owner && root_draw.snapshot.header==h &&
       root_draw.snapshot.frame==pointer.frame && root_draw.snapshot.epoch==pointer.epoch &&
       root_draw.snapshot.viewport==pointer.viewport && root_draw.snapshot.wide==pointer.wide &&
       root_draw.context==context && root_draw.stack==sp) {
        for(unsigned slot=0;slot<pointer.original.size();++slot)
            pointer.original[slot]=root_display_target(root_draw.snapshot.original[slot],pointer.wide,x_scale);
    }
    for (unsigned slot = 0; slot < (is_root?1u:text_lines); ++slot) {
        const unsigned i=is_root?entry_index:slot;
        const auto style = text_style(i,b,wide_child);
        const int x = style.x, y = style.y - canvas_y;
        const auto expected = text_record(h,i,b,wide_child);
        const auto source = string_address(h,i);
        if (!std::equal(expected.begin(), expected.end(), ram_access_range(list+slot*widget_bytes,expected.size()))) return refuse(5);
        if (!is_root && i == help_index && !help_layout_valid(b)) return refuse(5);
        if (!source_matches(source,page_source(prepared->model,i))) return refuse(6);
        std::u32string text;
        const bool row = style.role==TextRole::row;
        if(row && i-1>=layout.count)continue;
        auto raster=page_raster;
        const auto draw_line = [&] {
            switch (style.role) {
            case TextRole::help:
                return draw_pc_help(text,x,y,int(help_plate(b,wide_child).width-2*b.pc_help[2]),raster,quads);
            case TextRole::entry:
                return draw_pc_row(text,x,entry_plate.x+entry_plate.width-10,y,raster,quads);
            case TextRole::heading:
                return ::at1::text_renderer::line(text,x,y,raster,quads);
            case TextRole::row: {
                const auto plate = child_plate(i - 1, wide_child);
                return draw_pc_row(text, x, plate.x + plate.width - 10, y, raster, quads);
            }
            }
            return false;
        };
        if (!::at1::pc_settings::localized_line(i, prepared->model, text, language.get(), japanese)) return refuse(8);
        if (japanese && language && std::any_of(text.begin(),text.end(),[](char32_t ch){return ch>=0x0400 && ch<=0x04ff;}))
            raster=pc_edit_tile;
        if (!draw_line()) {
            if (!language) return refuse(8);
            // An edited line can exceed its pixel budget even with 30 glyphs.
            // Retry the built-in line with the same page-wide face.
            if (!::at1::pc_settings::localized_line(i, prepared->model, text, nullptr, japanese)) return refuse(8);
            raster=page_raster;
            if (!draw_line()) return refuse(8);
        }
        if (is_root || row) {
            auto &box=pointer.bounds[is_root?0:i-1];
            box=plate_box(is_root?entry_plate:child_plate(i-1,wide_child),origin_x,origin_y,pointer.wide,x_scale);
        }
    }
    if (!is_root) {
        const auto selected=read<std::uint16_t>(owner+b.selected_offset);
        if (child_adjustable(capture_view,selected,prepared->model.waiting)) {
            const auto p=child_plate(selected,wide_child), left=child_arrow(p,false,wide_child), right=child_arrow(p,true,wide_child);
            if (child_chrome_at(h,arrow_slot,left,true) && child_chrome_at(h,arrow_slot+1,right,true)) {
                pointer.arrow_row=selected;
                pointer.arrows={plate_box(left,origin_x,origin_y,wide_child,x_scale),plate_box(right,origin_x,origin_y,wide_child,x_scale)};
            }
        }
    }
    if (read<std::uint32_t>(list + (is_root?1u:text_lines) * widget_bytes) || read<std::uint8_t>(b.fade) > 128) return refuse(9);

    canvas.glyphs = std::move(quads);
    canvas.glyph_opacity = read<std::uint8_t>(b.fade);
    canvas.glyph_mode = true;
    if(ui::high_glyphs(canvas)) canvas.raster_scale=4;
    // Keep original source coordinates in both canonical writes and native
    // submission. The native scene alone applies the display aspect.
    if (!ui::valid(canvas)) return refuse(10);
    const bool pointer_ready=canvas.glyph_opacity==128;
    const auto submit = ui::submitter.load();
    if (!submit || !submit(std::move(canvas))) {
        pointer_pending_draw=false;
        throw std::runtime_error("owned native System text submission refused");
    }
    // Moving focus changes which arrows exist. Keep the page's unchanged
    // row targets available while its newly focused picture is in flight.
    const bool focus_moved=pointer_draw.page && pointer_draw.page->model.selected!=prepared->model.selected &&
        pointer_hover_selection==prepared->model.selected &&
        std::equal(pointer.original.begin(),pointer.original.begin()+6,pointer_draw.original.begin()) &&
        std::equal(pointer.original.begin()+18,pointer.original.end(),pointer_draw.original.begin()+18);
    const bool same=pointer_draw.root==pointer.root && pointer_draw.owner==pointer.owner && pointer_draw.epoch==pointer.epoch &&
        pointer_draw.viewport==pointer.viewport && pointer_draw.wide==pointer.wide && pointer_draw.bounds==pointer.bounds &&
        pointer_draw.page && pointer_draw.page->completed==prepared->completed &&
        ::at1::pc_settings::same_controls(pointer_draw.page->model,prepared->model) &&
        (focus_moved || (pointer_draw.page->model.selected==prepared->model.selected && pointer_draw.original==pointer.original &&
                         pointer_draw.arrows==pointer.arrows && pointer_draw.arrow_row==pointer.arrow_row));
    if (focus_moved && same) pointer_focus_frame=pointer.frame;
    if (!same) {
        if (pointer_serial==UINT64_MAX) { pointer_reset();return 2; }
        ++pointer_serial;
    }
    pointer.generation=pointer_serial;pointer_draw=pointer;pointer_binding=b;
    pointer_pending_draw=pointer_ready;
    return 2;
}

void release_page(Cpu &c, const PageBinding &b) {
    const auto h = c.r[29].w[0];
    if (h < b.owner_bytes || !header(h - b.owner_bytes, b) ||
        c.r[31].d[0] != read<std::uint64_t>(h+40)) return;
    desktop_input::keyboard_navigation().close_settings(h);
    pointer_reset();
    put(h, std::uint32_t(0));
    c.r[29].sd[0] = static_cast<std::int32_t>(h + extra_bytes);
}
namespace {
bool pointer_live(const PointerSnapshot &p,const HostState &state) {
    if(!p.page)return false;
    const auto &v=p.page->model.view;
    if(!p.root && v.fullscreen!=state.view.fullscreen)return false;
    return p.generation && state.view.available && state.epoch==p.epoch &&
        state.view.widescreen==p.wide && (p.root||(state.view.section==v.section&&state.view.packs_available==v.packs_available&&state.view.controls_page==v.controls_page&&state.view.key_capture==v.key_capture&&state.view.walls_available==v.walls_available&&state.view.soundtrack_available==v.soundtrack_available)) && header(p.owner,pointer_binding)==p.header &&
        read<std::uint32_t>(p.header+12)==(p.root?1u:2u) &&
        read<std::uint32_t>(p.owner)==p.header+(p.root?root_offset:child_offset);
}
}
bool pointer_live() {return pointer_live(pointer_draw,view());}
namespace {
bool pointer_matches(const PointerSnapshot &p, bool follow_hover=false) {
    const auto state=view();
    if (!pointer_live(pointer_draw,state) || !p.page || p.generation!=pointer_draw.generation ||
        p.viewport!=pointer_draw.viewport || read<std::uint64_t>(p.header+24) ||
        !span(pointer_binding.fade,1) || read<std::uint8_t>(pointer_binding.fade)!=128) return false;
    const auto selected=read<std::uint16_t>(p.owner+pointer_binding.selected_offset);
    const bool moved=selected!=p.page->model.selected;
    if((moved && !(follow_hover && pointer_hover_selection==selected)) || state.completed!=p.page->completed)return false;
    const auto layout=::at1::pc_settings::layout(p.page->model.view);
    if(!p.root && layout!=::at1::pc_settings::layout(state.view))return false;
    // Equal generations retain the same shown row actions/values. A newer
    // admitted draw may have moved only the invisible source focus marker;
    // authenticate its exact guest bytes while p keeps the shown geometry.
    const auto &admitted=pointer_draw.page->model;
    for(unsigned i=0;i<(p.root?1u:layout.count);++i) {
        const auto index=p.root?entry_index:i+1;
        if(!source_matches(string_address(p.header,index),page_source(admitted,index)))return false;
    }
    if (!p.root) {
        for(unsigned i=0;i<layout.count;++i)if(!child_chrome_at(p.header,i,child_plate(i,p.wide),false))return false;
        if (!moved && p.arrow_row<rows) {
            if (selected!=p.arrow_row || !child_adjustable(state.view,selected,false))return false;
            const auto plate=child_plate(selected,p.wide);
            if(!child_chrome_at(p.header,arrow_slot,child_arrow(plate,false,p.wide),true) ||
               !child_chrome_at(p.header,arrow_slot+1,child_arrow(plate,true,p.wide),true))return false;
        }
    }
    if(p.root)for(unsigned i=0;i<p.original.size();++i)if(p.original[i].shown) {
        if(moved && i>=6 && i<18)continue; // arrows are exclusive to the previously selected row
        RootTarget now;if(!root_source(p.header,pointer_binding,i,now) || now.source!=p.original[i].source)return false;
    }
    return true;
}
bool pointer_take(unsigned &row,bool &cancel,int *step,int *level,bool *hover) {
    if (hover) *hover=false;
    auto &bridge=desktop_input::pointer_bridge();const auto env=bridge.environment();
    const auto frame=ps2::frame_count();const auto p=pointer_shown;
    if (!pointer_surface) return false;
    const auto displayed=bridge.displayed_source();
    const bool shown=pointer_shown_through ? p.frame<=displayed && displayed<=pointer_shown_through
                                         : frame>=p.frame && frame-p.frame<=2;
    if (frame!=ps2::frames_run() || !pointer_matches(p,true) || !env.focused ||
        env.widescreen!=p.wide || env.viewport_revision!=p.viewport || !shown) {
        pointer_revoke();bridge.clear();return false; // never replay a refused click later
    }
    desktop_input::PointerCommand cmd;
    const auto &v=p.page->model.view;
    const auto layout=::at1::pc_settings::layout(v);
    const bool same_selection=read<std::uint16_t>(p.owner+pointer_binding.selected_offset)==p.page->model.selected;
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
        const bool focus_only=cmd.action==desktop_input::PointerAction::hover;
        if(focus_only && (!hover || v.key_capture))continue;
        const auto select=[&](unsigned target,int direction) {
            row=target;
            cancel=false;
            if(step)*step=focus_only?0:direction;
            if(focus_only) {
                *hover=true;
                pointer_hover_selection=p.root?(target?target-1:6):target;
            }
            else {pointer_revoke();bridge.clear();}
            return true;
        };
        if((cmd.action==desktop_input::PointerAction::activate || focus_only) && same_selection && p.arrow_row<rows)
            for(unsigned i=0;i<p.arrows.size();++i)
                if(within(p.arrows[i]))return select(p.arrow_row,i?1:-1);
        for(unsigned i=0;i<(p.root?1u:layout.count);++i) if(within(p.bounds[i])) {
            const bool adjustment=cmd.action==desktop_input::PointerAction::increment || cmd.action==desktop_input::PointerAction::decrement;
            if(adjustment) {
                if(p.root || i+1==layout.count)continue;
                const auto command=layout.actions[i];
                if(command==Command::apply || command==Command::key_save)continue;
                if(!adjustment_command(command) || !setting_enabled(command,v.fullscreen))continue;
            }
            return select(i,cmd.action==desktop_input::PointerAction::decrement?-1:1);
        }
        if(p.root)for(unsigned i=0;i<p.original.size();++i)if(p.original[i].shown) {
            if (!focus_only && i>=18 && i<20)continue; // meter presses use the displayed drag range
            if(!same_selection && i>=6 && i<18)continue;
            const auto &r=p.original[i].bounds64;
            if(::at1::ui_coordinates::source::normalized_hit(cmd.x,cmd.y,r,64)) {
                const unsigned source_row=i<6?i:i<18?(i-6)/2:i<20?3+(i-18):value_panel_rows[i-20];
                const int direction=cmd.action==desktop_input::PointerAction::decrement?-1:
                    cmd.action==desktop_input::PointerAction::increment?1:i>=6 && i<18?(i%2?1:-1):0;
                return select(source_row+1,direction);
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
void record_pointer_source(std::uint64_t frame,std::uint64_t viewport,bool viewport_matches) {
    if (!viewport_matches || !pointer_pending_draw || pointer_draw.frame!=frame ||
        pointer_draw.viewport!=viewport || !pointer_matches(pointer_draw)) {
        pointer_run={};
        return;
    }
    if (pointer_run.last+1!=frame || pointer_run.generation!=pointer_draw.generation)
        pointer_run={frame,frame,pointer_draw.generation};
    else pointer_run.last=frame;
}
std::uint64_t recover_pointer_source(std::uint64_t frame,std::uint64_t displayed,std::uint64_t viewport,PointerSnapshot &out) {
    if (!pointer_run.first || frame<pointer_run.first || frame>pointer_run.last ||
        displayed<pointer_run.first || displayed>pointer_run.last ||
        pointer_draw.generation!=pointer_run.generation || viewport!=pointer_draw.viewport ||
        !pointer_matches(pointer_draw,true)) return 0;
    out=pointer_draw;
    // The selected row's arrow pair is usable after its own picture is shown.
    if (frame<pointer_focus_frame || displayed<pointer_focus_frame) {
        std::fill(out.original.begin()+6,out.original.begin()+18,RootTarget{});
        out.arrows={};
        out.arrow_row=::at1::pc_settings::row_count;
    }
    out.frame=displayed;
    return pointer_run.last;
}
bool pointer_present(const PointerSnapshot &p,std::uint64_t surface,std::uint64_t equivalent_through) {
    if(!surface || !pointer_matches(p,equivalent_through!=0))return false;
    if (!equivalent_through) pointer_hover_selection.reset();
    pointer_shown=p;pointer_surface=surface;pointer_shown_through=equivalent_through;
    navigation_owner={p.page,p.viewport};
    navigation_renew(p.owner,p.header,pointer_binding,true);return true;
}
void pointer_revoke(){pointer_shown_through=0;pointer_hover_selection.reset();pointer_shown={};pointer_surface=0;}
void navigation_revoke(){navigation_reset();}
void reset_pointer_timeline(){desktop_input::keyboard_navigation().revoke_context();pointer_reset();}

}
