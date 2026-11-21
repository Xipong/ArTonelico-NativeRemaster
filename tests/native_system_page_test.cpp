// Real translated System/selector/list consumers; controlled scheduler and GS leaf.
#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include "ps2/fpu.hpp"
#include "at1_system_menu.hpp"
#include "settings.hpp"
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
#include <set>

#include "at1_input_prompts.hpp"
namespace ps2::at1_input_prompts { void accepted_input(Device) {} }
namespace ps2 {
std::uint64_t frame_count(){return 10;}
std::uint64_t frames_run(){return 10;}
std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on = false;
std::uint32_t g_watch_base{}, g_watch_end{};
void watch_hit(std::uint32_t, std::uint32_t, const char *) { throw std::runtime_error("watched access"); }
bool allow_preemption = false;
unsigned preemptions = 0;
bool preempt(Cpu &) {
    if (!allow_preemption) throw std::runtime_error("unexpected scheduling boundary");
    ++preemptions; return true;
}
void breakpoint(Cpu &, std::uint32_t) { throw std::runtime_error("breakpoint"); }
std::uint8_t slow_ld8(std::uint32_t) { throw std::runtime_error("MMIO ld8"); }
std::uint16_t slow_ld16(std::uint32_t) { throw std::runtime_error("MMIO ld16"); }
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("MMIO ld32"); }
std::uint64_t slow_ld64(std::uint32_t) { throw std::runtime_error("MMIO ld64"); }
void slow_ld128(std::uint32_t, Reg128 &) { throw std::runtime_error("MMIO ld128"); }
void slow_st8(std::uint32_t, std::uint8_t) { throw std::runtime_error("MMIO st8"); }
void slow_st16(std::uint32_t, std::uint16_t) { throw std::runtime_error("MMIO st16"); }
void slow_st32(std::uint32_t, std::uint32_t) { throw std::runtime_error("MMIO st32"); }
void slow_st64(std::uint32_t, std::uint64_t) { throw std::runtime_error("MMIO st64"); }
}
#include "system_page_consumers.hpp"

