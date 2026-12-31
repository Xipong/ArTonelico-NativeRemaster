#include "at1_text_renderer.hpp"
#include "at1_system_menu.hpp"
#include "at1_texture_labels.hpp"
#include "at1_ui_text.hpp"
#include "at1_pc_settings_model.hpp"
#include "at1_source_menu_registry.hpp"
#include "ps2/cpu.hpp"
#include "ps2/mmi.hpp"
#include "ps2/fpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include "desktop_pointer.hpp"
#include "at1_input_prompts.hpp"
#include <atomic>
#include <charconv>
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
// One EE preparation owns the native values, geometry and action map
// that will be drawn together. A late host publication affects the next page,
// never half of a page already travelling toward the presentation ACK. Retail
// list traversal may yield across VBlank: the draw owns the source frame, while
// this page remains valid with its admitted owner and epoch.
struct PreparedPage {
    ::at1::pc_settings::Page model;
    std::uint32_t owner{},header{};
    std::uint64_t epoch{},completed{};
    std::shared_ptr<const ::at1::pc_settings_text::Catalog> language;
    ::at1::system_menu::Skin root_skin;
    std::array<std::int8_t,6> settings{};
    std::array<at1_ui_text::LabelText,3> values;
};
namespace {
using PcSettingsText = ::at1::pc_settings_text::Catalog;
std::mutex pc_settings_text_mutex;
std::shared_ptr<const PcSettingsText> pc_settings_text;
constexpr std::uint32_t extra_bytes = 192, magic = 0x34504353;
constexpr std::uint32_t root_offset = 128, child_offset = 48, widget_bytes = 48;
static_assert(child_offset+widget_bytes+4<=root_offset && root_offset+widget_bytes+4<=extra_bytes);
constexpr unsigned rows = ::at1::pc_settings::row_count;
constexpr unsigned text_lines = rows + 2;
constexpr unsigned help_index = rows + 1, entry_index = text_lines, exit_index = entry_index+1;
constexpr unsigned first_pc_row=6, exit_row=first_pc_row+1, exit_armed_offset=36;
constexpr unsigned line_glyphs = 30;
// One logical face size throughout the native menu. The quad ABI maps both
// 24px and 96px atlases onto this cell; neither the raster grid nor the width
// of a localized label is allowed to change it.
constexpr unsigned glyph_pixels = 14;
// The backdrop, plates and input all live in the same source scene. The
// native projection widens that scene once; widening only the buttons again
// would push both ends off the dark, sloping System panel in 16:9.
constexpr unsigned help_y = 302, help_pitch = glyph_pixels, child_canvas_y = 4, canvas_height = 342;
constexpr unsigned help_caption_inset_y = 8;
constexpr unsigned child_canvas_width = 432;
struct Plate { std::uint16_t x, y, width, height; };
constexpr Plate stereo{142,190,262,126}; // retail widget 40
constexpr unsigned first_column=98, button_height=30; // retail option and bezel
constexpr unsigned prompt_y=352; // controller prompt starts at screen y=404
constexpr unsigned entry_y=(stereo.y+stereo.height+prompt_y-button_height)/2;
constexpr Plate entry_plate{stereo.x,entry_y,stereo.width,button_height};
// On the campaign page the full exit warning needs a second, wider button.
// Share the bottom line from the first control's left to Stereo's right.
constexpr Plate campaign_entry_plate{first_column,entry_y,118,button_height};
constexpr unsigned exit_x=campaign_entry_plate.x+campaign_entry_plate.width+6;
constexpr Plate exit_plate{exit_x,entry_y,stereo.x+stereo.width-exit_x,button_height};
constexpr Plate pc_entry_plate(bool campaign) {return campaign?campaign_entry_plate:entry_plate;}
constexpr Plate child_plate(unsigned i) {
    const auto left=first_column+(stereo.x-first_column)*i/(rows-1);
    return {std::uint16_t(left),std::uint16_t(25+38*i),stereo.width,button_height};
}
constexpr Plate help_plate(const PageBinding &b) {
    return {std::uint16_t(b.pc_help[0]),help_y,std::uint16_t(b.pc_help[1]),
            std::uint16_t(2*help_caption_inset_y + help_pitch + glyph_pixels)};
}

constexpr bool help_layout_valid(const PageBinding &b) {
    const auto [x,width,inset_x,inset_y] = b.pc_help;
    return x < 432 && width <= 432-x && inset_x <= width/2 &&
        width-2*inset_x >= ((line_glyphs+1)/2)*glyph_pixels &&
        inset_y >= help_caption_inset_y;
}
constexpr int arrow_width = 16, arrow_height = 20, arrow_gap = 4;
constexpr Plate child_arrow(Plate p, bool right) {
    const int x = right ? p.x+p.width+arrow_gap : p.x-arrow_gap-arrow_width;
    return {std::uint16_t(x),std::uint16_t(p.y+(p.height-arrow_height)/2),arrow_width,arrow_height};
}
enum class TextRole { entry, heading, row, help };
struct TextStyle { std::uint16_t x, y; unsigned size; TextRole role; };
constexpr TextStyle text_style(unsigned i, const PageBinding &b, bool campaign=false) {
    if (i == entry_index || i == exit_index) {
        const auto plate=i==entry_index?pc_entry_plate(campaign):exit_plate;
        return {std::uint16_t(plate.x+10),std::uint16_t(plate.y+(plate.height-glyph_pixels)/2),
                glyph_pixels,TextRole::entry};
    }
    if (i == 0) return {std::uint16_t(child_plate(0).x + 10),child_canvas_y,glyph_pixels,TextRole::heading};
    constexpr unsigned size = glyph_pixels;
    if (i == help_index)
        return {std::uint16_t(help_plate(b).x + b.pc_help[2]),
                std::uint16_t(help_y + help_caption_inset_y), size, TextRole::help};
    const auto plate = child_plate(i-1);
    return {std::uint16_t(plate.x + 10),std::uint16_t(plate.y + (plate.height-size)/2),size,TextRole::row};
}

static_assert(line_glyphs==::at1::pc_settings::source_line_glyphs);
static_assert(help_y + help_caption_inset_y + help_pitch + glyph_pixels <= child_canvas_y + canvas_height);
static_assert(help_layout_valid(PageBinding{}));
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
    {U'い',0x82a2,13}, {U'う',0x82a4,15}, {U'え',0x82a6,17}, {U'か',0x82a9,20},
    {U'が',0x82aa,21},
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
    {U'デ',0x8366,131}, {U'ド',0x8368,133}, {U'ナ',0x8369,134}, {U'ニ',0x836a,135},
    {U'バ',0x836f,140}, {U'フ',0x8374,145}, {U'プ',0x8376,147}, {U'ペ',0x8379,150},
    {U'マ',0x837d,154}, {U'ム',0x8380,156}, {U'メ',0x8381,157}, {U'ャ',0x8383,159},
    {U'ュ',0x8385,161}, {U'リ',0x838a,166},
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
    {U'決',0x8c88,767},
    {U'消',0x8fc1,482}, {U'済',0x8dcf,915}, {U'減',0x8cb8,937}, {U'準',0x8f80,763},
    {U'無',0x96b3,642}, {U'率',0x97a6,494}, {U'理',0x979d,643}, {U'生',0x90b6,464},
    {U'用',0x9770,447}, {U'画',0x89e6,837}, {U'略',0x97aa,1648}, {U'直',0x92bc,722},
    {U'省',0x8fc8,1944}, {U'確',0x8a6d,1116}, {U'示',0x8ea6,1148}, {U'秒',0x9562,1199},
    {U'移',0x88da,1034}, {U'章',0x8fcd,402}, {U'等',0x9399,1150}, {U'細',0x8dd7,1272},
    {U'終',0x8f49,785}, {U'絵',0x8a47,964}, {U'維',0x88db,1570}, {U'縮',0x8f6b,1425},
    {U'自',0x8ea9,733}, {U'行',0x8d73,678}, {U'表',0x955c,781}, {U'補',0x95e2,1459},
    {U'要',0x9776,944}, {U'解',0x89f0,738}, {U'言',0x8cbe,664}, {U'設',0x90dd,1010},
    {U'試',0x8e8e,717}, {U'話',0x9862,777}, {U'詳',0x8fda,1271},
    {U'認',0x9446,1195}, {U'語',0x8cea,1857},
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
// Header: magic, owner, incoming SP, phase, epoch(u64), pending(u64), command, exit confirmation, caller(u64).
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
// A new serial distinguishes another visit to the exit row from a late ACK
// for the same menu/selector. The ordinary click path retires pointer_shown.
struct ExitWarning {std::uint64_t viewport{};std::uint32_t shown{};} exit_warning;
std::uint32_t exit_warning_serial{};
// Consecutive, completed source frames sharing the same native action map.
// Unchanged pages can outlive the short queue of individual EE submissions.
struct PointerRun { std::uint64_t first{}, last{}, generation{}; };
PointerRun pointer_run{};
std::uint64_t pointer_shown_through{};
std::optional<unsigned> pointer_hover_selection;
struct NavigationOwner {std::shared_ptr<const PreparedPage> page;std::uint64_t viewport{};} navigation_owner;
void navigation_reset(){navigation_owner={};desktop_input::keyboard_navigation().revoke();}
void navigation_renew(std::uint32_t,std::uint32_t,const PageBinding &,bool admit=false);
struct MouseAdjustment { std::uint32_t owner{},header{},row{},mask{};std::uint64_t epoch{},frame{},viewport{};bool wide{}; int level=-1; } mouse_adjustment,level_adjustment;
void pointer_reset() { prepared_page.reset();pointer_run={};pointer_shown_through=0;pointer_hover_selection.reset();navigation_reset();mouse_adjustment={};level_adjustment={};pointer_draw={}; pointer_shown={}; pointer_surface=0; pointer_pending_draw=false;exit_warning={}; }
struct PointerInput {
    unsigned row{}; // guest selector index, including row 6 for the PC entry
    int step{}, level=-1;
    bool hover{}, cancel{};
};
std::optional<PointerInput> pointer_take();
struct HostState { HostView view; std::uint64_t epoch, completed; bool accepted; };
HostState view() {
    std::lock_guard lock(host_mutex);
    return {host_view, epoch, completed, completion_ok};
}
template<class T> void put(std::uint32_t address, T value) {
    if constexpr (sizeof(T) == 1) st8(address, std::uint8_t(value));
    else if constexpr (sizeof(T) == 2) st16(address, std::uint16_t(value));
    else if constexpr (sizeof(T) == 4) st32(address, std::uint32_t(value));
    else st64(address, std::uint64_t(value));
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
void native_slot(std::uint32_t address) {
    // The retail list sees one invisible slot if ownership is refused. The
    // self pointer is safe for its generic descriptor preface; the unsupported
    // type and a private terminator also make the fallback inert.
    put(address,address);put(address+8,std::uint16_t(0xffff));
    put(address+12,std::uint16_t(0xffff));put(address+14,std::uint16_t(0));
    put(address+widget_bytes,std::uint32_t(0));
}
bool child_adjustable(const HostView &v, const ::at1::pc_settings::Layout &p, unsigned selected, bool waiting) {
    return !waiting && !v.preview && !v.recovery && selected<p.count && adjustment_command(p.actions[selected]) &&
        setting_enabled(p.actions[selected],v.fullscreen);
}
constexpr int presented_x24(std::int64_t x24,bool wide,float x_scale=::at1::camera::active_x_scale()) {
    // Map only the hit edge in fixed96, not the size of the authored widget.
    return int(wide ? ::at1::ui_coordinates::source::wide_numerator(x24,320*24,x_scale) : 4*x24);
}
constexpr std::array<int,4> plate_box(Plate p,int x,int y,bool wide,float x_scale) {
    return {presented_x24(24*(x+p.x),wide,x_scale),pointer_units*(y+p.y),
            presented_x24(24*(x+p.x+p.width),wide,x_scale),pointer_units*(y+p.y+p.height)};
}
bool has_desktop_exit(std::uint32_t h,const PageBinding &b) {
    // Title Options uses the same System compositor but keeps its original options.
    return read<std::uint64_t>(h+40)==b.wrapper_caller;
}
unsigned root_rows(std::uint32_t h,const PageBinding &b) {return first_pc_row+1+has_desktop_exit(h,b);}
void root(std::uint32_t owner, std::uint32_t h, const PageBinding &b) {
    desktop_input::keyboard_navigation().close_settings(h);
    pointer_reset();
    put(owner, h + root_offset);
    put(owner+b.rows_offset,std::uint16_t(root_rows(h,b)));
    put(owner+b.selected_offset,std::uint16_t(first_pc_row));
    put(h+exit_armed_offset,std::uint32_t(0));
    put(h + 12, std::uint32_t(1));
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
    if (!taken || value != request) return false;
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
    if (!state.view.available || !help_layout_valid(b) ||
        c.r[29].d[0] != sp ||
        (c.r[31].d[0] != b.wrapper_caller && (c.r[31].d[0]!=b.title_wrapper_caller || !title_options_origin(sp,b))) || c.r[28].d[0] != b.global_pointer ||
        sp < b.owner_bytes + extra_bytes || sp - b.owner_bytes - extra_bytes < b.stack_floor ||
        (sp & 15u) ||
        !span(sp - b.owner_bytes - extra_bytes, b.owner_bytes + extra_bytes)) return;
    const auto h = sp - extra_bytes, owner = h - b.owner_bytes;
    // Original prologue still allocates and initializes its own 1600 bytes.
    put(h, magic); put(h + 4, owner); put(h + 8, sp); put(h + 12, std::uint32_t(0));
    put(h + 16, state.epoch); put(h + 24, std::uint64_t(0));
    put(h+exit_armed_offset,std::uint32_t(0));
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
    native_slot(h+root_offset);
    native_slot(h+child_offset);
    put(owner, h + root_offset);
    put(owner+b.rows_offset,std::uint16_t(root_rows(h,b)));
    // Real selector initializer owns its 1024 cells. Keep the retail six intact.
    for (unsigned row=first_pc_row;row<root_rows(h,b);++row)
        put(owner+b.selector_offset+row,std::uint8_t(3));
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
       (phase==2 && !::at1::pc_settings::same_control_scope(v,state.view)) ||
       read<std::uint32_t>(h+12)!=phase || read<std::uint32_t>(owner)!=h+(phase==1?root_offset:child_offset) ||
       read<std::uint64_t>(h+24) || ps2::frame_count()!=ps2::frames_run() || !env.published || !env.focused || env.viewport_revision!=n.viewport || env.widescreen!=v.widescreen) {
        navigation_reset();return;
    }
    const auto settings=admit && phase==2 ? desktop_input::SettingsKeyboardScope{h,p.epoch,v.preview,v.recovery} : desktop_input::SettingsKeyboardScope{};
    desktop_input::keyboard_navigation().publish(ps2::frame_count(),n.viewport,settings);
}
}

