#include "../native_ink_reference.hpp"
#include "../fixtures/system_value_font_boundary.hpp"
// Actual native PC-page producer, with controlled admitted RAM/font/sink.
// No generated AOT, GDI, game or GPU is exercised by this component fixture.
#define STB_TRUETYPE_IMPLEMENTATION
#include "../../native/at1_system_menu.cpp"
#include "at1_caption_outline.hpp"
#include "at1_pc_caption_font.hpp"
#include <fstream>
#include <iostream>
#include <source_location>

#include "at1_input_prompts.hpp"
namespace ps2::at1_input_prompts { void accepted_input(Device) {} }
#include "../fixtures/ee_ram_only.hpp"
namespace ps2 {
std::uint64_t frame_count(){return 10;}
std::uint64_t frames_run(){return 10;}
}
namespace {
unsigned checks = 0, submissions = 0;
bool accept = true;
at1::native_ui::Canvas captured;
void check(bool ok, std::source_location loc=std::source_location::current()) { ++checks; if (!ok) throw std::runtime_error("PC density check " + std::to_string(checks)+" line "+std::to_string(loc.line())); }
bool high_font=false;
int advance=12;
bool raster(char32_t scalar, at1::native_ui::Glyph &glyph) {
    glyph.advance = advance;
    if(high_font) {
        auto tile=std::make_shared<at1::native_ui::HighGlyph>();
        if(scalar!=U' ') for(unsigned y=0;y<96;++y) (*tile)[y*48+4]=(*tile)[y*48+5]=0xff;
        glyph.high=tile;
    }
    // Column 2 exists in the actual 24px glyph ABI but is skipped by the
    // old floor(x*24/14) sampling. A 28px target must retain it.
    if (scalar != U' ') for (unsigned y = 0; y < 24; ++y) glyph.alpha4[y * 12 + 1] = 15;
    return true;
}
bool submit(at1::native_ui::Canvas canvas) {
    ++submissions; captured = canvas; return accept;
}
std::map<char32_t, at1::native_ui::Glyph> pc_face;
bool real_raster(char32_t scalar, at1::native_ui::Glyph &out) {
    const auto found = pc_face.find(scalar);
    if (found == pc_face.end()) return false;
    out = found->second;
    return true;
}
void load_pc_face(const char *path) {
    std::ifstream input(path, std::ios::binary);
    const std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(input)), {});
    const at1::caption_outline::Font font(data);
    for (unsigned i = 0; i < at1::caption_outline::glyph_count; ++i) {
        const auto scalar = at1::caption_outline::scalar(i);
        const auto dense = font.rasterize(scalar, at1::pc_caption_font::source_em);
        at1::native_ui::Glyph glyph;
        check(at1::pc_caption_font::convert(dense, glyph));
        check(glyph.high && glyph.advance > 0 && glyph.advance <= 24);
        const auto has_ink = [](const auto &tile) {
            return std::any_of(tile.begin(), tile.end(), [](auto alpha) { return alpha != 0; });
        };
        check(has_ink(glyph.alpha4) == (scalar != U' ') && has_ink(*glyph.high) == (scalar != U' '));
        check(pc_face.emplace(scalar, std::move(glyph)).second);
    }
}
}
int main(int argc, char **argv) {
  try {
    namespace page = ps2::at1_system_menu;
    namespace ui = at1::native_ui;
    // A failed value cannot leave its name in the page before retry.
    {
        std::vector<ui::Quad> rows;
        check(page::draw_pc_row(U"  A",0,200,12,raster,rows) && rows.size()==1);
        const auto first=ui::origin24(rows[0]);
        const auto missing=+[](char32_t c,ui::Glyph &out) {
            if(c==U'!')throw std::bad_alloc();
            return c!=U'?' && raster(c,out);
        };
        check(!page::draw_pc_row(U"  B: C?",0,200,27,missing,rows));
        check(!page::draw_pc_row(U"  B: C",0,4,27,missing,rows));
        try {
            page::draw_pc_row(U"  B: C!",0,200,27,missing,rows);
            check(false);
        } catch(const std::bad_alloc &) {}
        check(rows.size()==1 && ui::origin24(rows[0])==first);
        check(page::draw_pc_row(U"  B: C",0,200,27,raster,rows) && rows.size()==3);
        check(rows[1].y==27 && rows[2].y==27 && ui::origin24(rows[1])<ui::origin24(rows[2]));
    }
    constexpr unsigned owner = 0x10000, sp = 0x20000, context = 0x21000;
    page::PageBinding b{};
    b.owner_bytes = 1600; b.wrapper_return_offset = 24; b.wrapper_caller = 0x1230;
    b.global_pointer = 0x30000; b.native_list_caller = 0x4560;
    b.fade = 0x31000; b.selected_offset=20;b.rows_offset=22;
    b.pc_origin_x = 179;
    const unsigned h = owner + b.owner_bytes, list = h + page::child_offset;
    page::write(h, page::magic); page::write(h + 4, owner);
    page::write(h + 8, h + page::extra_bytes); page::write(h + 12, 2u);
    page::write(h + 16, page::view().epoch);
    page::write<std::uint64_t>(h + 40, b.wrapper_caller); // actual header retains the wrapper owner
    page::write<std::uint64_t>(owner + b.wrapper_return_offset, b.wrapper_caller);
    page::write(owner, h+page::child_offset); page::write<std::uint64_t>(sp + 32, b.native_list_caller);
    page::write(context, ps2::kScratchpadBase); page::write(context + 4, ps2::kScratchpadBase + 0x2000);
    page::write<std::uint8_t>(b.fade, 128);
    page::HostView host;host.available=true;host.width=1920;host.height=1080;host.section=ps2::at1_system_menu::Section::display;
    ps2::Cpu c{}; c.budget = 1000;
    c.r[16].d[0] = list; c.r[19].d[0] = context; c.r[29].d[0] = sp; c.r[28].d[0] = b.global_pointer;
    c.r[18].sd[0] = (1728 + 179) * 16; c.r[17].sd[0] = (1824 + 52) * 16;
    // A complete authenticated family overrides the platform font as one
    // provider, including a negative result (never mix per-glyph fallbacks).
    ui::pc_caption_rasterizer.store(raster);
    ui::Glyph preferred;
    check(page::rasterize_pc_glyph(U'Я',preferred) && preferred.advance==12);
    ui::pc_caption_rasterizer.store(nullptr);
    ui::install(submit, raster);
    page::chrome_submitter=+[](ps2::Cpu &,std::span<const at1::pc_settings::ChromeSprite>){};
    const auto decorate=[&](unsigned selected=0) {
        page::write<std::uint16_t>(owner+b.selected_offset,selected);
        ps2::Cpu preparation{};preparation.r[17].d[0]=owner;preparation.r[29].d[0]=owner-32;
        preparation.r[31].d[0]=b.prepare_continuation;preparation.r[28].d[0]=b.global_pointer;
        page::decorate_page(preparation,b);
    };
    host.widescreen=true;page::host_publish(host);
    page::native_slot(h+page::child_offset);decorate();
    const auto before_wide=c;
    const std::vector<std::uint8_t> widgets(ps2::g_ram+list,ps2::g_ram+list+10*48);
    check(page::draw_native_list(c,b)==2 && submissions==1);
    check(!std::memcmp(&c,&before_wide,sizeof c));
    check(std::equal(widgets.begin(),widgets.end(),ps2::g_ram+list));
    accept=false;
    bool refused=false;
    try{(void)page::draw_native_list(c,b);}catch(const std::runtime_error &){refused=true;}
    check(refused && submissions==2 && !std::memcmp(&c,&before_wide,sizeof c));
    accept=true;
    check(page::draw_native_list(c,b)==2 && submissions==3);
    check(captured.x==179 && captured.width==432);
    const auto wide=captured;
    const auto extremes=[](const ui::Canvas &canvas,int y) {
        // Compare submitted source glyph quads in exact 1/96 logical pixels.
        // Native scene projection occurs after these canonical writes.
        std::array<int,2> result{96*640,0};
        for(const auto &q:canvas.glyphs)if(canvas.y+q.y==52+y) {
            result[0]=std::min(result[0],int(4*(canvas.x*24+ui::origin24(q))));
            const auto ink_right=ui::origin24(q)+3*14;
            if (std::any_of(q.glyph.alpha4.begin(),q.glyph.alpha4.end(),[](auto a){return a!=0;}))
                result[1]=std::max(result[1],int(4*(canvas.x*24+ink_right)));
        }
        return result;
    };
    // Source anchors are shared with the System artwork; projection
    // changes at presentation. The 14px tile is centered at 25 + 8.
    check(extremes(wide,4)[0]==287*96 && extremes(wide,33)==std::array{287*96,529*96});
    check(extremes(wide,71)==std::array{294*96,536*96});
    submissions=0;
    c=before_wide;host.widescreen=false;page::host_publish(host);
    decorate();
    check(page::draw_native_list(c, b) == 2 && submissions == 1);
    check(ui::valid(captured) && captured.x == 179 && captured.y == 56);
    check(captured.width == 432 && captured.height == 342 && captured.raster_scale == 2);
    check(captured.glyph_mode && captured.rgba.empty() && !captured.glyphs.empty());
    check(extremes(captured,4)[0]==96*287 && extremes(captured,33)==std::array{96*287,96*529});
    check(extremes(captured,71)==std::array{96*294,96*536});
    check(wide.glyphs.size()==captured.glyphs.size());
    for (unsigned i=0;i<wide.glyphs.size();++i) {
        check(wide.glyphs[i].size==captured.glyphs[i].size && wide.glyphs[i].y==captured.glyphs[i].y);
        check(wide.glyphs[i].glyph.alpha4==captured.glyphs[i].glyph.alpha4);
    }
    std::vector<unsigned> atlas_words;
    bool direct_high{};
    if (!ui::make_glyph_stream(captured,atlas_words,direct_high)) throw std::runtime_error("atlas producer");
    const auto glyph_count = captured.glyphs.size();
    const auto original_quads = captured.glyphs;
    auto rasterize_capture = [&] {
        auto q = captured.glyphs; auto opacity = captured.glyph_opacity;
        captured.glyph_mode=false; captured.glyphs.clear(); captured.rgba.resize(captured.width*captured.height*4);
        if (!ink_reference::paint(q,opacity,captured)) throw std::runtime_error("glyph oracle");
    };
    rasterize_capture();
    check(std::any_of(captured.rgba.begin(), captured.rgba.end(), [](auto p) { return p >> 24; }));
    // Every painted pixel remains in the staggered logical text rows and
    // their 14px glyph box even as the scale and font density change.
    bool original_bounds = true;
    for (unsigned y = 0; y < captured.height * 2; ++y) {
        bool row = false;
        for (unsigned i = 0; i < 9; ++i) { unsigned start = i==8 ? page::help_y+page::help_caption_inset_y-page::child_canvas_y : i ? 29 + (i-1)*38 : 0; row |= y >= start * 2 && y < (start + 14) * 2; }
        for (unsigned x = 0; x < captured.width * 2; ++x)
            if (captured.rgba[y * captured.width * 2 + x] >> 24) original_bounds &= row && x >= 24;
    }
    check(original_bounds);
    std::vector<ui::Quad> q; check(at1::text_renderer::line(U"A", 12, 6, raster, q));
    ui::Canvas old{179, 52, 432, 268, std::vector<std::uint32_t>(432 * 268)};
    check(ink_reference::paint(q, 128, old));
    check(std::none_of(old.rgba.begin(), old.rgba.end(), [](auto p) { return p >> 24; }));
    accept = false; c.r[4].d[0] = 0xbad;
    refused=false;const auto before_refusal=c;
    try{(void)page::draw_native_list(c,b);}catch(const std::runtime_error &){refused=true;}
    check(refused && !std::memcmp(&c,&before_refusal,sizeof c));
    page::write<std::uint8_t>(b.fade, 0); accept = true;
    check(page::draw_native_list(c, b) == 2);
    rasterize_capture();
    check(std::none_of(captured.rgba.begin(), captured.rgba.end(), [](auto p) { return p >> 24; }));
    high_font=true;page::write<std::uint8_t>(b.fade,128);
    check(page::draw_native_list(c,b)==2);
    check(captured.raster_scale==4 && ui::high_glyphs(captured) && ui::valid(captured));
    check(captured.x==179 && captured.y==56 && captured.width==432 && captured.height==342);
    check(captured.glyphs.size()==original_quads.size());
    for(unsigned i=0;i<captured.glyphs.size();++i)
        check(captured.glyphs[i].x==original_quads[i].x && captured.glyphs[i].y==original_quads[i].y &&
              captured.glyphs[i].fraction24==original_quads[i].fraction24 &&
              captured.glyphs[i].glyph.advance==original_quads[i].glyph.advance);
    // The real page producer preserves 13/24-em advances through both column
    // alignment and pointer publication. There is no whole-pixel pen rounding.
    high_font=false;advance=13;
    // Fully opaque text does not imply the plates have finished animating.
    // First keep retail scale at zero and confirm no row can be clicked.
    check(page::draw_native_list(c,b)==2 && ui::valid(captured));
    for (const auto &box : page::pointer_draw.bounds)
        check(box==std::array<int,4>{});
    // Set both retail GS scale inputs to 1.0 before testing settled geometry.
    page::write(0x56e288,0x3f800000u);page::write(0x56e28c,0x3f800000u);
    check(page::draw_native_list(c,b)==2 && ui::valid(captured));
    check(std::any_of(captured.glyphs.begin(),captured.glyphs.end(),[](const auto &q){return q.fraction24!=0;}));
    const auto row_count=at1::pc_settings::layout(host).count;
    for(unsigned row=0;row<row_count;++row) {
        const int x=179+98+44*int(row)/6,y=52+25+38*int(row);
        check(page::pointer_draw.bounds[row]==std::array{96*x,96*y,96*(x+262),96*(y+30)});
    }
    for(unsigned row=row_count;row<7;++row)
        check(page::pointer_draw.bounds[row]==std::array<int,4>{});
    std::vector<ui::Quad> aligned;
    check(page::draw_pc_row(U"  AA: BBB",60,370,35,raster,aligned) && aligned.size()==5);
    check(ui::origin24(aligned[0])==60*24 && ui::origin24(aligned[1])==60*24+182);
    check(ui::origin24(aligned[2])==370*24-406 && ui::origin24(aligned.back())+42==370*24);
    aligned.clear();
    check(page::draw_pc_row(U"  ABC",60,370,35,raster,aligned) && aligned.size()==3);
    check(ui::origin24(aligned.front())==4957 && ui::origin24(aligned.back())+42==5363);
    // A full tile is not the width of its ink. These equal-size JP-style cell
    // advances leave room for two columns up to the measured final stroke.
    // The previous full-tile fit rejects the row and drops the entire page to
    // the legacy smaller widgets even though all strokes fit at 14px.
    advance=24;
    aligned.clear();
    check(page::draw_pc_row(U"  AAAAAAAAAA: BBBBBBBBBB",60,334,35,raster,aligned));
    check(aligned.size()==20 && ui::origin24(aligned.front())==60*24);
    check(ui::origin24(aligned.back())+3*14==334*24);
    check(std::all_of(aligned.begin(),aligned.end(),[](const auto &q){return q.size==14 && q.y==35;}));
    check(!page::draw_pc_row(U"  AAAAAAAAAA: BBBBBBBBBB",60,325,35,raster,aligned) && aligned.size()==20);
    aligned.clear();
    check(page::draw_pc_help(U"AAAA BBBB",16,60,114,raster,aligned));
    check(aligned.size()==9 && aligned.back().y==60); // visible end = 113.75px, not 126px
    aligned.clear();
    check(page::draw_pc_help(U"AAAA BBBB",16,60,113,raster,aligned));
    check(aligned.size()==8 && aligned.front().y==60 && aligned.back().y==74);
    check(ui::origin24(aligned.front())==ui::origin24(aligned[4]));
    unsigned pc_pages = 0;
    if (argc == 3) {
        load_pc_face(argv[1]);
        ui::pc_caption_rasterizer.store(real_raster);
        ui::install(submit, page::rasterize_pc_glyph);
        std::ifstream settings_file(argv[2], std::ios::binary);
        const std::string settings_text((std::istreambuf_iterator<char>(settings_file)), {});
        const auto catalog = at1::pc_settings_text::Catalog::parse(settings_text, at1::pc_settings::text_fields);
        check(catalog && !catalog->empty());
        // A campaign shares one line between settings and exit. Exercise
        // both full captions (including the confirmation) before fallback.
        for (bool editable : {false,true}) for (bool armed : {false,true}) {
            const auto root=at1::pc_settings::build(host,0,false,true,editable?&*catalog:nullptr,true,armed);
            for (unsigned index : {page::entry_index,page::exit_index}) {
                const auto style=page::text_style(index,b,true);
                const auto box=index==page::entry_index?page::campaign_entry_plate:page::exit_plate;
                std::vector<ui::Quad> ink;
                check(page::draw_pc_row(index==page::entry_index?root.entry:root.exit,style.x,
                      box.x+box.width-10,style.y,page::rasterize_pc_glyph,ink));
            }
        }
        std::vector<page::HostView> views;
        host.width = 3840;
        host.height = 2160;
        host.fullscreen = true;
        host.fps = 117;
        host.language_managed = host.russian_available = host.language_pending = host.next_russian = true;
        host.section=ps2::at1_system_menu::Section::main;
        views.push_back(host);
        host.section=ps2::at1_system_menu::Section::game;
        host.render_percent = 200;
        host.cursor = 200;
        views.push_back(host);
        host.section = ps2::at1_system_menu::Section::display;
        host.aspect_pending = host.next_widescreen = true;
        views.push_back(host);
        host.section = ps2::at1_system_menu::Section::audio;
        host.audio_output_default = false;
        constexpr std::u32string_view device=U"Наушники 🎧 USB Surround Audio";
        host.audio_output_label.index=2;host.audio_output_label.count=3;
        std::copy(device.begin(),device.end(),host.audio_output_label.name.begin());
        views.push_back(host);
        host.soundtrack_available = host.soundtrack_pending = true;
        views.push_back(host);
        host.section=ps2::at1_system_menu::Section::main;
        host.section = ps2::at1_system_menu::Section::packs;
        host.walls_available = host.packs_available = host.walls_pending = true;
        views.push_back(host);
        host.section=ps2::at1_system_menu::Section::main;
        host.section=ps2::at1_system_menu::Section::controls;
        host.controls_page = 3;
        const char *bindings[] = {"Keypad Enter", "Left Ctrl", "Backspace", "Keyboard Illumination Toggle"};
        for (unsigned i = 0; i < host.key_rows.size(); ++i) {
            host.key_rows[i].action=12+i;
            std::snprintf(host.key_rows[i].keys.data(),host.key_rows[i].keys.size(),"%s",bindings[i]);
        }
        views.push_back(host);
        // Read back the glyph identities from the actual Days One canvas,
        // including both 14-pixel help rows. Labels and values are separate
        // runs, so the model's ": " separator is never a rendered glyph.
        const auto row_text=[&](int y) {
            std::u32string text;
            for(const auto &q:captured.glyphs)if(q.y==y) {
                const auto glyph=std::find_if(pc_face.begin(),pc_face.end(),
                    [&](const auto &entry){return entry.second.high==q.glyph.high;});
                check(glyph!=pc_face.end());
                text+=glyph->first;
            }
            return text;
        };
        const char *defaults[]={"Left Ctrl, Right Ctrl, Backspace","Enter, Keypad Enter, Space, E, Middle Mouse"};
        for(unsigned i=0;i<2;++i)
            std::snprintf(host.key_rows[i].keys.data(),host.key_rows[i].keys.size(),"%s",defaults[i]);
        for(bool wide:{false,true})for(unsigned selected:{0u,1u,3u}) {
            host.widescreen=wide;
            page::host_publish(host);
            decorate(selected);
            check(page::draw_native_list(c,b)==2 && ui::valid(captured));
            check(row_text(29)==U"Прыжок/назадLeft Ctrl ...");
            check(row_text(67)==U"Действие/ОКEnter ...");
            const auto upper=row_text(306), lower=row_text(320);
            check(upper.size()<=30 && lower.size()<=30);
            const auto shown=lower.empty()?upper:upper+U" "+lower;
            check(shown==at1::pc_settings::ascii(selected==3?bindings[3]:defaults[selected]));
        }
        // After swapping Enter with Jump, the confirmation belongs to Jump,
        // not to the seven inputs now on the adjacent Confirm row.
        host.binding_status_row=0;
        host.note=at1::settings::StatusCode::binding_saved;
        for(const char *keys:{"KPENT, SPACE, E, M3, LCTRL, RCTRL, BKSP", "RCTRL, BKSP, ENTER, KPENT, SPACE, E, M3"}) {
            std::snprintf(host.key_rows[1].keys.data(),host.key_rows[1].keys.size(),"%s",keys);
            page::host_publish(host);decorate(1);
            check(page::draw_native_list(c,b)==2 && ui::valid(captured));
            check(row_text(67).starts_with(U"Действие/ОК") && row_text(67)!=U"Действие/ОК...");
            check(row_text(306)+U" "+row_text(320)==at1::pc_settings::ascii(keys));
        }
        for (bool editable : {false, true}) {
            if (editable) page::host_set_pc_settings_text(*catalog);
            for (auto settings : views) for (bool is_wide : {false, true}) for (unsigned selected = 0; selected < at1::pc_settings::layout(settings).count; ++selected) {
                settings.widescreen = is_wide;
                page::host_publish(settings);
                decorate(selected);
                if (page::draw_native_list(c, b) != 2 || !ui::valid(captured) || !ui::high_glyphs(captured)) {
                    std::cerr << "Days One PC page " << pc_pages << ", selected " << selected
                              << ", wide " << is_wide << ", editable " << editable
                              << '\n';
                    check(false);
                }
                check(std::all_of(captured.glyphs.begin(), captured.glyphs.end(), [](const auto &quad) { return quad.size == 14; }));
                ++pc_pages;
            }
        }
    }
    std::cout << "{\"checks\":" << checks << ",\"atlas_bytes\":" << atlas_words.size()*4 << ",\"glyph_count\":" << glyph_count << ",\"logical_width\":432,\"logical_height\":342,\"density\":2,\"real_pc_pages\":" << pc_pages << ",\"game_launched\":false}\n";
  } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}