namespace {
using namespace ps2;
namespace menu = ps2::at1_system_menu;
void check(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
struct Frame { unsigned buttons, selected; bool focus_lost = false, reset_host = false; };
std::vector<Frame> frames;
unsigned frame = 0, draws = 0, requests = 0, begins = 0, cancels = 0, applied = 0, keeps = 0;
unsigned text_widgets = 0, focus_rollbacks = 0, glyph_lookups = 0, glyph_copies = 0;
unsigned chrome_lists = 0, chrome_records = 0, chrome_slot = 0;
std::uint32_t chrome_start = 0;
std::set<std::uint16_t> seen_pairs;
std::string diagnostic_note;
std::string fallback_note;
bool saw_pc_entry = false, saw_pc_title = false, expected_page = false;
bool native_mode = false, reject_native = false, suspend_flush = false, widescreen = false;
unsigned native_canvases = 0, native_attempts = 0, native_flushes = 0, native_flush_yields = 0;
unsigned wide_child_canvases = 0;
unsigned japanese_pages = 0, japanese_canvases = 0, japanese_ink = 0;
bool japanese = false, japanese_subpage = false;
const char *visual_output = nullptr;
unsigned help_frames = 0, help_slices = 0;
std::uint32_t active_help_frame = 0;
constexpr unsigned draw_context = 0x00ade9c0;
bool fixture_raster(char32_t scalar, at1::native_ui::Glyph &glyph) {
    check(!japanese,"Japanese settings borrowed the host font");
    if (scalar != U' ') glyph.alpha4.fill(0xff);
    glyph.alpha4[0] = std::uint8_t(scalar);
    glyph.advance = scalar == U'W' ? 24 : 12; return true;
}
void export_ink(const at1::native_ui::Canvas &canvas, const char *name) {
    if (!visual_output) return;
    namespace ui=at1::native_ui;
    ui::Canvas pixels{canvas.x,canvas.y,canvas.width,canvas.height,{},2};
    pixels.rgba.resize(pixels.width*pixels.height*4);
    check(ui::paint(canvas.glyphs,canvas.glyph_opacity,pixels),"could not raster the actual native glyph canvas");
    std::ofstream out(std::string(visual_output)+"/"+name,std::ios::binary);
    out << "P5\n" << pixels.width*2 << ' ' << pixels.height*2 << "\n255\n";
    for (auto pixel:pixels.rgba) out.put(char((pixel>>24)*255/128));
    check(bool(out),"could not save native settings ink");
}
bool fixture_canvas(const at1::native_ui::Canvas &canvas) {
    ++native_attempts;
    const auto child=std::any_of(canvas.glyphs.begin(),canvas.glyphs.end(),[](const auto &q){return q.y==0;});
    const bool wide_child=widescreen && child;
    check(at1::native_ui::valid(canvas) && canvas.y == (child ? 56 : 52) &&
          canvas.x==179 && canvas.width==432,
          "native canvas lost actual original pixel wrapper geometry");
    check(ps2::ld32(draw_context + 48) == 0 && native_flushes > 0,
          "native canvas overtook the original guest DMA submission");
    if (reject_native) return false;
    check(canvas.glyph_mode && canvas.rgba.empty() && canvas.glyph_opacity,
          "native page no longer uses an owned glyph atlas");
    check(std::any_of(canvas.glyphs.begin(), canvas.glyphs.end(), [](const auto &q) {
        return std::any_of(q.glyph.alpha4.begin(),q.glyph.alpha4.end(),[](auto p){return p!=0;});
    }), "native canvas has no visible glyph geometry");
    if(japanese) {
        const auto matches_bank=[&](const auto &q,unsigned pair) {
            const auto bank=ps2::ld32(0x58dea8),list=ps2::ld32(0x58de80);
            const auto *font=ps2::g_ram+list;
            for(unsigned i=0;i<2279;++i) if(unsigned(font[2*i])*256+font[2*i+1]==pair)
                return std::equal(q.glyph.alpha4.begin(),q.glyph.alpha4.end(),ps2::g_ram+bank+288*i);
            return false;
        };
        bool title=false;
        for(unsigned i=1;i<canvas.glyphs.size();++i) {
            const auto &a=canvas.glyphs[i-1], &b=canvas.glyphs[i];
            if(a.y==b.y && matches_bank(a,0x90dd) && matches_bank(b,0x92e8)) { title=true; break; } // 設定
        }
        check(title,"expected unmodified Japanese bitmap tiles in the native PC caption");
        if(child) {
            const int first_left = wide_child ? 53 : 66;
            check(canvas.glyphs.front().x==first_left && canvas.glyphs.front().y==0,
                  "PC caption no longer follows the first plate");
            constexpr int first_row_y=27+(26-14)/2-4;
            check(std::any_of(canvas.glyphs.begin(),canvas.glyphs.end(),[&](const auto &q){
                return (japanese_pages==5 || q.x==first_left) && q.y==first_row_y;
            }),"first value row isn't vertically centered on its plate");
            const auto bit=1u<<japanese_pages;
            if (!(japanese_ink&bit) && !ps2::ld64(0x01800000 - 6144 + 24)) {
                if (japanese_pages==0) export_ink(canvas,"settings-jp-basic.pgm");
                if (japanese_pages==1) export_ink(canvas,"settings-jp-display.pgm");
                japanese_ink|=bit;
            }
            ++japanese_canvases;
        }
    }
    if(child && !diagnostic_note.empty() && !ps2::ld64(0x01800000 - 6144 + 24)) {
        std::string ink;
        unsigned next_lines=0;
        for(const auto &q:canvas.glyphs)if(canvas.y+q.y >= 52+244) {
            const auto y=canvas.y+q.y;
            check(y==52+244 || y==52+258,"help escaped its two apertures");
            check(at1::native_ui::origin24(q)>=152*24 && at1::native_ui::right24(q)<=394*24,
                  "typed help escaped the retail Sound caption inset");
            next_lines+=y==52+258;
            ink.push_back(char(q.glyph.alpha4[0]));
        }
        check(ink==diagnostic_note && next_lines>0,"native wrapping lost part of the note or ignored its measured width");
    }
    ++native_canvases;
    if(wide_child)++wide_child_canvases;
    return true;
}
std::set<int> rates;
host_settings::Session settings;
menu::HostView host_view() {
    menu::HostView v;
    v.available = true; v.preview = settings.preview; v.widescreen = widescreen;
    v.japanese = japanese;
    if(japanese && japanese_subpage) {
        v.advanced = japanese_pages==1 || japanese_pages==2;
        v.audio = japanese_pages==1 || japanese_pages==3 || japanese_pages==4;
        v.audio_levels = japanese_pages==4;
        v.packs = japanese_pages==5;
        v.controls = japanese_pages==6;
        v.packs_available=v.walls_available=v.soundtrack_available=v.language_managed=true;
        for (auto &row:v.key_rows) std::snprintf(row.data(),row.size(),"Up: Page Down");
    }
    v.width = settings.draft.width; v.height = settings.draft.height;
    v.fullscreen = settings.draft.fullscreen; v.fps = settings.draft.fps;
    v.cursor = settings.draft.cursor; v.render_percent = settings.draft.render_percent;
    std::snprintf(v.note.data(), v.note.size(), "%s",
                  diagnostic_note.empty() ? settings.note.c_str() : diagnostic_note.c_str());
    return v;
}
bool setter(const host_settings::Video &, std::string &) { return true; }
void font_call(Cpu &c, unsigned pc) {
    c.r[31].sd[0] = 0x1234;
    c.budget = 1000000;
    gen::unit_000C(c, gen::entries_000C[(pc - 0x130000) / 4], 0);
    check(c.pc == 0x1234, "font consumer did not return");
}
std::string consume_text(std::uint32_t widget) {
    // Execute the actual type-15 style/geometry path, not just its pointer copy.
    Cpu c{}; c.r[29].sd[0] = 0x017e0000;
    c.r[28].sd[0] = at1_system_page_binding.global_pointer;
    c.r[21].sd[0] = widget; c.budget = 1000000;
    bool boundary = false;
    try { gen::unit_0005(c, gen::entries_0005[(0x117164 - 0x114000) / 4], 0); }
    catch (const std::runtime_error &e) {
        boundary = std::string(e.what()) == "removed source branch 00117638";
        if (!boundary) throw;
    }
    check(boundary, "text-widget case escaped the checked common draw boundary");
    const auto object = 0x017e0000 + 464;
    const auto source = ld32(object);
    check(source == ld32(widget + 24), "text consumer lost source identity");
    check(ld16(object + 20) == 0, "widget selected an unbound font bank");
    const auto cache = 0xc2ee20 + 256;
    std::string decoded;
    for (unsigned offset = 0; ld8(source + offset); offset += 2) {
        check(offset < 60, "native page exceeded its 30-glyph line width");
        c.r[4].sd[0] = 0x017f0000; c.r[5].sd[0] = source + offset;
        font_call(c, 0x132fec);
        check(c.r[2].sd[0] == -1 && ld32(0x017f0000) == 2,
              "native page text entered a control handler instead of an ordinary glyph");
        c.r[4].sd[0] = source + offset; c.r[5].sd[0] = 0;
        font_call(c, 0x13153c);
        const auto index = c.r[2].sw[0];
        check(index >= 0 && index < 2279,
              "native page glyph is missing from the actual original FontList");
        ++glyph_lookups;
        const auto pair = std::uint16_t(ld8(source + offset) * 256 + ld8(source + offset + 1));
        const auto match = std::find(std::begin(fullwidth_oracle), std::end(fullwidth_oracle), pair);
        check(match != std::end(fullwidth_oracle), "page glyph differs from independent CP932 oracle");
        decoded.push_back(char(32 + match - std::begin(fullwidth_oracle)));
        seen_pairs.insert(pair);
        // Real original cache miss: glyph-index *288 -> source tile -> 24 rows
        // of 12 bytes at the native 256-byte pitch. No mocked/rasterized tiles.
        constexpr unsigned positions[]{0, 20, 21, 209};
        const auto position = positions[glyph_copies % 4];
        const auto destination = cache + position / 21 * 24 * 256 + position % 21 * 12;
        std::memset(g_ram + 0xc2ee20, 0xcc, 256 + 240 * 256);
        c.r[4].sd[0] = source + offset; c.r[5].sd[0] = position; c.r[6].sd[0] = 0;
        font_call(c, 0x131440);
        const auto tile = ld32(0x58dea8) + index * 288;
        for (unsigned y = 0; y < 24; ++y)
            check(!std::memcmp(g_ram + destination + y * 256, g_ram + tile + y * 12, 12),
                  "original font cache copy did not match its actual source bitmap");
        check(ld8(destination - 1) == 0xcc && ld8(destination + 12) == 0xcc,
              "font tile copy corrupted adjacent cache bytes");
        ++glyph_copies;
    }
    const auto glyph_pixels = ld32(widget + 20);
    check((glyph_pixels == 10 || glyph_pixels == 14) &&
          ld16(object + 22) == glyph_pixels * 16 && ld16(object + 24) == glyph_pixels * 16 &&
          ld8(object + 30) == 31 && ld16(object + 26) == 0,
          "native type-15 style lost bounded fixed glyph geometry");
    check(ld8(object + 16) == 0x80 && ld8(object + 17) == 0x80 && ld8(object + 18) == 0x80,
          "native text RGB must use the original neutral PS2 modulation (128)");
    check(ld16(widget + 4) + decoded.size() * ld32(widget + 20) <= 432,
          "page line overflows available native System content width");
    return decoded;
}
void service() {
    if (frames.at(frame).reset_host) {
        menu::HostRequest stale;
        check(menu::host_take(stale), "reset witness had no pending request");
        check(settings.cancel(setter), "reset rollback failed");
        menu::host_reset();
        check(!menu::host_complete(stale, host_view(), true), "pre-reset reply admitted");
    }
    menu::HostRequest request;
    if (menu::host_take(request)) {
        ++requests;
        menu::HostRequest duplicate;
        check(!menu::host_take(duplicate), "request taken twice");
        bool accepted = true;
        switch (request.command) {
        case menu::Command::begin: settings.edit(); ++begins; break;
        case menu::Command::fps:
            settings.draft.fps = host_settings::cycle(settings.draft.fps, request.step,
                                                      at1_player_settings::presentation_rates);
            rates.insert(settings.draft.fps); break;
        case menu::Command::apply:
            if (settings.preview) ++keeps; else ++applied;
            accepted = settings.apply(frame * 100, setter); break;
        case menu::Command::cancel: accepted = settings.cancel(setter); ++cancels; break;
        case menu::Command::basic: case menu::Command::packs_back: case menu::Command::controls_back:
            check(japanese && japanese_subpage,"unexpected page-navigation request");
            japanese_subpage=false; break;
        default: throw std::runtime_error("unexpected host command in scripted witness");
        }
        auto bad = request; ++bad.id;
        check(!menu::host_complete(bad, host_view(), accepted), "foreign reply admitted");
        check(menu::host_complete(request, host_view(), accepted), "valid reply refused");
        check(!menu::host_complete(request, host_view(), accepted), "duplicate reply admitted");
    }
    const bool focused = !frames.at(frame).focus_lost;
    if (settings.tick(frame * 100, focused, setter)) ++focus_rollbacks;
    menu::host_publish(host_view());
}
}

namespace gen {
void dispatch(Cpu &, unsigned, unsigned) { throw std::runtime_error("removed dispatch"); }
void fixture_external(Cpu &c, unsigned unit, unsigned entry, unsigned depth) {
    using namespace ps2;
    (void)depth;
    if (unit == 0x0001 && entry == 391) {
        check(frame < frames.size(), "System did not return at scripted cancel");
        if (expected_page) service();
        if (native_mode) {
            st32(draw_context + 48, 1);
            st32(draw_context, ld32(draw_context + 4) + 16);
        }
        const auto input = at1_system_page_binding.input;
        std::memset(g_ram + input, 0, 40);
        st32(input + 8, frames[frame].buttons);
    } else if (unit == 0x0001 && entry == 276) {
        const auto owner = c.r[17].w[0];
        const auto selected = ld16(owner + at1_system_page_binding.selected_offset);
        if (selected != frames[frame].selected) {
            std::cerr << "frame=" << frame << " selected=" << selected
                      << " expected=" << frames[frame].selected << '\n';
            throw std::runtime_error("actual selector / transition mismatch");
        }
        ++draws;
    } else if (unit == 0x0001 && entry == 250) {
        ++frame;
    } else if (unit == 0x000F && (entry == 138 || entry == 157)) {
        // Decorative animation objects only; not selectors or System widgets.
    } else if (unit == 0x000F && entry == 139) {
    } else if (unit == 0x000F && entry == 158) {
        st8(c.r[4].w[0], 1); // controlled completed decorative fade
    } else if ((unit == 0x008f && (entry == 253 || entry == 132 || entry == 239)) ||
               (unit == 0x008b && entry == 123)) {
        if (entry == 239) {
            check(c.r[6].w[0] == 1, "real original DMA flush lost its packet length");
            check(c.r[5].w[0] == 0x80000000u || c.r[5].w[0] == 0x80002000u,
                  "real original DMA flush lost its scratchpad source flag/bank");
            ++native_flushes;
            c.r[4].sd[0] = 0xdead; // real SDK DMA call clobbers caller-saved a0
        }
        if (entry == 253 && suspend_flush) {
            suspend_flush = false; ++native_flush_yields;
            c.pc = c.r[31].w[0] | kUnwind; return;
        }
    } else if (active_help_frame && unit == 0x0005 && (entry == 30 || entry == 88)) {
        // Actual type-11 nine-slice submits centre, four edges and corners to
        // the ordinary GS sprite leaves. Prove dimensions and authored UVs at
        // that call boundary; no fabricated palette/pixels and no GPU here.
        const auto desc=c.r[5].w[0];
        constexpr unsigned order[]{4,1,7,3,5,0,2,6,8};
        check(help_slices<9 && desc==active_help_frame+20*order[help_slices],"Sound frame slice order/identity drift");
        const auto i=order[help_slices++];
        constexpr unsigned start_v[]{0,8,118}, end_v[]{7,117,125};
        const auto u=104+8*(i%3), v=i/3;
        check(ld16(desc)==108 && ld16(desc+2)==u && ld16(desc+4)==start_v[v] &&
              ld16(desc+6)==u+7 && ld16(desc+8)==end_v[v],"Sound frame lost original atlas UVs or used speaker art");
        const unsigned widths[]{8,246,8}, heights[]{8,28,8};
        const unsigned xs[]{142,150,396}, ys[]{236,244,272};
        check(c.r[7].w[0]==(1728+179+xs[i%3])*16 && c.r[8].w[0]==(1824+52+ys[v])*16,
              "Sound frame slice destination does not meet its neighbours");
        if(entry==88) check(c.r[9].w[0]==16*widths[i%3] && c.r[10].w[0]==16*heights[v],
                            "Sound frame changed cap size or did not resize the middle");
        else check(ld16(desc+10)==8 && ld16(desc+12)==8,"Sound frame corners were scaled");
    } else if (active_help_frame && unit == 0x0006 && entry == 73) {
        c.pc=0x1234;return; // common widget epilogue outside the tested draw family
    } else if (unit == 0x0005 && entry == 148) {
        if (native_mode) check(c.r[4].w[0] == draw_context,
                               "post-flush fallback lost the original list context argument");
        const auto widget = c.r[5].w[0];
        // GS packet emission remains a fixture boundary. Observe the actual
        // original list traversal handing retail records to its widget leaf.
        if (widget >= 0x01800000 - 6144 && widget < 0x01800000) {
            constexpr unsigned source_indices[]{1,2,4,5,6};
            const auto base = at1_system_page_binding.widgets;
            const auto type = ld16(widget+12);
            constexpr unsigned panel_width=322;
            if (chrome_slot || (type == 11 && ld32(widget+16) == panel_width && ld16(widget+6) == 27)) {
                const unsigned slot = chrome_slot++;
                if (!slot) chrome_start = widget;
                check(slot < 19 && widget == chrome_start+48*slot, "child chrome traversed out of order");
                const unsigned art = slot < 8 || slot==16 ? 0 : slot == 8 ? 1 : slot < 17 ? 2 : slot-14;
                const auto original = base + 48*source_indices[art];
                const unsigned source=ld32(original), desc=ld32(widget);
                check(type == ld16(original+12) && ld32(widget+24) == ld32(original+24),
                      "child chrome changed its original draw family");
                if(slot!=16)check(desc==source,"chrome did not use its unmodified retail descriptor");
                if (slot<7) check(ld16(widget+8)==0 && ld32(widget+16)==panel_width &&
                                  (!widescreen || ld16(widget+4)==43+4*slot),
                                  "child retail plate was not visible at the authored width and stagger");
                if (slot==7) check(ld16(widget+8)==0 && ld16(widget+4)==142 && ld16(widget+6)==236 &&
                                   ld32(widget+16)==262 && ld32(widget+20)==44 && desc==ld32(base+40*48),
                                   "help did not adopt the source-bound Sound well plate and anchor");
                if(slot==16) {
                    check(ld16(widget+8)==0 && ld16(widget+4)==142 && ld16(widget+6)==236 &&
                          ld32(widget+16)==262 && ld32(widget+20)==44 && desc>widget &&
                          desc+180<=0x01800000,"missing private Sound frame on the help well");
                    const auto last_row_bezel=chrome_start+15*48;
                    check(ld16(widget+6)==ld16(last_row_bezel+6)+ld16(ld32(last_row_bezel)+12)+5,
                          "Sound frame must clear the full last option bezel, not just its fill");
                    help_slices=0;active_help_frame=desc;
                    Cpu frame_draw{};frame_draw.budget=10000;
                    frame_draw.r[29].sd[0]=0x017e0000;
                    frame_draw.r[21].sd[0]=widget;frame_draw.r[22].sd[0]=(1728+179)*16;
                    frame_draw.r[30].sd[0]=(1824+52)*16;frame_draw.r[23].sd[0]=draw_context;
                    gen::unit_0005(frame_draw,175,0);
                    check(frame_draw.pc==0x1234 && help_slices==9,"original Sound frame nine-slice branch was not consumed");
                    active_help_frame=0;++help_frames;
                }
                ++chrome_records;
                if (chrome_slot == 19) { ++chrome_lists; chrome_slot = 0; }
            }
        }
        if (ld16(widget + 12) == 15) {
            const auto source = ld32(widget + 24);
            // Only stack-owned authored page rows; original menu strings remain
            // untouched and continue through their own original consumers.
            if (source >= 0x01800000 - 6144 && source < 0x01800000) {
                if (native_mode && !reject_native && ld16(widget + 6) != 232)
                    throw std::runtime_error("accepted native page still executed a guest text/glyph leaf");
                const auto text = consume_text(widget);
                saw_pc_entry |= text.find("PC settings") != std::string::npos;
                saw_pc_title |= text == "PC SETTINGS";
                if (ld16(widget + 6) >= 244) {
                    check(ld16(widget+4)==152 && text.size()*ld32(widget+20)<=242,
                          "fallback help escaped the authored caption width");
                    if (ld16(widget+6)==244) fallback_note = text;
                    else {
                        check(ld16(widget+6)==258,"fallback help baseline drift");
                        fallback_note += text;
                    }
                }
                if (ld16(widget + 6) == 258 && !diagnostic_note.empty() && fallback_note != "Waiting for host...") {
                    std::string expected;
                    for (unsigned i = 0; i < 30 && i < diagnostic_note.size(); ++i) {
                        const auto ch = static_cast<unsigned char>(diagnostic_note[i]);
                        expected.push_back(ch >= 32 && ch < 127 ? char(ch) : '?');
                    }
                    check(fallback_note == expected, "host note escaped encoding/sanitization/line bounds");
                }
                ++text_widgets;
            }
        }
    } else if ((unit == 0x0004 && (entry == 282 || entry == 264 || entry == 255)) ||
               (unit == 0x0002 && entry == 49) || (unit == 0x000C && entry == 327) ||
               (unit == 0x000D && entry == 91) || (unit == 0x000E && entry == 15) ||
               (unit == 0x006F && (entry == 455 || entry == 465 || entry == 487 || entry == 469)) ||
               (unit == 0x0071 && (entry == 206 || entry == 209 || entry == 211 || entry == 213)) ||
               (unit == 0x0011 && entry == 309)) {
        // Scene/prompt/decorative/sound leaves are not the tested consumer.
    } else {
        std::cerr << "unexpected external " << std::hex << unit << ':' << entry << '\n';
        throw std::runtime_error("unmodeled external consumer");
    }
    c.pc = c.r[31].w[0];
}
}

namespace {
void seed_title_origin(unsigned sp) {
    using namespace ps2;const auto o=sp+80;
    std::memset(g_ram+sp,0,80+2464);
    st64(sp+16,0x13cd18);st64(o-16,0x2d3e60);st64(o+2448,0x14377c);
    st16(o,3);st16(o+2,3);st32(o+8,o);st32(o+28,4);st32(o+1032,1);
    constexpr unsigned callbacks[]={0x2d333c,0x2d3448,0,0x2d3504},init[]={0x2d379c,0x2d3834,0x2d3940,0x2d3a00},update[]={0x2d37f4,0x2d3868,0x2d395c,0x2d3bec};
    for(unsigned i=0;i<4;++i){st32(o+12+i*4,callbacks[i]);st32(o+32+i*4,init[i]);st32(o+432+i*4,update[i]);st32(o+2392+i*4,i);}
    st32(o+2408,4);st16(o+2378,3);st16(o+2372,4);st16(o+2374,1);st16(o+2384,0x300);
    for(unsigned i=0;i<4;++i)st8(o+1348+i,3);
}
void wrapper(bool enabled, bool bounded_budget = false, bool title = false) {
    using namespace ps2;
    frame = 0; expected_page = enabled;
    menu::host_reset();
    if (enabled) menu::host_publish(host_view());
    Cpu c{}; c.budget = bounded_budget ? 64 : 1000000;
    allow_preemption = bounded_budget;
    c.r[29].sd[0] = 0x01800000; c.r[28].sd[0] = at1_system_page_binding.global_pointer;
    c.r[31].sd[0] = title ? at1_system_page_binding.title_wrapper_caller : at1_system_page_binding.wrapper_caller;
    if(title)seed_title_origin(c.r[29].w[0]);
    c.r[16].d[0] = 0x1234567890ull; c.r[17].d[0] = 0xabcdef0123ull; c.r[18].d[0] = 0x5678;
    const auto before = c;
    if (native_mode) {
        // Keep the real ELF packet-buffer table. The original flush toggles
        // between these two scratchpad halves; normal-RAM replacements hid the
        // linked-game native admission failure.
        const auto packet_table = at1_system_page_binding.global_pointer - 32408;
        check(ld32(packet_table) == kScratchpadBase && ld32(packet_table + 4) == kScratchpadBase + 8192,
              "retail scratchpad packet-buffer producer drift");
        st32(draw_context + 4, ld32(packet_table));
        st32(draw_context + 64, 0); st32(draw_context + 100, 0);
        st8(at1_system_page_binding.fade, 128);
    }
    gen::unit_0073(c, 204, 0);
    // Controlled scheduler only: resume the genuine generated label/entry and
    // real return chain. Original loop boundaries, Cpu/RAM and frame ownership
    // are not replaced with a semantic selector model.
    for (unsigned resumes = 0; c.pc != before.r[31].w[0]; ++resumes) {
        check(resumes < 10000, "translated lifecycle failed to resume");
        if (c.pc & kUnwind) { c.pc &= ~kUnwind; c.budget = native_mode ? 1000000 : 64; }
        const auto pc = c.pc;
        if (pc >= 0x106000 && pc < 0x108000)
            gen::unit_0001(c, gen::entries_0001[(pc - 0x104000) / 4], 0);
        else if (pc >= 0x2cc000 && pc < 0x2d0000)
            gen::unit_0073(c, gen::entries_0073[(pc - 0x2cc000) / 4], 0);
        else if (pc >= 0x11c000 && pc < 0x120000)
            gen::unit_0007(c, gen::entries_0007[(pc - 0x11c000) / 4], 0);
        else if (pc >= 0x118000 && pc < 0x11c000)
            gen::unit_0006(c, gen::entries_0006[(pc - 0x118000) / 4], 0);
        else if (pc >= 0x114000 && pc < 0x118000)
            gen::unit_0005(c, gen::entries_0005[(pc - 0x114000) / 4], 0);
        else throw std::runtime_error("consumer yielded outside admitted source");
    }
    allow_preemption = false;
    check(c.r[29].d[0] == before.r[29].d[0], "wrapper leaked guest stack");
    check(c.r[31].d[0] == before.r[31].d[0] && c.pc == before.r[31].w[0], "wrong original continuation");
    for (unsigned reg : {16u, 17u, 18u}) check(c.r[reg].d[0] == before.r[reg].d[0], "callee-saved register leak");
    check(frame + 1 == frames.size(), "wrapper exited before native cancel");
}
}

int main(int argc, char **argv) {
    try {
        check(argc == 3, "ELF and owned settings path required");
        visual_output=std::getenv("AT1_SYSTEM_PAGE_VISUAL_OUT");
        std::ifstream input(argv[1], std::ios::binary);
        const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)), {});
        const auto phoff = ps2::load<std::uint32_t>(elf.data() + 28);
        const auto count = ps2::load<std::uint16_t>(elf.data() + 44);
        for (unsigned i = 0; i < count; ++i) {
            const auto *p = elf.data() + phoff + i * 32;
            if (ps2::load<std::uint32_t>(p) != 1) continue;
            std::memcpy(ps2::g_ram + ps2::load<std::uint32_t>(p + 8),
                        elf.data() + ps2::load<std::uint32_t>(p + 4), ps2::load<std::uint32_t>(p + 16));
        }
        const auto &b = at1_system_page_binding;
        const std::vector<std::uint8_t> original(ps2::g_ram + b.widgets, ps2::g_ram + b.widgets + b.widget_bytes + 48);
        const auto font = ps2::ld32(0x58de80), tiles = ps2::ld32(0x58dea8);
        check(font == 0x644ef0 && tiles == 0x6460c0, "original font binding drift");
        const std::vector<std::uint8_t> original_font(ps2::g_ram + font, ps2::g_ram + tiles + 2279 * 288);
        // Control: the original path really cannot render raw ASCII. PC is an
        // ordinary/-1 classifier result but has glyph index -1; CR is a command.
        ps2::Cpu control{}; control.r[29].sd[0] = 0x017e0000;
        std::memcpy(ps2::g_ram + 0x017f0100, "PC", 3);
        control.r[4].sd[0] = 0x017f0000; control.r[5].sd[0] = 0x017f0100;
        font_call(control, 0x132fec);
        check(control.r[2].sd[0] == -1 && ps2::ld32(0x017f0000) == 2, "raw ASCII control witness drift");
        control.r[4].sd[0] = 0x017f0100; control.r[5].sd[0] = 0;
        font_call(control, 0x13153c);
        check(control.r[2].sd[0] == -1, "raw ASCII unexpectedly has an original bitmap");
        std::memcpy(ps2::g_ram + 0x017f0100, "CR", 3);
        control.r[4].sd[0] = 0x017f0000; control.r[5].sd[0] = 0x017f0100;
        font_call(control, 0x132fec);
        check(control.r[2].sw[0] == 0 && ps2::ld32(0x017f0000) == 2, "native CR control witness drift");
        // Every reserve refusal is atomic over the full Cpu and all EE RAM.
        menu::host_publish(host_view());
        for (unsigned kind = 0; kind < 5; ++kind) {
            ps2::Cpu c{};
            c.r[29].sd[0] = 0x01800000; c.r[28].sd[0] = b.global_pointer;
            c.r[31].sd[0] = b.wrapper_caller;
            if (kind == 0) ++c.r[28].d[0];
            if (kind == 1) ++c.r[31].d[0];
            if (kind == 2) ++c.r[29].d[0];
            if (kind == 3) c.r[29].sd[0] = b.stack_floor;
            if (kind == 4) ps2::g_watch_on = true;
            const auto before = c;
            const std::vector<std::uint8_t> ram(ps2::g_ram, ps2::g_ram + ps2::kRamSize);
            menu::reserve_page(c, b);
            check(!std::memcmp(&before, &c, sizeof c), "reserve refusal mutated Cpu");
            check(std::equal(ram.begin(), ram.end(), ps2::g_ram), "reserve refusal mutated RAM");
            ps2::g_watch_on = false;
        }
        // A title call site alone never grants the additional PC page.
        for(unsigned offset:{16u,64u,80u,88u,104u,108u,512u,1112u,2452u,2454u,2458u,2464u,1428u,2484u,2488u,2528u}) {
            constexpr unsigned sp=0x01800000;seed_title_origin(sp);
            const auto address=sp+offset,old=ps2::ld32(address);ps2::st32(address,old^(offset==2464?256u:1u));
            ps2::Cpu c{};c.r[29].sd[0]=sp;c.r[28].sd[0]=b.global_pointer;c.r[31].sd[0]=b.title_wrapper_caller;
            const auto before=c;const std::vector<std::uint8_t> ram(ps2::g_ram,ps2::g_ram+ps2::kRamSize);
            menu::reserve_page(c,b);
            check(!std::memcmp(&before,&c,sizeof c)&&std::equal(ram.begin(),ram.end(),ps2::g_ram),"unproven title origin reserved PC page");
        }
        frames = {{16384, 0}}; wrapper(false);
        check(!saw_pc_entry && requests == 0, "unpublished backend installed a page");
        settings.path = argv[2]; settings.current.fps = 60; settings.draft = settings.current;
        at1_player_settings::atomic_ini(settings.path, at1_player_settings::video_patch(settings.current));
        frames = {{16, 6}, {8192, 0}, {0, 0}, {64, 1}, {64, 2}};
        for (int i = 0; i < 6; ++i) { frames.push_back({32, 2}); frames.push_back({0, 2}); }
        frames.insert(frames.end(), {{64,3},{64,4},{64,5},
            {8192,5},{0,5,true}, // actual preview rolled back by focus-loss tick
            {16,4},{16,3},{16,2}});
        // Rollback resets the real draft to current=60; reauthor 240 rather
        // than incorrectly assuming that rejected preview values persisted.
        for (int i = 0; i < 6; ++i) { frames.push_back({32, 2}); frames.push_back({0, 2}); }
        frames.insert(frames.end(), {{64,3},{64,4},{64,5},
            {8192,5},{0,5},{8192,5},{0,5}, // preview again then keep/save
            {16384,5},{0,6}, // cancel/return to original parent
            {8192,0},{0,0},{16384,0},{0,6}, // reopen and cancel child
            {16384,6}}); // original parent cancel => original cleanup and return
        wrapper(true);
        check(saw_pc_entry && saw_pc_title && text_widgets > 30, "original text widgets not consumed");
        check(begins == 2 && cancels == 2 && applied == 2 && keeps == 1 && focus_rollbacks == 1,
              "transaction lifecycle incomplete");
        check(rates == std::set<int>({90,120,144,165,200,240}), "presentation command domain lost");
        check(at1_player_settings::read_player(settings.path).at("fps_limit") == "240", "real settings backend did not save");
        // Execute the same original full lifecycle from the separately proven
        // title Options caller. No title action dispatcher or save loader runs.
        saw_pc_entry=saw_pc_title=false;
        frames={{16,6},{8192,0},{0,0},{16384,0},{0,6},{16384,6}};
        wrapper(true,true,true);
        check(saw_pc_entry&&saw_pc_title,"title Options lost PC child page");
        // Pending begin across reset is invalidated in the guest header and host
        // mailbox; the original parent is drawable/cancellable afterwards.
        frames = {{16,6},{8192,0},{0,6,false,true},{16384,6}};
        wrapper(true, true);
        check(ps2::preemptions > 0, "bounded-budget lifecycle never yielded");
        // Feed all printable host characters through page publication, then the
        // actual classifier/lookup/bitmap-copy consumer (no map-only coverage).
        for (unsigned start = 32; start < 127; start += 30) {
            diagnostic_note.clear();
            for (unsigned ch = start; ch < 127 && ch < start + 30; ++ch)
                diagnostic_note.push_back(char(ch));
            frames = {{16,6},{8192,0},{0,0},{16384,0},{0,6},{16384,6}};
            wrapper(true);
        }
        diagnostic_note = "CRCLREIM00SP20\n\x1f\x7f\xff";
        frames = {{16,6},{8192,0},{0,0},{16384,0},{0,6},{16384,6}};
        wrapper(true);
        diagnostic_note.assign(95, 'W'); // full host buffer, visible cap30
        wrapper(true);
        check(seen_pairs.size() == 95 && glyph_copies == glyph_lookups,
              "not all 95 printable characters reached the real font consumer");
        // Real list -> real pixel wrapper -> original DMA flush -> typed native
        // canvas. Accepted child text leaves are traps; refusal executes them.
        diagnostic_note.assign(30, 'W');
        native_mode = true; suspend_flush = true;
        at1::native_ui::install(fixture_canvas, fixture_raster);
        frames = {{16,6},{8192,0},{0,0},{16384,0},{0,6},{16384,6}};
        wrapper(true);
        check(native_canvases > 0 && native_flush_yields == 1, "native list / real flush-resume never executed");
        const auto accepted_before = native_canvases, glyphs_before = glyph_copies;
        reject_native = true;
        wrapper(true);
        check(native_canvases == accepted_before && glyph_copies > glyphs_before,
              "render refusal did not fall through to original glyph/cache consumer");
        widescreen=true;reject_native=false;
        for(bool title : {false,true}) {
            const auto before=wide_child_canvases;
            wrapper(true,false,title);
            check(wide_child_canvases>before,"actual System/Title selector did not reach the native wide child");
        }
        reject_native=true;
        const auto wide_before=wide_child_canvases, fallback_before=glyph_copies;
        wrapper(true);
        check(wide_child_canvases==wide_before && glyph_copies>fallback_before,"wide refusal lost the retail fallback");
        diagnostic_note.clear(); reject_native=false; japanese=true;
        for(japanese_pages=0;japanese_pages<7;++japanese_pages) {
            widescreen = japanese_pages!=0;
            japanese_subpage=true;
            frames = {{16,6},{8192,0},{0,0},{16384,0},{0,6},{16384,6}};
            if(japanese_pages==1 || japanese_pages==2 || japanese_pages==6)
                frames.insert(frames.begin()+4,{{0,0},{16384,0}});
            wrapper(true,false,japanese_pages==1);
        }
        check(japanese_ink==127 && japanese_canvases>=7,"JP rendering did not reach all seven settings views");
        japanese=false;
        widescreen=false;
        native_mode = false;
        at1::native_ui::install(nullptr, nullptr);
        check(std::equal(original_font.begin(), original_font.end(), ps2::g_ram + font),
              "original FontList/bitmap bank was modified");
        check(std::equal(original.begin(), original.end(), ps2::g_ram + b.widgets), "original template was modified");
        check(chrome_lists > 30 && chrome_records == chrome_lists*19 && chrome_slot == 0 && help_frames==chrome_lists,
              "incomplete retail chrome traversal");
        std::cout << "{\"actual_selector_and_widget_consumers\":true,\"original_stack_restored\":true,"
                     "\"original_template_unchanged\":true,\"game_launched\":false,\"host_requests\":" << requests
                  << ",\"draws\":" << draws << ",\"text_widgets\":" << text_widgets
                  << ",\"retail_chrome_lists\":" << chrome_lists << ",\"retail_chrome_records\":" << chrome_records
                  << ",\"sound_help_frames\":" << help_frames
                  << ",\"actual_glyph_classifier_lookup\":true,\"original_bitmap_copies\":" << glyph_copies
                  << ",\"glyph_lookups\":" << glyph_lookups << ",\"distinct_supported_pairs\":" << seen_pairs.size()
                  << ",\"original_font_unchanged\":true,\"native_glyph_pixels\":14,\"line_glyph_limit\":30"
                  << ",\"native_canvases\":" << native_canvases << ",\"wide_child_canvases\":" << wide_child_canvases << ",\"native_attempts\":" << native_attempts
                  << ",\"japanese_views\":7,\"japanese_native_canvases\":" << japanese_canvases
                  << ",\"native_flushes\":" << native_flushes << ",\"native_flush_yields\":" << native_flush_yields
                  << ",\"reserve_refusals\":21,\"title_options_lifecycle\":true,\"reset_cases\":1,\"actual_preemptions\":" << ps2::preemptions << "}\n";
    } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}