static bool adjustment_current(const Cpu &c,const PageBinding &b,const MouseAdjustment &p) {
    const auto env=desktop_input::pointer_bridge().environment();
    const auto frame=ps2::frame_count();
    return env.published && env.focused && env.viewport_revision==p.viewport && env.widescreen==p.wide &&
        c.r[16].d[0]==p.owner && c.r[29].d[0]+32==p.owner && c.r[28].d[0]==b.global_pointer &&
        read<std::uint64_t>(p.owner-16)==b.update_caller && header(p.owner,b)==p.header &&
        read<std::uint32_t>(p.header+12)==1 && read<std::uint32_t>(p.owner)==p.header+root_offset &&
        read<std::uint16_t>(p.owner+b.selected_offset)==p.row && view().epoch==p.epoch &&
        frame>=p.frame && frame-p.frame<=2;
}
std::uint32_t mouse_pressed(Cpu &c,const PageBinding &b,std::uint32_t original,std::uint32_t tested_mask) {
    const auto p=mouse_adjustment;
    if(!p.mask)return original;
    if(original || (tested_mask!=32 && tested_mask!=128) || c.r[14].d[0]!=b.input || !adjustment_current(c,b,p)) {
        mouse_adjustment={};return original;
    }
    if(tested_mask!=p.mask)return original;
    if(p.level>=0)level_adjustment=p;
    mouse_adjustment={};return original|p.mask;
}

