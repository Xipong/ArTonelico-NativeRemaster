#include "../../native/at1_text_renderer.hpp"
// Actual native PC-page producer, with controlled admitted RAM/font/sink.
// No generated AOT, GDI, game or GPU is exercised by this component fixture.
#include "../../native/at1_system_menu.cpp"
#include "at1_pc_caption_font.hpp"
#include <fstream>
#include <iostream>

#include "at1_input_prompts.hpp"
namespace ps2::at1_input_prompts { void accepted_input(Device) {} }
namespace ps2 {
std::uint64_t frame_count(){return 10;}
std::uint64_t frames_run(){return 10;}
std::uint8_t g_ram[kRamSize] = {}, g_spr[kScratchpadSize] = {};
bool g_watch_on = false;
std::uint32_t g_watch_base = 0, g_watch_end = 0;
void watch_hit(std::uint32_t, std::uint32_t, const char *) { throw std::runtime_error("unexpected watch"); }
void slow_st8(std::uint32_t, std::uint8_t) { throw std::runtime_error("unexpected slow store"); }
void slow_st16(std::uint32_t, std::uint16_t) { throw std::runtime_error("unexpected slow store"); }
void slow_st32(std::uint32_t, std::uint32_t) { throw std::runtime_error("unexpected slow store"); }
void slow_st64(std::uint32_t, std::uint64_t) { throw std::runtime_error("unexpected slow store"); }
}
namespace {
unsigned checks = 0, submissions = 0;
bool accept = true;
at1::native_ui::Canvas captured;
void check(bool ok) { ++checks; if (!ok) throw std::runtime_error("PC density check " + std::to_string(checks)); }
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
bool submit(const at1::native_ui::Canvas &canvas) {
    ++submissions; captured = canvas; return accept;
}
struct DenseGlyph {
    std::int32_t x, y, advance;
    std::uint32_t width, height;
    std::span<const std::uint8_t> alpha;
};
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
    unsigned offset = 32; // compiler's pinned SHA-256
    const auto word = [&] {
        check(offset + 4 <= data.size());
        std::uint32_t value{};
        for (unsigned i = 0; i < 4; ++i) value |= unsigned(data[offset++]) << (8 * i);
        return value;
    };
    check(word() == 4 && word() == 1 && word() == 19);
    word(); word();
    check(word() == 161);
    for (unsigned i = 0; i < 161; ++i) {
        const auto scalar = word();
        DenseGlyph dense{std::int32_t(word()), std::int32_t(word()), std::int32_t(word()), word(), word(), {}};
        const auto size = word();
        check(size <= data.size() - offset);
        dense.alpha = std::span(data).subspan(offset, size);
        offset += size;
        at1::native_ui::Glyph glyph;
        check(at1::pc_caption_font::convert(dense, glyph));
        check(glyph.high && glyph.advance > 0 && glyph.advance <= 24);
        const auto has_ink = [](const auto &tile) {
            return std::any_of(tile.begin(), tile.end(), [](auto alpha) { return alpha != 0; });
        };
        check(has_ink(glyph.alpha4) == (scalar != U' ') && has_ink(*glyph.high) == (scalar != U' '));
        check(pc_face.emplace(scalar, std::move(glyph)).second);
    }
    check(offset == data.size());
}
}
int main(int argc, char **argv) {
  try {
    namespace page = ps2::at1_system_menu;
    namespace ui = at1::native_ui;
    constexpr unsigned owner = 0x10000, sp = 0x20000, context = 0x21000;
    page::PageBinding b{};
    b.owner_bytes = 1600; b.wrapper_return_offset = 24; b.wrapper_caller = 0x1230;
    b.global_pointer = 0x30000; b.native_list_caller = 0x4560;
    b.fade = 0x31000;
    b.pc_origin_x = 179;
    const unsigned h = owner + b.owner_bytes, list = h + page::child_text_offset;
    page::write(h, page::magic); page::write(h + 4, owner);
    page::write(h + 8, h + page::extra_bytes); page::write(h + 12, 2u);
    page::write(h + 16, page::view().epoch);
    page::write<std::uint64_t>(h + 40, b.wrapper_caller); // actual header retains the wrapper owner
    page::write<std::uint64_t>(owner + b.wrapper_return_offset, b.wrapper_caller);
    page::write(owner, h+page::child_offset); page::write<std::uint64_t>(sp + 32, b.native_list_caller);
    page::write(context, ps2::kScratchpadBase); page::write(context + 4, ps2::kScratchpadBase + 0x2000);
    page::write<std::uint8_t>(b.fade, 128);
    page::HostView host;host.available=true;host.width=1920;host.height=1080;
    const auto model=at1::pc_settings::build(host,0);
    std::array<std::string,9> lines;lines[0]="PC SETTINGS";
    std::copy(model.rows.begin(),model.rows.end(),lines.begin()+1);
    for (unsigned i = 0; i < 9; ++i) {
        page::text_widget(list + i * 48, h, i, b);
        page::string(h, i, lines[i].c_str());
    }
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
    host.widescreen=true;page::host_publish(host);
    page::create_child(h,b);page::decorate_child_chrome(h,b,host,0,false);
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
    check(ui::target_x(captured)==179 && ui::target_width(captured)==432);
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
    // Relayout the rows by four source units, without an inverse display
    // transform or source-glyph compression. The sprite owners use these
    // same source anchors and are projected together with the text.
    // The 14px tile is centered in the original 26px plate: 27 + 6.
    check(extremes(wide,4)[0]==232*96 && extremes(wide,33)==std::array{232*96,534*96});
    check(extremes(wide,62)==std::array{236*96,538*96});
    submissions=0;
    c=before_wide;host.widescreen=false;page::host_publish(host);
    page::decorate_child_chrome(h,b,host,0,false);
    check(page::draw_native_list(c, b) == 2 && submissions == 1);
    check(ui::valid(captured) && captured.x == 179 && captured.y == 56);
    check(captured.width == 432 && captured.height == 268 && captured.raster_scale == 2);
    check(captured.glyph_mode && captured.rgba.empty() && !captured.glyphs.empty());
    check(extremes(captured,4)[0]==96*245 && extremes(captured,33)==std::array{96*245,96*547});
    check(extremes(captured,62)==std::array{96*251,96*553});
    check(wide.glyphs.size()==captured.glyphs.size());
    for (unsigned i=0;i<wide.glyphs.size();++i) {
        check(wide.glyphs[i].size==captured.glyphs[i].size && wide.glyphs[i].y==captured.glyphs[i].y);
        check(wide.glyphs[i].glyph.alpha4==captured.glyphs[i].glyph.alpha4);
    }
    std::vector<unsigned> atlas_words;
    if (!ui::make_glyph_stream(captured,atlas_words)) throw std::runtime_error("atlas producer");
    const auto glyph_count = captured.glyphs.size();
    const auto original_quads = captured.glyphs;
    auto rasterize_capture = [&] {
        auto q = captured.glyphs; auto opacity = captured.glyph_opacity;
        captured.glyph_mode=false; captured.glyphs.clear(); captured.rgba.resize(864*536);
        if (!at1::text_renderer::paint(q,opacity,captured)) throw std::runtime_error("glyph oracle");
    };
    rasterize_capture();
    check(std::any_of(captured.rgba.begin(), captured.rgba.end(), [](auto p) { return p >> 24; }));
    // No font enlargement, shifted origin or changed line spacing: every pixel
    // stays in the original logical text rows and their 14px glyph box.
    bool original_bounds = true;
    for (unsigned y = 0; y < captured.height * 2; ++y) {
        bool row = false;
        for (unsigned i = 0; i < 8; ++i) { unsigned start = i ? 29 + (i-1)*29 : 0; row |= y >= start * 2 && y < (start + 14) * 2; }
        for (unsigned x = 0; x < captured.width * 2; ++x)
            if (captured.rgba[y * captured.width * 2 + x] >> 24) original_bounds &= row && x >= 24;
    }
    check(original_bounds);
    std::vector<ui::Quad> q; check(at1::text_renderer::line(U"A", 12, 6, raster, q));
    ui::Canvas old{179, 52, 432, 268, std::vector<std::uint32_t>(432 * 268)};
    check(at1::text_renderer::paint(q, 128, old));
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
    check(captured.x==179 && captured.y==56 && captured.width==432 && captured.height==268);
    check(captured.glyphs.size()==original_quads.size());
    for(unsigned i=0;i<captured.glyphs.size();++i)
        check(captured.glyphs[i].x==original_quads[i].x && captured.glyphs[i].y==original_quads[i].y &&
              captured.glyphs[i].fraction24==original_quads[i].fraction24 &&
              captured.glyphs[i].glyph.advance==original_quads[i].glyph.advance);
    // The real page producer preserves 13/24-em advances through both column
    // alignment and pointer publication. There is no whole-pixel pen rounding.
    high_font=false;advance=13;
    check(page::draw_native_list(c,b)==2 && ui::valid(captured));
    check(std::any_of(captured.glyphs.begin(),captured.glyphs.end(),[](const auto &q){return q.fraction24!=0;}));
    for(unsigned row=0;row<7;++row) {
        const int y=33+int(row)*29;
        const auto x=extremes(captured,y);
        check(page::pointer_draw.bounds[row]==std::array{x[0],96*(52+y),x[1],96*(52+y+14)});
    }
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
        std::vector<page::HostView> views;
        host.width = 3840;
        host.height = 2160;
        host.fullscreen = true;
        host.fps = 240;
        host.language_managed = host.russian_available = host.language_pending = host.next_russian = true;
        views.push_back(host);
        host.advanced = true;
        host.interpolation_hz = 240;
        host.render_percent = 200;
        host.cursor = 200;
        views.push_back(host);
        host.audio = true;
        host.aspect_pending = host.next_widescreen = true;
        views.push_back(host);
        host.advanced = false;
        host.audio_output_default = false;
        std::snprintf(host.audio_output_name.data(), host.audio_output_name.size(), "USB Wide Surround Headphones");
        views.push_back(host);
        host.audio_levels = true;
        host.audio_buffer = 2048;
        host.soundtrack_available = host.soundtrack_pending = true;
        views.push_back(host);
        host.audio_levels = host.audio = false;
        host.packs = host.walls_available = host.packs_available = host.walls_pending = true;
        views.push_back(host);
        host.packs = false;
        host.controls = true;
        host.controls_page = 3;
        const char *bindings[] = {"Cross: Keypad Enter", "Circle: Left Ctrl", "Square: Backspace",
                                  "Triangle: Keyboard Illumination Toggle"};
        for (unsigned i = 0; i < host.key_rows.size(); ++i)
            std::snprintf(host.key_rows[i].data(), host.key_rows[i].size(), "%s", bindings[i]);
        views.push_back(host);
        for (bool editable : {false, true}) {
            if (editable) page::host_set_pc_settings_text(*catalog, nullptr);
            for (auto settings : views) for (bool is_wide : {false, true}) for (unsigned selected = 0; selected < 7; ++selected) {
                settings.widescreen = is_wide;
                page::host_publish(settings);
                page::decorate_child_chrome(h, b, settings, selected, false);
                const auto model = at1::pc_settings::build(settings, selected);
                page::string(h, 0, "PC SETTINGS");
                for (unsigned row = 0; row < 7; ++row) page::string(h, row + 1, model.rows[row].c_str());
                page::string(h, 8, model.note.c_str());
                if (page::draw_native_list(c, b) != 2 || !ui::valid(captured) || !ui::high_glyphs(captured)) {
                    std::cerr << "Days One PC page " << pc_pages << ", selected " << selected
                              << ", wide " << is_wide << ", editable " << editable
                              << ", note " << model.note << '\n';
                    for (const auto &row : model.rows) std::cerr << row << '\n';
                    check(false);
                }
                check(std::all_of(captured.glyphs.begin(), captured.glyphs.end(), [](const auto &quad) { return quad.size == 14; }));
                ++pc_pages;
            }
        }
    }
    std::cout << "{\"checks\":" << checks << ",\"atlas_bytes\":" << atlas_words.size()*4 << ",\"glyph_count\":" << glyph_count << ",\"logical_width\":432,\"logical_height\":268,\"density\":2,\"real_pc_pages\":" << pc_pages << ",\"game_launched\":false}\n";
  } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}