std::uint32_t mouse_level(Cpu &c,const PageBinding &b,std::uint32_t original,unsigned setting) {
    const auto p=level_adjustment;level_adjustment={};
    if(p.level<0)return original;
    if(p.level>100 || p.row<3 || p.row>4 || setting!=(p.row==3?4u:3u) ||
       c.r[13].d[0]!=b.settings || !adjustment_current(c,b,p))return c.r[15].w[0];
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
    const auto send=[&](Command command,int step) {
        std::uint64_t id;
        {
            std::lock_guard lock(host_mutex);
            if(queued || taken || !host_view.available || epoch!=state.epoch ||
               !::at1::pc_settings::same_control_scope(state.view,host_view))return;
            id=++sequence;
            request={id,command,step,state.view.preview,state.view.recovery};
            queued=true;
        }
        put(h+24,id);put(h+32,std::uint32_t(command));
    };
    auto result=c.r[2].d[0];
    if(phase!=1) {
        if(selected>=rows)throw std::runtime_error("System page selector drift");
        if(phase!=2)throw std::runtime_error("System page lifetime drift");
        c.r[2].sd[0]=0;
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
    }
    if (phase==1 && read<std::uint64_t>(h+24)) {
        if (read<std::uint64_t>(h+24)==state.completed)put(h+24,std::uint64_t(0));
        c.r[2].sd[0]=0;
        return true;
    }
    std::optional<PointerInput> mouse;
    if(pointer_shown.owner==owner && pointer_shown.header==h) {
        // 11EDE4 returns 5 at idle. A button or selector repeat takes priority
        // over any click on this picture, including an unconfirmed hover.
        if((result!=0 && result!=5) || read<std::uint32_t>(b.input+8) ||
           read<std::uint16_t>(b.input+26) || read<std::uint16_t>(b.input+30)) {
            pointer_revoke();desktop_input::pointer_bridge().clear();
        } else if((mouse=pointer_take())) {
            if(!mouse->cancel) {
                selected=std::uint16_t(mouse->row);
                put(owner+b.selected_offset,selected);
            }
            if(phase==1 || mouse->hover)
                at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
            if(phase==1) {
                if(selected>=first_pc_row && !mouse->hover)c.r[2].sd[0]=1;
                else if(mouse->step)mouse_adjustment={owner,h,selected,mouse->step<0?128u:32u,
                    state.epoch,ps2::frame_count(),pointer_draw.viewport,pointer_draw.wide,mouse->level};
            } else if(mouse->hover)return true;
            else result=mouse->cancel?2:1;
        }
    }
    if (phase == 1) {
        auto armed=read<std::uint32_t>(h+exit_armed_offset);
        desktop_input::HostEnvironment env{};
        if(selected==exit_row)env=desktop_input::pointer_bridge().source_environment();
        const bool focused=env.published && env.focused && env.viewport_revision;
        const auto disarm=[&] {
            put(h+exit_armed_offset,std::uint32_t(0));
            exit_warning={};armed=0;
        };
        if(armed && (!focused || exit_warning.viewport!=env.viewport_revision))disarm();
        if (selected < first_pc_row) return false; // complete original handlers
        if (selected >= root_rows(h,b)) throw std::runtime_error("System page selector drift");
        if (selected==exit_row) {
            if(c.r[2].d[0]==1) {
                if(state.view.available && focused) {
                    if(!armed) {
                        if(!++exit_warning_serial)++exit_warning_serial;
                        put(h+exit_armed_offset,exit_warning_serial);
                        exit_warning={env.viewport_revision,0};
                    } else if(exit_warning.shown==armed) {
                        send(Command::quit_to_desktop,1);
                        disarm();
                    }
                    // Pre-ACK confirmations are consumed, never replayed.
                    pointer_revoke();desktop_input::pointer_bridge().clear();
                }
                c.r[2].sd[0]=0;
            } else if (c.r[2].d[0]==2 && armed) {
                disarm();
                pointer_revoke();desktop_input::pointer_bridge().clear();
                c.r[2].sd[0]=0;
            }
            return true;
        }
        if (c.r[2].d[0] == 1 && state.view.available) {
            send(Command::begin, 1);
            if (read<std::uint64_t>(h + 24)) {
                pointer_reset();
                put(h + 12, std::uint32_t(2)); put(owner, h + child_offset);
                put(owner + b.selected_offset, std::uint16_t(0));
            }
            c.r[2].sd[0] = 0;
        }
        return true; // root cancel result 2 still reaches original cleanup
    }
    if(state.view.section == Section::controls && state.view.key_capture)return true;
    // Apply a coordinate command already accepted for this picture first.
    // The modal keeps Escape until the corresponding host edit has settled.
    const desktop_input::SettingsKeyboardScope scope{h,state.epoch,state.view.preview,state.view.recovery};
    if (!mouse && desktop_input::keyboard_navigation().take_settings_finish(scope)) {
        const auto command=state.view.section == Section::controls ? ::at1::pc_settings::back_action(state.view).command : Command::finish;
        send(command,1);
        at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
        return true;
    }
    // The guest selector still refers to the rows installed by decorate_page.
    // After timeout its Keep row can already mean Back or Retry in the host.
    if(!mouse && result==1 && prepared_page && !prepared_page->model.root &&
       prepared_page->owner==owner && prepared_page->epoch==state.epoch &&
       !::at1::pc_settings::same_control_scope(prepared_page->model.view,state.view))return true;
    const auto layout=::at1::pc_settings::layout(state.view);
    if(result==2)send(::at1::pc_settings::back_action(state.view).command,1);
    else if(selected<layout.count) {
        const auto command=layout.actions[selected];
        const auto buttons=read<std::uint32_t>(b.input+8);
        const int step=mouse?mouse->step:(buttons&128)?-1:(buttons&32)||result==1?1:0;
        if(command==Command::key_edit) {
            if(result==1)send(command,int(selected)+1);
        } else if(command==Command::key_page) {
            if(step)send(command,step);
        } else if(!adjustment_command(command)) {
            if(result==1)send(command,1);
        } else if(step && child_adjustable(state.view,layout,selected,false))send(command,step);
    }
    if (mouse && read<std::uint64_t>(h+24))
        at1_input_prompts::accepted_input(at1_input_prompts::Device::keyboard_mouse);
    return true;
}

bool prepare_page(Cpu &c, const Binding &original, const PageBinding &b) {
    const auto owner = c.r[4].w[0], h = header(owner, b);
    const auto refuse=[&] {
        // An admitted page has only a marker, never space for the original
        // 47 mutable records. Losing its caller/header proof must not send
        // that marker to the original table writer.
        const auto candidate=owner+b.owner_bytes;
        const bool marker=span(owner,b.owner_bytes+extra_bytes) &&
            read<std::uint32_t>(owner)>=candidate && read<std::uint32_t>(owner)<candidate+extra_bytes;
        const bool original_initialization=h && !read<std::uint32_t>(h+12) && read<std::uint32_t>(owner)==b.widgets;
        if(marker || (h && !original_initialization))throw std::runtime_error("owned native System preparation refused");
        return false;
    };
    if (!h || c.r[4].d[0] != owner || c.r[29].d[0] + 32 != owner ||
        c.r[31].d[0] != b.prepare_continuation || c.r[28].d[0] != b.global_pointer) return refuse();
    const auto phase = read<std::uint32_t>(h + 12);
    if ((phase != 1 && phase != 2) ||
        read<std::uint32_t>(owner) != h + (phase==1?root_offset:child_offset)) return refuse();
    navigation_renew(owner,h,b);
    // The original selector and handlers retain their state. Native paint
    // consumes those settings directly; no guest widget values are produced.
    c.pc = b.prepare_continuation;
    c.budget -= static_cast<std::int32_t>(original.instruction_budget) -
        (phase==1 && read<std::uint16_t>(owner+b.selected_offset)>=6 ? 1 : 0);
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
    }
    const auto language=[] {
        std::lock_guard lock(pc_settings_text_mutex);return pc_settings_text;
    }();
    auto next=std::make_shared<PreparedPage>(PreparedPage{
        ::at1::pc_settings::build(state.view,selected,waiting,is_root,language.get(),
            is_root && has_desktop_exit(h,b),is_root && read<std::uint32_t>(h+exit_armed_offset)!=0),
        owner,h,state.epoch,state.completed,language,b.root_skin,{},{}});
    if(is_root && !b.root_skin.elements.empty()) {
        for(unsigned i=0;i<next->settings.size();++i)next->settings[i]=read<std::int8_t>(b.settings+i);
        for(unsigned i=0;i<next->values.size();++i) {
            const auto selected=unsigned(next->settings[i]);
            if(selected>=b.root_skin.choices[i].size())throw std::runtime_error("System setting value drift");
            auto text=at1_ui_text::system_value(b.root_skin.choices[i][selected]);
            if(!text)throw std::runtime_error("owned native System value source refused");
            next->values[i]=std::move(*text);
        }
    }
    prepared_page=std::move(next);
}

namespace {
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
                  std::vector<at1::native_ui::Quad> &out, bool key_list=false) {
    namespace ui = at1::native_ui;
    std::vector<ui::Quad> line;
    if (!::at1::text_renderer::line(text,0,y,raster,line)) return false;
    if (line.empty()) return true;
    const auto right = run_right24(line), fit = std::int64_t(width) * 24;
    std::size_t end = line.size(), next = end;
    if (right > fit || line.size()>line_glyphs) {
        // Choose the last word break which fits both lines. A long device
        // name or error token can break between glyphs instead of clipping.
        end = 0;
        const auto fits=[&](std::size_t first,std::size_t after) {
            return first<=line_glyphs && after<line.size() && line.size()-after<=line_glyphs &&
                run_right24(std::span(line).first(first))<=fit && right-ui::origin24(line[after])<=fit;
        };
        // Prefer a line break between bindings over splitting "Right Ctrl".
        for (bool keys_only:{true,false}) {
            if(keys_only && !key_list)continue;
            for (std::size_t i=line.size()-1;i && !end;--i) {
                if(text[i]!=U' ' || text[i-1]==U' ' || (keys_only && text[i-1]!=U','))continue;
                auto after=i+1;
                while(after<text.size() && text[after]==U' ')++after;
                if(fits(i,after)){end=i;next=after;}
            }
        }
        for (std::size_t i = line.size()-1; i && !end; --i)
            if (fits(i,i)) end = next = i;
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
    if(text.size()<2)return false;
    text.remove_prefix(2);
    const auto split = text.find(U": ");
    // Append both runs to the page allocation. Only publish the row after
    // both widths pass, so an overlong edit can retry without stale glyphs.
    const auto start=out.size();
    struct PendingRow {
        std::vector<ui::Quad> &glyphs;
        std::size_t first;
        bool accepted{};
        ~PendingRow() {if(!accepted)glyphs.resize(first);}
    } row{out,start};
    if (!::at1::text_renderer::line(text.substr(0,split),0,y,raster,out)) return false;
    const auto name_width=run_right24(std::span(out).subspan(start));
    if(!name_width)return false;
    const auto middle=out.size();
    if(split!=text.npos && !::at1::text_renderer::line(text.substr(split+2),0,y,raster,out))return false;
    const auto value_width=run_right24(std::span(out).subspan(middle));
    if(split!=text.npos && !value_width)return false;
    if(name_width+(value_width?10*24+value_width:0)>(right-left)*24)return false;
    const auto name_x=value_width?left*24:((left+right)*24-name_width)/2;
    for(auto &q:std::span(out).subspan(start,middle-start))ui::position24(q,ui::origin24(q)+name_x);
    for(auto &q:std::span(out).subspan(middle))ui::position24(q,ui::origin24(q)+right*24-value_width);
    row.accepted=true;
    return true;
}
}

namespace {
using PcAtlas = std::array<at1::native_ui::Glyph, at1::caption_outline::glyph_count>;
// Prepared during window initialization, before the EE thread starts.
std::unique_ptr<const PcAtlas> bundled_pc_font;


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
    const auto bytes = at1::caption_outline::read_bundled_face(root / profile.file);
    const at1::caption_outline::Font face(bytes, at1::caption_outline::bundled_face);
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
#ifdef AT1_PC_FONT_SHA256
    // Keep the 24px tiles and advances as the layout authority. Only the
    // coverage sent to the renderer gets denser. The fallback face should
    // not become blurry merely because the optional Days One catalog is off.
    try {
#ifndef _WIN32
        const auto &outline = face;
#else
        const auto bytes = at1::caption_outline::read_bundled_face(root / profile.file);
        const at1::caption_outline::Font outline(bytes, at1::caption_outline::bundled_face);
#endif
        constexpr int density = at1::native_ui::label_raster_density;
        constexpr int side = at1::native_ui::label_font_units;
        for (unsigned i = 0; i < atlas->size(); ++i) {
            const auto glyph = outline.rasterize_pixels(at1::caption_outline::scalar(i), profile.em*density);
            const int x = density + glyph.x, y = profile.baseline*density + glyph.y;
            if (x < 0 || y < 0 || x + int(glyph.width) > side || y + int(glyph.height) > side)
                throw std::runtime_error("settings outline exceeds its tile");
            auto high = std::make_shared<at1::native_ui::HighGlyph>();
            for (unsigned row = 0; row < glyph.height; ++row) {
                for (unsigned col = 0; col < glyph.width; ++col) {
                    const auto alpha = (glyph.alpha[row*glyph.width+col]*15+127)/255;
                    const auto px = x+col;
                    (*high)[(y+row)*(side/2)+px/2] |= std::uint8_t(alpha<<((px&1)*4));
                }
            }
            (*atlas)[i].high = std::move(high);
        }
    } catch (const std::exception &error) {
        // The canvas contract requires the entire page to use one density.
        for (auto &tile : *atlas) tile.high.reset();
        std::fprintf(stderr,"[at1-native-ui] bundled PC outlines unavailable: %s\n",error.what());
    }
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

// Hardware names are opaque user/OS text, not authored UI strings. Admit
// supported scalars from the page face and the other native atlas, but one
// unavailable glyph must not refuse the entire Audio page.
template<bool Japanese>
bool audio_device_glyph(char32_t scalar, at1::native_ui::Glyph &out) {
    const auto face=at1::native_ui::rasterizer.load();
    if constexpr(Japanese) {
        if(rasterize_japanese_pc_glyph(scalar,out) || pc_edit_tile(scalar,out))return true;
        return rasterize_japanese_pc_glyph(U'?',out);
    }
    if(face && face(scalar,out))return true;
    if(rasterize_japanese_pc_glyph(scalar,out)) {
        // Keep the authenticated retail ink and its advances, but match the
        // PC page's coverage lattice. A mixed-density canvas cannot submit.
        at1::native_ui::Glyph probe;
        if(face && face(U'?',probe) && probe.high) {
            auto high=std::make_shared<at1::native_ui::HighGlyph>();
            for(unsigned y=0;y<24;++y)for(unsigned x=0;x<24;++x) {
                const auto a=(out.alpha4[y*12+x/2]>>((x&1)*4))&15;
                const auto packed=std::uint8_t(a|(a<<4));
                for(unsigned dy=0;dy<4;++dy) {
                    const auto i=(y*4+dy)*48+x*2;
                    (*high)[i]=(*high)[i+1]=packed;
                }
            }
            out.high=std::move(high);
        }
        return true;
    }
    return face && face(U'?',out);
}

namespace {
constexpr std::array<unsigned,4> value_panel_rows{0,1,2,5};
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

struct PageScene {
    std::vector<::at1::pc_settings::ChromeSprite> sprites;
    struct Event {
        std::size_t before{};
        ::at1::native_ui::Canvas canvas;
        const ::at1::system_menu::Element *number{};
    };
    std::vector<Event> events;
};
void prepare_root_number(const ::at1::system_menu::Skin &skin,const ::at1::system_menu::Element &element) {
    const auto &sprite=skin.sprites[element.first_sprite];
    // The numeric widget publishes its font configuration before drawing.
    // Following source consumers retain this state; the native page keeps
    // that ordered side effect without rebuilding a guest text descriptor.
    write(skin.numeric_font,element.source);
    write(skin.numeric_font+28,std::int32_t(sprite.width));
    write(skin.numeric_font+32,std::int32_t(sprite.height));
    write(skin.numeric_font+36,0u); // authenticated root font spacing
    write(0xa76d50,2u);
    write(0xa76d54,read<std::uint32_t>(0x56e288));
    write(0xa76d58,read<std::uint32_t>(0x56e28c));
    const auto tint=read<std::uint32_t>(0xa7a778);
    const auto color=tint?tint:0x80808080u;
    write(0xa7a764,color&255u);write(0xa7a768,(color>>8)&255u);write(0xa7a774,(color>>16)&255u);
    write(0xa7a760,0u);write(0xa7a76c,0u);write(0xa7a770,0u);
    write(0xc2654c,1u);write(0xc26550,0u);
}
struct SceneScale {
    std::uint32_t fcr;
    const std::uint32_t x=read<std::uint32_t>(0x56e288),y=read<std::uint32_t>(0x56e28c);
    const float displayed=::at1::camera::active_x_scale();
    std::uint32_t scaled(int value,bool vertical=false) {
        return fp::ee::mul(fcr,fp::cvt_s_w(unsigned(value)),vertical?y:x);
    }
    int operator()(int value,bool vertical=false) {
        return int(fp::cvt_w_s(scaled(value,vertical)));
    }
};

void prepare_root_scene(SceneScale &scale,const PageBinding &b,const PreparedPage &page,
                        PointerSnapshot *pointer,int x,int y,PageScene &scene) {
    namespace pc=::at1::pc_settings;
    using ::at1::system_menu::PaintKind;
    using ::at1::system_menu::ValueKind;
    const auto &skin=page.root_skin;
    auto &out=scene.sprites;
    const auto fixed=[&](pc::Rect r){return pc::Rect{x+16*r.x,y+16*r.y,16*r.width,16*r.height};};
    const auto opacity=read<std::uint8_t>(b.fade);
    for(const auto &element:skin.elements) {
        if(element.selected_row>=0 && unsigned(element.selected_row)!=page.model.selected)continue;
        auto r=element.rect;
        if(element.value_setting>=0 && element.value!=ValueKind::fixed) {
            const int value=page.settings[unsigned(element.value_setting)];
            if(!skin.divisor)throw std::runtime_error("System meter divisor drift");
            const int extent=value*int(skin.extent)/int(skin.divisor);
            if(element.value==ValueKind::fill)r.width=extent;
            else r.x+=extent+skin.knob_bias;
        }
        if(element.kind==PaintKind::value) {
            if(pointer && opacity) {
                const auto row=unsigned(element.value_setting);
                if(row>=page.values.size())throw std::runtime_error("System text row drift");
                // The original centered type-16 value shifts its anchor by
                // half the shrink of the 18px source cell. Its native face is
                // shared with the ordinary menu-label consumer.
                const int vx=x-1728*16+16*(r.x+(18-scale(18))/2);
                const int vy=y-1824*16+16*(r.y+(18-scale(18,true))/2);
                ::at1::native_ui::Canvas canvas;
                if(!at1_ui_text::prepare_setting_value(page.values[row],vx,vy,opacity,canvas))
                    throw std::runtime_error("owned native System value layout refused");
                canvas.visual_owner={::at1::native_ui::VisualProducer::system_menu,page.owner,2+row};
                scene.events.push_back({out.size(),std::move(canvas),nullptr});
            }
            continue;
        }
        unsigned variant=0;
        if(element.variant_setting>=0)variant=unsigned(page.settings[unsigned(element.variant_setting)]);
        if(element.first_sprite>=skin.sprites.size() || variant>=element.sprite_count ||
           element.sprite_count>skin.sprites.size()-element.first_sprite)
            throw std::runtime_error("System sprite recipe drift");
        const auto *sprites=skin.sprites.data()+element.first_sprite;
        const auto &s=sprites[variant];
        const bool additive=(sprites[0].flags&256)!=0;
        auto geometry=fixed(r);
        const auto begin=out.size();
        switch(element.kind) {
        case PaintKind::sprite: {
            geometry={x+16*(r.x+s.x),y+16*(r.y+s.y),s.width*16,s.height*16};
            // The sound mode combines a logo and a caption. Split only an
            // installed translation, in the transparent gap between them.
            // The original atlas still owns the logo, tint, scale and fade.
            if(element.variant_setting>=0 && at1_texture_labels::system_caption) {
                const auto source=element.source+variant*unsigned(sizeof(s));
                const auto band=at1_texture_labels::system_caption(source);
                const int top=int(band.preserve_top);
                if(top>0 && top<s.height && int(band.width)==s.width) {
                    auto logo=s,caption=s;
                    logo.height=std::int16_t(top);logo.v1=std::int16_t(s.v0+top-1);
                    caption.height-=logo.height;caption.v0+=logo.height;
                    auto upper=geometry,lower=geometry;
                    upper.height=top*16;lower.y+=upper.height;lower.height-=upper.height;
                    out.push_back({logo,upper,pc::SpriteMode::ordinary,additive});
                    out.push_back({caption,lower,pc::SpriteMode::ordinary,additive,source});
                    break;
                }
            }
            out.push_back({s,geometry,pc::SpriteMode::ordinary,additive,
                element.target>=0 && element.target<6?element.source:0u});
            break;
        }
        case PaintKind::mirror:
            geometry={16*((x>>4)+r.x+s.x),16*((y>>4)+r.y+s.y),scale(s.width)*16,scale(s.height,true)*16};
            out.push_back({s,geometry,pc::SpriteMode::mirrored,additive});
            break;
        case PaintKind::stretch:
            geometry={x+16*scale(r.x+s.x),y+16*scale(r.y+s.y,true),16*scale(r.width),16*scale(r.height,true)};
            out.push_back({s,geometry,pc::SpriteMode::extent,additive});
            break;
        case PaintKind::panel: {
            const int width=scale(r.width),height=scale(r.height,true);
            geometry={x+16*(r.x+(r.width-width)/2),y+16*(r.y+(r.height-height)/2),16*width,16*height};
            pc::nine_slice(out,sprites,geometry,additive);
            break;
        }
        case PaintKind::bezel:
            geometry.x+=s.x*16;geometry.y+=s.y*16;
            pc::horizontal_slice(out,sprites,geometry);
            break;
        case PaintKind::number: {
            std::array<char,12> digits{};
            const auto end=std::to_chars(digits.data(),digits.data()+digits.size(),int(page.settings[unsigned(element.value_setting)]));
            if(end.ec!=std::errc{})throw std::runtime_error("System number value drift");
            auto &fcr=scale.fcr;
            const auto add_pixel=[&](int value,std::uint32_t delta) {
                return int(std::int16_t(fp::cvt_w_s(fp::ee::add(fcr,fp::cvt_s_w(unsigned(value)),delta))));
            };
            const auto anchor=[&](int origin,int offset,int center,bool vertical) {
                const auto sum=fp::ee::add(fcr,fp::cvt_s_w(unsigned(origin>>4)),scale.scaled(offset,vertical));
                return int(std::int16_t(fp::cvt_w_s(fp::ee::sub(fcr,sum,fp::cvt_s_w(unsigned(center))))));
            };
            const auto digit=[&](char ch)->const pc::Sprite & {
                const auto index=ch=='-'?11u:unsigned(ch-'0');
                if(index>=element.sprite_count)throw std::runtime_error("System number font drift");
                return sprites[index];
            };
            const int count=int(end.ptr-digits.data());
            int measured=0;
            for(int i=0;i<count;++i) {
                const auto &glyph=digit(digits[std::size_t(i)]);
                measured=add_pixel(measured,scale.scaled(glyph.u1-glyph.u0+1));
            }
            int pen=std::int16_t(anchor(x,r.x,1728,false)-measured);
            const int top=anchor(y,r.y,1824,true);
            if(pointer)scene.events.push_back({out.size(),{},&element});
            for(int i=0;i<count;++i) {
                const auto &glyph=digit(digits[std::size_t(i)]);
                // Position truncates to signed pixels, while extents keep
                // the source's unsigned fixed16 conversion after scaling.
                const int gx=add_pixel(pen,scale.scaled(glyph.x)),gy=add_pixel(top,scale.scaled(glyph.y));
                const auto extent=[&](int size,bool vertical) {
                    const float value=std::bit_cast<float>(scale.scaled(size*16,vertical));
                    const auto converted=value<=0?0u:value>=4294967295.0?0xffffffffu:std::uint32_t(value);
                    return std::bit_cast<std::int32_t>(converted);
                };
                out.push_back({glyph,{16*(1728+gx),16*(1824+gy),extent(glyph.width,false),extent(glyph.height,true)},pc::SpriteMode::number});
                pen=add_pixel(pen,scale.scaled(glyph.width+glyph.x));
            }
            break;
        }
        case PaintKind::value:break;
        }
        if(!pointer || element.target<0 || opacity!=128 || (read<std::uint32_t>(0xa7a778)>>24)!=128 || out.size()==begin)continue;
        pc::Rect hit=geometry;
        // A localized System caption can have a wider canvas than its source
        // sprite. Untranslated, missing and legacy labels keep their own width.
        if(element.kind==PaintKind::sprite && element.target<6 && at1_texture_labels::system_caption) {
            const auto width=at1_texture_labels::system_caption(element.source).width;
            if(width)hit.width=16*int(width);
        }
        if(element.kind==PaintKind::panel) {
            if(geometry.width!=16*r.width || geometry.height!=16*r.height)continue;
            hit=fixed(element.hit);
        }
        RootTarget target;
        const int left=hit.x-1728*16,top=hit.y-1824*16;
        if(left<0 || top<0 || hit.width<=0 || hit.height<=0 || left+hit.width>640*16 || top+hit.height>448*16)continue;
        target.shown=true;target.bounds16={left,top,left+hit.width,top+hit.height};
        pointer->original[unsigned(element.target)]=root_display_target(target,pointer->wide,scale.displayed);
    }
}

// Both the cold texture probe and the final draw walk the same sprite recipe.
// Only the draw needs text events and a map of the authored hit regions.
PageScene page_scene(const Cpu &cpu,const PageBinding &b,const PreparedPage &page,
                     int fx,int fy,PointerSnapshot *pointer=nullptr) {
    namespace pc=::at1::pc_settings;
    const auto &model=page.model;
    PageScene scene;
    auto &out=scene.sprites;
    out.reserve(model.root?160:128);
    SceneScale scale{cpu.fcr31};
    if(model.root)prepare_root_scene(scale,b,page,pointer,fx,fy,scene);
    const int x=fx/16,y=fy/16;
    const bool wide=model.view.widescreen;
    const auto bounds=[&](Plate p) { return plate_box(p,x-1728,y-1824,wide,scale.displayed); };
    const auto fixed=[&](Plate p) { return pc::Rect{16*(x+p.x),16*(y+p.y),16*p.width,16*p.height}; };
    const auto scaled=[&](Plate p) {
        const int w=scale(p.width),h=scale(p.height,true);
        return pc::Rect{16*(x+p.x+(int(p.width)-w)/2),16*(y+p.y+(int(p.height)-h)/2),16*w,16*h};
    };
    const auto plate=[&](Plate p,bool selected=false) {
        const auto geometry=scaled(p);
        pc::nine_slice(out,b.pc_skin.data()+(selected?pc::selection_art:pc::plate_art),geometry,selected);
        // Match the root retail-panel policy: a fully opaque glyph run may
        // precede the end of the plate scale animation. The settled hit rect
        // is not owned until the actual painted plate occupies it.
        return geometry.width==16*p.width && geometry.height==16*p.height;
    };
    const auto bezel=[&](Plate p) {
        pc::horizontal_slice(out,b.pc_skin.data()+pc::bezel_art,fixed(p));
    };
    if(model.root) {
        const auto action=[&](Plate p,unsigned row) {
            const bool settled=plate(p);
            if(model.selected==row)plate(p,true);
            bezel(p);
            if(pointer && settled)pointer->bounds[row-first_pc_row]=bounds(p);
        };
        action(pc_entry_plate(model.exit_available),first_pc_row);
        if(model.exit_available)action(exit_plate,exit_row);
        return scene;
    }
    const auto &layout=model.controls;
    for(unsigned i=0;i<layout.count;++i) {
        const auto row=child_plate(i);
        const bool settled=plate(row);
        if(pointer && settled)pointer->bounds[i]=bounds(row);
    }
    const auto help=help_plate(b);
    plate(help);
    if(model.selected<layout.count)plate(child_plate(model.selected),true);
    for(unsigned i=0;i<layout.count;++i)bezel(child_plate(i));
    if(b.pc_skin[pc::help_art].texture)
        pc::nine_slice(out,b.pc_skin.data()+pc::help_art,scaled(help),false);
    if(child_adjustable(model.view,layout,model.selected,model.waiting)) {
        const auto row=child_plate(model.selected);
        const auto left=child_arrow(row,false),right=child_arrow(row,true);
        const auto &s=b.pc_skin[pc::arrow_art];
        out.push_back({s,fixed(left),pc::SpriteMode::ordinary,true});
        auto r=fixed(right);
        r.width=scale(s.width)*16;
        r.height=scale(s.height,true)*16;
        out.push_back({s,r,pc::SpriteMode::mirrored,true});
        // The mirrored arrow uses scaled source extents. Do not publish a
        // full-size arrow pair while either it or its owning plate is moving.
        if(pointer && pointer->bounds[model.selected]!=std::array<int,4>{} &&
           r.width==16*right.width && r.height==16*right.height) {
            pointer->arrow_row=model.selected;
            pointer->arrows={bounds(left),bounds(right)};
        }
    }
    return scene;
}

}

namespace {
struct ChromeLoadRequest {unsigned index{},descriptor{};};
int draw_native_list_impl(Cpu &c, const PageBinding &b, ChromeLoadRequest *cold) {
    namespace ui = at1::native_ui;
    const auto list = c.r[16].w[0], sp = c.r[29].w[0], context = c.r[19].w[0];
    // The complete native child and the parent entry are one owned slot.
    const auto root_text=root_offset;
    const auto root_delta=root_text+b.owner_bytes;
    const auto root_owner=list>=root_delta?list-root_delta:0;
    const auto root_h=root_owner?header(root_owner,b):0;
    const bool is_root=root_h && read<std::uint32_t>(root_h+12)==1 &&
        read<std::uint32_t>(root_owner)==root_h+root_offset;

    const auto list_offset=is_root?root_text:child_offset;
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
    if (!b.native_list_caller ||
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
    if(cold) {
        const auto missing=chrome_cold_descriptor.load(std::memory_order_acquire);
        if(!missing)return 2;
        const auto potentially_cold=[&](const ::at1::pc_settings::Sprite &s) {
            return s.width>0 && s.height>0 && missing(unsigned(s.texture));
        };
        // Most frames already have all their atlases. Only inspect the exact
        // visible sprite recipe on a potential miss, without preparing glyphs
        // or publishing any draw/interactive state.
        if(!std::any_of(b.pc_skin.begin(),b.pc_skin.end(),potentially_cold) &&
           (!is_root || !std::any_of(prepared->root_skin.sprites.begin(),prepared->root_skin.sprites.end(),potentially_cold)))
            return 2;
        if(read<std::uint32_t>(list)!=list || read<std::uint32_t>(list+widget_bytes) ||
           read<std::uint8_t>(b.fade)>128)return refuse(9);
        const auto scene=page_scene(c,b,*prepared,int(fx),int(fy));
        for(const auto &item:scene.sprites) {
            const auto &s=item.source;const auto &r=item.fixed16;
            if(r.width<=0 || r.height<=0 || s.width<=0 || s.height<=0)continue;
            if(const auto descriptor=missing(unsigned(s.texture))) {
                *cold={unsigned(s.texture),descriptor};
                break;
            }
        }
        return 2;
    }
    const int origin_x=int(fx/16-1728), origin_y=int(fy/16-1824);
    const int canvas_y = is_root ? 0 : child_canvas_y;
    const auto &model=prepared->model;
    ui::Canvas canvas{origin_x,origin_y+canvas_y,child_canvas_width,
                      is_root ? entry_plate.y+entry_plate.height : canvas_height,{},2};
    canvas.visual_owner={ui::VisualProducer::system_menu,owner,is_root ? 0u : 1u};
    auto &quads=canvas.glyphs;
    auto glyph_budget=is_root?model.entry.size()+model.exit.size():model.title.size()+model.note.size();
    if(!is_root)for(const auto &row:model.rows)glyph_budget+=row.size();
    quads.reserve(glyph_budget);
    const auto &language=prepared->language;
    const bool japanese = capture_view.japanese;
    const auto page_raster = japanese ? rasterize_japanese_pc_glyph : ui::rasterizer.load();

    PointerSnapshot pointer;pointer.owner=owner;pointer.header=h;pointer.root=is_root;
    pointer.epoch=prepared->epoch;pointer.page=prepared;pointer.wide=capture_view.widescreen;
    if(model.exit_armed)pointer.exit_warning=read<std::uint32_t>(h+exit_armed_offset);
    const auto &layout=model.controls;
    pointer.frame=ps2::frame_count()+1;
    const auto pointer_environment=desktop_input::pointer_bridge().environment();
    pointer.viewport=pointer_environment.viewport_revision;
    bool selected_key_overflow=false;
    for (unsigned slot = 0; slot < (is_root?1u+model.exit_available:text_lines); ++slot) {
        const unsigned i=is_root?entry_index+slot:slot;
        const auto style = text_style(i,b,model.exit_available);
        const int x = style.x, y = style.y - canvas_y;
        const bool row = style.role==TextRole::row;
        if(row && i-1>=layout.count)continue;
        const bool device_label=style.role==TextRole::help && ::at1::pc_settings::visible_audio_output_label(model);
        auto raster=device_label ? (japanese ? audio_device_glyph<true> : audio_device_glyph<false>) : page_raster;
        const auto draw_line = [&](std::u32string_view text) {
            switch (style.role) {
            case TextRole::help: {
                const int width=int(help_plate(b).width-2*b.pc_help[2]);
                auto keys=::at1::pc_settings::key_details(model,selected_key_overflow);
                while(!keys.empty()) {
                    if(draw_pc_help(keys,x,y,width,page_raster,quads,true))return true;
                    const auto end=keys.rfind(U", ");
                    if(end==keys.npos)break;
                    keys.resize(end);
                    keys+=U" ...";
                }
                return draw_pc_help(text,x,y,width,raster,quads);
            }
            case TextRole::entry: {
                const auto plate=i==exit_index?exit_plate:pc_entry_plate(model.exit_available);
                return draw_pc_row(text,x,plate.x+plate.width-10,y,raster,quads);
            }
            case TextRole::heading: {
                // line() targets the full source surface. The last fixed-size
                // tile is the rightmost one on the narrower settings canvas.
                // Roll back only this run so the built-in heading can retry.
                const auto start=quads.size();
                if (!::at1::text_renderer::line(text,x,y,raster,quads)) return false;
                if (quads.size()==start || ui::valid_quad(quads.back(),canvas.width,canvas.height)) return true;
                quads.resize(start);
                return false;
            }
            case TextRole::row: {
                const auto plate = child_plate(i - 1);
                const int right=plate.x+plate.width-10;
                if(draw_pc_row(text,x,right,y,raster,quads))return true;
                // A custom name can fit the glyph cap but exceed the pixel
                // budget. Keep its action visible and offer the full name below.
                if(layout.actions[i-1]!=Command::key_edit)return false;
                selected_key_overflow|=model.selected==i-1;
                return draw_pc_row(std::u32string(text.substr(0,text.find(U": ")))+U": ...",
                                   x,right,y,raster,quads);
            }
            }
            return false;
        };
        const auto &text=::at1::pc_settings::line(model,i);
        if (!device_label && japanese && language && std::any_of(text.begin(),text.end(),[](char32_t ch){return ch>=0x0400 && ch<=0x04ff;}))
            raster=pc_edit_tile;
        if (!draw_line(text)) {
            if (!language) return refuse(8);
            // An edited line can exceed its pixel budget even with 30 glyphs.
            // Retry the built-in line with the same page-wide face.
            std::u32string builtin;
            if (!::at1::pc_settings::localized_line(i,model,builtin,nullptr,japanese)) return refuse(8);
            raster=page_raster;
            if (!draw_line(builtin)) return refuse(8);
        }
    }
    if (read<std::uint32_t>(list)!=list || read<std::uint32_t>(list+widget_bytes) || read<std::uint8_t>(b.fade)>128) return refuse(9);

    canvas.glyph_opacity = read<std::uint8_t>(b.fade);
    canvas.glyph_mode = true;
    if(ui::high_glyphs(canvas)) canvas.raster_scale=4;
    // Keep original source coordinates in both canonical writes and native
    // submission. The native scene alone applies the display aspect.
    if (!ui::valid(canvas)) return refuse(10);
    const auto chrome=chrome_submitter.load(std::memory_order_acquire);
    if(!chrome)throw std::runtime_error("owned native System chrome renderer is unavailable");
    const auto scene=page_scene(c,b,*prepared,int(fx),int(fy),&pointer);
    std::size_t first=0;
    for(const auto &event:scene.events) {
        chrome(c,std::span(scene.sprites).subspan(first,event.before-first));
        if(event.number)prepare_root_number(prepared->root_skin,*event.number);
        else if(!ui::submitter.load()(event.canvas))throw std::runtime_error("owned native System value submission refused");
        first=event.before;
    }
    chrome(c,std::span(scene.sprites).subspan(first));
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
        pointer_draw.exit_warning==pointer.exit_warning &&
        pointer_draw.page && pointer_draw.page->completed==prepared->completed &&
        (!is_root || pointer_draw.page->settings==prepared->settings) &&
        ::at1::pc_settings::same_controls(pointer_draw.page->model,prepared->model) &&
        (focus_moved || (pointer_draw.page->model.selected==prepared->model.selected && pointer_draw.original==pointer.original &&
                         pointer_draw.arrows==pointer.arrows && pointer_draw.arrow_row==pointer.arrow_row));
    pointer.focus_frame=(!same || focus_moved) ? pointer.frame : pointer_draw.focus_frame;
    if (!same) {
        if (pointer_serial==UINT64_MAX) { pointer_reset();return 2; }
        ++pointer_serial;
    }
    pointer.generation=pointer_serial;pointer_draw=pointer;pointer_binding=b;
    pointer_pending_draw=pointer_ready;
    return 2;
}

// A cold named resource can yield during I/O or allocation. Keep the
// continuation entirely on the EE stack, not in a C++ frame or host cache.
// The callee gets a normal outgoing argument area below our saved registers.
constexpr unsigned chrome_load_resume=0x1163e4, chrome_load_magic=0x43544c44;
struct alignas(16) ChromeLoadFrame {
    unsigned marker{},index{},descriptor{},original_sp{};
    Reg128 registers[32],hi,lo;
    std::uint32_t f[32],sa{},facc{},fcr31{};
};
constexpr unsigned chrome_load_home=32,chrome_load_bytes=chrome_load_home+sizeof(ChromeLoadFrame);
static_assert(chrome_load_bytes%16==0);

void restore_chrome_load(Cpu &c,const PageBinding &b,ChromeColdDescriptor missing) {
    if(c.r[31].d[0]!=chrome_load_resume)return;
    const auto sp=c.r[29].w[0];
    if(c.r[29].d[0]!=sp || (sp&15u) || !span(sp,chrome_load_bytes+48) ||
       read<unsigned>(sp+chrome_load_home)!=chrome_load_magic)
        throw std::runtime_error("Invalid native System texture continuation");
    const auto saved=read<ChromeLoadFrame>(sp+chrome_load_home);
    if(saved.original_sp!=sp+chrome_load_bytes ||
       saved.registers[29].d[0]!=saved.original_sp ||
       saved.registers[16].d[0]!=c.r[16].d[0] ||
       saved.registers[19].d[0]!=c.r[19].d[0] ||
       c.r[28].d[0]!=b.global_pointer ||
       read<std::uint64_t>(saved.original_sp+32)!=b.native_list_caller)
        throw std::runtime_error("Native System texture continuation owner changed");
    write(sp+chrome_load_home,0u);
    std::memcpy(c.r,saved.registers,sizeof c.r);
    std::memcpy(c.f,saved.f,sizeof c.f);
    c.hi=saved.hi;c.lo=saved.lo;c.sa=saved.sa;c.facc=saved.facc;c.fcr31=saved.fcr31;
    // Do not restore budget, PC, or timing/coprocessor state: the real source
    // loader and scheduler have run. A failed parse must not retry forever.
    if(missing(saved.index))
        throw std::runtime_error("Native System named texture did not load: index="+std::to_string(saved.index));
}
}

int draw_native_list(Cpu &c,const PageBinding &b) {return draw_native_list_impl(c,b,nullptr);}

bool prepare_native_list_texture(Cpu &c,const PageBinding &b) {
    const auto missing=chrome_cold_descriptor.load(std::memory_order_acquire);
    if(!missing)return false; // controlled renderer fixtures have no resource ingress
    restore_chrome_load(c,b,missing);
    ChromeLoadRequest request;
    if(draw_native_list_impl(c,b,&request)!=2 || !request.descriptor)return false;
    // The pinned named-loader ABI consumes a descriptor with its registered
    // path at +40, before the parser commits +82. Never invent missing pixels.
    if(!span(request.descriptor,320))
        throw std::runtime_error("Invalid native System texture descriptor");
    const auto name=ram_c_string(request.descriptor+40,40);
    if(name.empty() || name.size()>=40)
        throw std::runtime_error("Native System texture has no registered source: index="+std::to_string(request.index));
    const auto sp=c.r[29].w[0];
    if(sp<chrome_load_bytes || sp-chrome_load_bytes<b.stack_floor ||
       !span(sp-chrome_load_bytes,chrome_load_bytes))
        throw std::runtime_error("Native System texture loader stack exhausted");
    ChromeLoadFrame saved{};
    saved.marker=chrome_load_magic;saved.index=request.index;saved.descriptor=request.descriptor;saved.original_sp=sp;
    std::memcpy(saved.registers,c.r,sizeof c.r);
    std::memcpy(saved.f,c.f,sizeof c.f);
    saved.hi=c.hi;saved.lo=c.lo;saved.sa=c.sa;saved.facc=c.facc;saved.fcr31=c.fcr31;
    const auto next_sp=sp-chrome_load_bytes;
    write(next_sp+chrome_load_home,saved);
    pointer_pending_draw=false;
    c.r[29].sd[0]=next_sp;c.r[4].sd[0]=request.descriptor;
    // The AOT call_true owns the return address and any scheduler unwind.
    return true;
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
    if(!p.root && !::at1::pc_settings::same_control_scope(v,state.view))return false;
    return p.generation && state.view.available && state.epoch==p.epoch &&
        state.view.widescreen==p.wide && header(p.owner,pointer_binding)==p.header &&
        read<std::uint32_t>(p.header+12)==(p.root?1u:2u) &&
        read<std::uint32_t>(p.owner)==p.header+(p.root?root_offset:child_offset) &&
        read<std::uint32_t>(p.header+(p.root?root_offset:child_offset))==
            p.header+(p.root?root_offset:child_offset);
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
    if(p.root && p.exit_warning!=read<std::uint32_t>(p.header+exit_armed_offset)) return false;
    if(p.root && !p.page->root_skin.elements.empty())
        for(unsigned i=0;i<p.page->settings.size();++i)
            if(read<std::int8_t>(pointer_binding.settings+i)!=p.page->settings[i])return false;
    const auto &layout=p.page->model.controls;
    if(!p.root && layout!=::at1::pc_settings::layout(state.view))return false;
    if (!p.root && !moved && p.arrow_row<rows &&
        (selected!=p.arrow_row || !child_adjustable(state.view,layout,selected,false)))return false;

    return true;
}
std::optional<PointerInput> pointer_take() {
    auto &bridge=desktop_input::pointer_bridge();const auto env=bridge.environment();
    const auto frame=ps2::frame_count();const auto &p=pointer_shown;
    if (!pointer_surface) return {};
    const auto displayed=bridge.displayed_source();
    const bool shown=pointer_shown_through ? p.frame<=displayed && displayed<=pointer_shown_through
                                         : frame>=p.frame && frame-p.frame<=2;
    if (frame!=ps2::frames_run() || !pointer_matches(p,true) || !env.focused ||
        env.widescreen!=p.wide || env.viewport_revision!=p.viewport || !shown) {
        pointer_revoke();bridge.clear();return {}; // never replay a refused click later
    }
    desktop_input::PointerCommand cmd;
    const auto &v=p.page->model.view;
    const auto &layout=p.page->model.controls;
    const bool same_selection=read<std::uint16_t>(p.owner+pointer_binding.selected_offset)==p.page->model.selected;
    while(bridge.take(frame,pointer_surface,cmd)) {
        if(cmd.action==desktop_input::PointerAction::position) {
            if(!p.root || !cmd.gesture || cmd.target<4 || cmd.target>5)continue;
            const auto &target=p.original[18+cmd.target-4];if(!target.shown)continue;
            const auto &r=target.bounds64;
            const auto x=std::int64_t(cmd.x)*640*64-std::int64_t(r[0])*65536;
            const auto extent=std::int64_t(r[2]-r[0])*65536;
            if(extent<=0)continue;
            const int level=int(std::clamp((x*100+extent/2)/extent,std::int64_t(0),std::int64_t(100)));
            pointer_revoke();
            return PointerInput{cmd.target-1,1,level};
        }
        if(cmd.action==desktop_input::PointerAction::cancel) {
            if(p.root)continue;
            pointer_revoke();bridge.clear();
            return PointerInput{.cancel=true};
        }
        // Compare fixed-point intervals directly in the normalized viewport.
        const auto within=[&](const std::array<int,4> &r) {
            return ::at1::ui_coordinates::source::normalized_hit(cmd.x,cmd.y,r,pointer_units);
        };
        const bool focus_only=cmd.action==desktop_input::PointerAction::hover;
        if(focus_only && v.key_capture)continue;
        const auto select=[&](unsigned target,int direction) {
            if(focus_only)pointer_hover_selection=target;
            else {pointer_revoke();bridge.clear();}
            return PointerInput{target,focus_only?0:direction,-1,focus_only};
        };
        // Arrows belong to the displayed focus. A queued press may predate
        // those arrows, or a later draw may still be waiting for presentation.
        const bool current_arrows=same_selection && cmd.presented_frame>=p.focus_frame;
        if((cmd.action==desktop_input::PointerAction::activate || focus_only) && current_arrows && p.arrow_row<rows)
            for(unsigned i=0;i<p.arrows.size();++i)
                if(within(p.arrows[i]))return select(p.arrow_row,i?1:-1);
        for(unsigned i=0;i<(p.root?1u+p.page->model.exit_available:layout.count);++i) if(within(p.bounds[i])) {
            const bool adjustment=cmd.action==desktop_input::PointerAction::increment || cmd.action==desktop_input::PointerAction::decrement;
            if(adjustment && (p.root || !child_adjustable(v,layout,i,false)))continue;
            return select(p.root?first_pc_row+i:i,cmd.action==desktop_input::PointerAction::decrement?-1:1);
        }
        if(p.root)for(unsigned i=0;i<p.original.size();++i)if(p.original[i].shown) {
            if (!focus_only && i>=18 && i<20)continue; // meter presses use the displayed drag range
            if(!current_arrows && i>=6 && i<18)continue;
            const auto &r=p.original[i].bounds64;
            if(::at1::ui_coordinates::source::normalized_hit(cmd.x,cmd.y,r,64)) {
                const unsigned source_row=i<6?i:i<18?(i-6)/2:i<20?3+(i-18):value_panel_rows[i-20];
                const int direction=cmd.action==desktop_input::PointerAction::decrement?-1:
                    cmd.action==desktop_input::PointerAction::increment?1:i>=6 && i<18?(i%2?1:-1):0;
                return select(source_row,direction);
            }
        }
    }
    return {};
}
}
const PointerSnapshot *pointer_collect(std::uint64_t frame,std::uint64_t viewport,bool viewport_matches) {
    const bool valid=pointer_pending_draw && pointer_draw.frame==frame &&
        pointer_draw.viewport==viewport && pointer_matches(pointer_draw);
    pointer_pending_draw=false;
    if(!valid || !viewport_matches)pointer_run={};
    else if(pointer_run.last+1!=frame || pointer_run.generation!=pointer_draw.generation)
        pointer_run={frame,frame,pointer_draw.generation};
    else {
        // Present publishes the new visible source before its ACK reaches EE.
        // Same-generation hover can still move arrows. A new focus needs its
        // own receipt, as do arrows masked by recovery of an older image.
        if(pointer_surface && pointer_shown_through==pointer_run.last &&
           pointer_shown.generation==pointer_draw.generation &&
           pointer_shown.frame>=pointer_run.first && pointer_shown.frame>=pointer_draw.focus_frame &&
           pointer_shown.page->model.selected==pointer_draw.page->model.selected &&
           pointer_shown.original==pointer_draw.original && pointer_shown.arrows==pointer_draw.arrows &&
           pointer_shown.arrow_row==pointer_draw.arrow_row &&
           desktop_input::pointer_bridge().extend_settings_source(pointer_surface,pointer_shown.frame,
               frame,pointer_draw.viewport,pointer_draw.wide))
            pointer_shown_through=frame;
        pointer_run.last=frame;
    }
    return valid?&pointer_draw:nullptr;
}
std::uint64_t recover_pointer_source(std::uint64_t frame,std::uint64_t displayed,std::uint64_t viewport,PointerSnapshot &out) {
    if (!pointer_run.first || frame<pointer_run.first || frame>pointer_run.last ||
        displayed<pointer_run.first || displayed>pointer_run.last ||
        pointer_draw.generation!=pointer_run.generation || viewport!=pointer_draw.viewport ||
        !pointer_matches(pointer_draw,true)) return 0;
    out=pointer_draw;
    // The selected row's arrow pair is usable after its own picture is shown.
    if (frame<out.focus_frame || displayed<out.focus_frame) {
        std::fill(out.original.begin()+6,out.original.begin()+18,RootTarget{});
        out.arrows={};
        out.arrow_row=::at1::pc_settings::row_count;
    }
    out.frame=displayed;
    return pointer_run.last;
}
namespace {
void admit_navigation(const PointerSnapshot &p) {
    navigation_owner={p.page,p.viewport};
    navigation_renew(p.owner,p.header,pointer_binding,true);
}
}
bool navigation_present(const PointerSnapshot &p) {
    if(!pointer_matches(p))return false;
    admit_navigation(p);
    return true;
}
bool pointer_present(const PointerSnapshot &p,std::uint64_t surface,std::uint64_t equivalent_through) {
    if(!surface || !pointer_matches(p,equivalent_through!=0))return false;
    if (!equivalent_through) pointer_hover_selection.reset();
    pointer_shown=p;pointer_surface=surface;pointer_shown_through=equivalent_through;
    if(p.exit_warning && p.viewport==exit_warning.viewport) {
        const auto env=desktop_input::pointer_bridge().source_environment();
        if(env.published && env.focused && env.viewport_revision==p.viewport)
            exit_warning.shown=p.exit_warning;
    }
    admit_navigation(p);
    return true;
}
void pointer_revoke(){pointer_shown_through=0;pointer_hover_selection.reset();pointer_shown={};pointer_surface=0;}
void navigation_revoke(){navigation_reset();}
void reset_pointer_timeline(){desktop_input::keyboard_navigation().revoke_context();pointer_reset();}

}
