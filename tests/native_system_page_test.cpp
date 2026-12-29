#include "native_ink_reference.hpp"
#include "fixtures/system_value_font_boundary.hpp"
// Real translated System/selector/list consumers; controlled scheduler and native renderer.
#include "ps2/cpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include "ps2/fpu.hpp"
#include "at1_system_menu.hpp"
#include "at1_pc_settings_model.hpp"
#include "at1_battle_numbers_source.hpp"
#include "settings.hpp"
#include "presentation.hpp"
#include "keymap.hpp"
#include "desktop_pointer.hpp"
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
#include <set>

#include "at1_input_prompts.hpp"
namespace ps2::at1_input_prompts { void accepted_input(Device) {} }
#include "fixtures/ee_ram_only.hpp"
namespace ps2 {
std::uint64_t source_frame=10;
std::uint64_t frame_count(){return source_frame;}
std::uint64_t frames_run(){return source_frame;}
bool allow_preemption = false;
unsigned preemptions = 0;
bool preempt(Cpu &) {
    if (!allow_preemption) throw std::runtime_error("unexpected scheduling boundary");
    // A real EE scheduling yield can cross VBlank. Keep the actual translated
    // resume/return chain, but advance its source frame at every allowed yield.
    ++preemptions;++source_frame;return true;
}
void breakpoint(Cpu &, std::uint32_t) { throw std::runtime_error("breakpoint"); }
void dispatch(Cpu &, std::uint32_t, std::uint32_t) { throw std::runtime_error("removed dispatch"); }
}
#include "system_page_consumers.hpp"

namespace {
using namespace ps2;
namespace menu = ps2::at1_system_menu;
void check(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
struct Frame { unsigned buttons, selected; bool focus_lost = false, reset_host = false; };
std::vector<Frame> frames;
struct VolumeCommit {
    std::array<int,12> groups{};
    std::vector<std::pair<unsigned,int>> cri;
    unsigned rpc_count = 0;
    unsigned input_frame = 0;
};
std::vector<VolumeCommit> volume_commits;
unsigned frame = 0, draws = 0, requests = 0, begins = 0, cancels = 0, applied = 0, keeps = 0;
unsigned exit_requests=0;
bool saw_exit_label=false,saw_exit_confirmation=false;
unsigned focus_rollbacks = 0;
unsigned chrome_lists = 0, chrome_records = 0;
bool resumed_source=false;
unsigned resumed_pc_captions=0;
std::string diagnostic_note, expected_diagnostic_ink;
std::u32string last_pc_heading;
bool expected_note_wrap=false;
bool saw_pc_entry = false, saw_pc_title = false, expected_page = false;
bool reject_native = false, widescreen = false;
bool exit_receipt_probe=false, show_exit_warning=false, exit_viewport_changes=false;
unsigned native_canvases = 0, native_attempts = 0;
unsigned wide_child_canvases = 0;
unsigned japanese_pages = 0, japanese_canvases = 0, japanese_ink = 0;
bool mixed_edit = false, saw_mixed_ink = false;
bool mixed_device=false, high_device=false, saw_device=false;
unsigned japanese_fps_commands = 0;
unsigned controls_page = 0, controls_canvases = 0;
// Real action IDs in PC Settings page order, including the multi-key defaults.
// A zero-initialized action on every row only exercises the same D-pad glyph.
template<std::size_t N>
constexpr menu::HostView::KeyRow control_row(keymap::Action action,const char (&keys)[N]) {
    menu::HostView::KeyRow row{};
    static_assert(N<=std::tuple_size_v<decltype(row.keys)>);
    row.action=action;
    std::copy_n(keys,N,row.keys.begin());
    return row;
}
constexpr menu::HostView::KeyRow control_rows[] {
    control_row(keymap::R2,"M"), control_row(keymap::Cross,"Left Ctrl, Right Ctrl, Backspace"),
    control_row(keymap::Circle,"Enter, Keypad Enter, Space, E, Middle Mouse"), control_row(keymap::Triangle,"Tab, T"),
    control_row(keymap::LeftUp,"W"), control_row(keymap::LeftDown,"S"), control_row(keymap::LeftLeft,"A"), control_row(keymap::LeftRight,"D"),
    control_row(keymap::DpadUp,"Up"), control_row(keymap::DpadDown,"Down"), control_row(keymap::DpadLeft,"Left"), control_row(keymap::DpadRight,"Right"),
    control_row(keymap::RightUp,"I"), control_row(keymap::RightDown,"K"), control_row(keymap::RightLeft,"J"), control_row(keymap::RightRight,"L"),
    control_row(keymap::Square,"Z"), control_row(keymap::L1,"Left Shift, Mouse X2"), control_row(keymap::R1,"F"), control_row(keymap::L2,"Q"),
    control_row(keymap::L3,"X"), control_row(keymap::R3,"C"), control_row(keymap::Start,"P"), control_row(keymap::Select,"F3"),
};
static_assert(std::size(control_rows)==keymap::kChangeableCount);
bool display_in_transaction = false;
bool japanese = false, japanese_subpage = false, desktop_drawable = false;
const char *visual_output = nullptr;
unsigned help_frames = 0, pc_entry_plates = 0;
bool chrome_reference_active=false,chrome_reference_additive=false;
std::vector<at1::pc_settings::ChromeSprite> chrome_reference;
struct RootValue {std::size_t before{};unsigned source{};int x16{},y16{};};
std::vector<RootValue> root_values;
std::vector<at1::pc_settings::ChromeSprite> root_actual;
std::size_t root_value_index=0;
bool root_reference_ready=false;
unsigned root_caption_source=0,root_lists=0,root_records=0,root_value_canvases=0;
void check_root_canvas(const at1::native_ui::Canvas &);
constexpr unsigned draw_context = 0x00ade9c0;
bool fixture_raster(char32_t scalar, at1::native_ui::Glyph &glyph) {
    if(mixed_device && scalar==U'音')return false;
    check(!japanese || mixed_device || (mixed_edit && std::u32string_view(U"Я: 0123456789x").find(scalar)!=std::u32string_view::npos),
          "an unedited Japanese settings row borrowed the host font");
    if (scalar != U' ') glyph.alpha4.fill(0xff);
    glyph.alpha4[0] = std::uint8_t(scalar);
    glyph.alpha4[1] = std::uint8_t(scalar>>8);
    if (scalar == U'Я') glyph.alpha4[2]=0x9b;
    if(mixed_device && high_device) {
        auto high=std::make_shared<at1::native_ui::HighGlyph>(); high->fill(0xff); glyph.high=high;
    }
    glyph.advance = scalar == U'W' ? 24 : 12; return true;
}
void export_ink(const at1::native_ui::Canvas &canvas, const char *name) {
    if (!visual_output) return;
    namespace ui=at1::native_ui;
    ui::Canvas pixels{canvas.x,canvas.y,canvas.width,canvas.height,{},2};
    pixels.rgba.resize(pixels.width*pixels.height*4);
    check(ink_reference::paint(canvas.glyphs,canvas.glyph_opacity,pixels),"could not raster the actual native glyph canvas");
    std::ofstream out(std::string(visual_output)+"/"+name,std::ios::binary);
    out << "P5\n" << pixels.width*2 << ' ' << pixels.height*2 << "\n255\n";
    for (auto pixel:pixels.rgba) out.put(char((pixel>>24)*255/128));
    check(bool(out),"could not save native settings ink");
}
bool fixture_canvas(at1::native_ui::Canvas canvas) {
    ++native_attempts;
    if(canvas.visual_owner.part>=2) {
        check_root_canvas(canvas);
        if(reject_native)return false;
        ++root_value_canvases;return true;
    }
    if(canvas.visual_owner.part==0)check_root_canvas(canvas);
    const auto child=std::any_of(canvas.glyphs.begin(),canvas.glyphs.end(),[](const auto &q){return q.y==0;});
    const bool wide_child=widescreen && child;
    check(at1::native_ui::valid(canvas) && canvas.y == (child ? 56 : 52) &&
          canvas.x==179 && canvas.width==432u,
          "native canvas lost actual original pixel wrapper geometry");
    const at1::native_ui::CanvasTarget target{1,640,448,0,0,639,447,true};
    const char *why=target.refusal(canvas);
    check(!why, why ? why : "settings caption exceeded its source surface");
    if (reject_native) return false;
    check(canvas.glyph_mode && canvas.rgba.empty() && canvas.glyph_opacity,
          "native page no longer uses an owned glyph atlas");
    check(std::any_of(canvas.glyphs.begin(), canvas.glyphs.end(), [](const auto &q) {
        return std::any_of(q.glyph.alpha4.begin(),q.glyph.alpha4.end(),[](auto p){return p!=0;});
    }), "native canvas has no visible glyph geometry");
    if(child && mixed_device && japanese_subpage && !ps2::ld64(0x01800000 - 192 + 24)) {
        const auto *tile=ps2::g_ram+ps2::ld32(0x58dea8)+620*288; // authenticated retail 音
        for(const auto &q:canvas.glyphs)if(q.y>=306 &&
            std::equal(q.glyph.alpha4.begin(),q.glyph.alpha4.end(),tile)) {
            const bool high=!japanese && high_device;
            check(bool(q.glyph.high)==high && canvas.raster_scale==(high?4u:2u),
                  "audio device ink does not match the page density");
            if(high)for(unsigned y=0;y<96;++y)for(unsigned x=0;x<96;++x) {
                unsigned source=(tile[(y/4)*12+x/8]>>(((x/4)%2)*4))&15;
                unsigned actual=((*q.glyph.high)[y*48+x/2]>>((x%2)*4))&15;
                check(actual==source,"expanded retail audio ink differs from authenticated bitmap");
            }
            saw_device=true;
        }
    }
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
        if (mixed_edit && child)
            for (const auto &q:canvas.glyphs)
                saw_mixed_ink |= q.glyph.alpha4[0]==std::uint8_t(U'Я') && q.glyph.alpha4[1]==std::uint8_t(U'Я'>>8) && q.glyph.alpha4[2]==0x9b;
        if(child) {
            constexpr int first_left = 108;
            check(canvas.glyphs.front().x==first_left && canvas.glyphs.front().y==0,
                  "PC caption no longer follows the first plate");
            constexpr int first_row_y=25+(30-14)/2-4;
            // Root navigation and the first pack action are centered;
            // adjustable values on the other pages use two columns.
            const bool first_is_action = !japanese_subpage || japanese_pages==0 || japanese_pages==4;
            const auto first = std::find_if(canvas.glyphs.begin(),canvas.glyphs.end(),[&](const auto &q){
                return q.y==first_row_y;
            });
            check(first!=canvas.glyphs.end() &&
                  (first_is_action ? first->x>first_left && first->x<first_left+121 : first->x==first_left),
                  "first settings row isn't aligned to its plate");
            if (japanese_subpage && japanese_pages==5 && !ps2::ld64(0x01800000 - 192 + 24)) {
                for (int i=0;i<4;++i) {
                    const int y=first_row_y+38*i, left=first_left+44*i/6;
                    const auto has_ink=[&](bool value) {
                        return std::any_of(canvas.glyphs.begin(),canvas.glyphs.end(),[&](const auto &q) {
                            return q.y==y && (value ? q.x>left+150 : q.x==left) &&
                                std::any_of(q.glyph.alpha4.begin(),q.glyph.alpha4.end(),[](auto p){return p!=0;});
                        });
                    };
                    check(has_ink(false) && has_ink(true),"Controls lost an action or key binding");
                }
                const auto selected=frames.at(frame).selected;
                if(!controls_page && (selected==1 || selected==2)) {
                    // The Japanese glyph bank measures ASCII separately. A
                    // complete default list needs two lines and one break.
                    const auto on_line=[&](int y) {
                        return std::count_if(canvas.glyphs.begin(),canvas.glyphs.end(),
                            [&](const auto &q){return q.y==y;});
                    };
                    const auto upper=on_line(306),lower=on_line(320);
                    check(upper>0 && lower>0 && upper<=30 && lower<=30 &&
                          std::size_t(upper+lower+1)==std::strlen(control_rows[selected].keys.data()),
                          "JP Controls lost part of the selected binding list");
                }
                ++controls_canvases;
            }
            const auto bit=1u<<japanese_pages;
            if (!(japanese_ink&bit) && !ps2::ld64(0x01800000 - 192 + 24)) {
                if (japanese_pages==0) export_ink(canvas,"settings-jp-basic.pgm");
                if (japanese_pages==1) export_ink(canvas,"settings-jp-display.pgm");
                japanese_ink|=bit;
            }
            ++japanese_canvases;
        }
    }
    if(child && !diagnostic_note.empty() && !ps2::ld64(0x01800000 - 192 + 24)) {
        std::string ink;
        unsigned next_lines=0;
        for(const auto &q:canvas.glyphs)if(canvas.y+q.y >= 52+310) {
            const auto y=canvas.y+q.y;
            check(y==52+310 || y==52+324,"help escaped its two apertures");
            constexpr int left=152, right=394;
            check(at1::native_ui::origin24(q)>=left*24 && at1::native_ui::right24(q)<=right*24,
                  "typed help escaped the Sound caption inset");
            next_lines+=y==52+324;
            ink.push_back(char(q.glyph.alpha4[0]));
        }
        check(ink==expected_diagnostic_ink && (next_lines>0)==expected_note_wrap,
              "native note lost sanitization, bounded text or measured wrapping");
    }
    if(!japanese) {
        std::u32string caption;
        for(const auto &q:canvas.glyphs)
            caption.push_back(char32_t(q.glyph.alpha4[0])|(char32_t(q.glyph.alpha4[1])<<8));
        if(child) {
            const auto end=std::find_if(canvas.glyphs.begin(),canvas.glyphs.end(),[](const auto &q){return q.y!=0;});
            last_pc_heading=caption.substr(0,end-canvas.glyphs.begin());
        }
        const bool title=caption.find(U"Настройки ПК")!=std::u32string::npos;
        saw_pc_entry |= !child && title;
        saw_pc_title |= child && title;

    }
    if(!child && std::any_of(canvas.glyphs.begin(),canvas.glyphs.end(),[](const auto &q) {
        return q.y==327 && q.x>=320 && q.x<394;
    })) {
        if (ps2::ld32(0x01800000-192+36))saw_exit_confirmation=true;
        else saw_exit_label=true;
    }
    if(child && ps2::allow_preemption && resumed_source)
        ++resumed_pc_captions;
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
    v.section = display_in_transaction ? ps2::at1_system_menu::Section::display : ps2::at1_system_menu::Section::main;
    if((japanese || mixed_device) && japanese_subpage) {
        using enum ps2::at1_system_menu::Section;
        const std::array sections{main, display, game, audio, packs, controls};
        v.section = sections.at(japanese_pages);
        v.packs_available=v.walls_available=v.soundtrack_available=v.language_managed=true;
        if (v.section==menu::Section::controls) {
            v.controls_page=controls_page;
            std::copy_n(control_rows+controls_page*v.key_rows.size(),v.key_rows.size(),v.key_rows.begin());
        }
    }
    v.width = settings.draft.width; v.height = settings.draft.height;
    v.fullscreen = settings.draft.fullscreen; v.fps = settings.draft.fps;
    if(v.fullscreen && desktop_drawable) { v.desktop_width=2560; v.desktop_height=1440; }
    v.cursor = settings.draft.cursor; v.render_percent = settings.draft.render_percent;
    v.note=diagnostic_note.empty()?settings.note:at1::settings::StatusMessage{at1::settings::StatusCode::diagnostic,diagnostic_note};
    if(mixed_device && v.section==menu::Section::audio) {
        v.note={};v.audio_output_default=false;
        v.audio_output_label.index=v.audio_output_label.count=1;
        v.audio_output_label.name[0]=U'Я';v.audio_output_label.name[1]=U'音';
    }
    if(v.note.code==at1::settings::StatusCode::preview)v.preview_seconds=settings.remaining(frame*100);
    return v;
}
bool setter(const host_settings::Video &, std::string &) { return true; }
void font_call(Cpu &c, unsigned pc) {
    c.r[31].sd[0] = 0x1234;
    c.budget = 1000000;
    gen::unit_000C(c, gen::entries_000C[(pc - 0x130000) / 4], 0);
    check(c.pc == 0x1234, "font consumer did not return");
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
        case menu::Command::quit_to_desktop:
            check(frame==4 && exit_receipt_probe && show_exit_warning,"System sent quit before a second confirmation");
            ++exit_requests;break;
        case menu::Command::fps:
            settings.draft.fps = host_settings::cycle(settings.draft.fps, request.step,
                                                      host_presentation::presentation_rates);
            if(japanese) {
                check(japanese_pages==1 && request.step==-1,"unexpected Japanese output-limit command");
                check(settings.draft.fps==200,"Japanese selector did not decrease the output limit");
                ++japanese_fps_commands;
            }
            rates.insert(settings.draft.fps);break;
        case menu::Command::apply:
            if (settings.preview) ++keeps; else ++applied;
            accepted = settings.apply(frame * 100, setter); break;
        case menu::Command::cancel: accepted = settings.cancel(setter); ++cancels; break;
        case menu::Command::display:
            check(!display_in_transaction && !japanese_subpage,"opened Display twice");
            display_in_transaction=true;break;
        case menu::Command::basic: case menu::Command::packs_back: case menu::Command::controls_back: {
            if(display_in_transaction) {display_in_transaction=false;break;}
            constexpr std::array expected{menu::Command::cancel,menu::Command::basic,menu::Command::basic,
                menu::Command::basic,menu::Command::packs_back,menu::Command::controls_back};
            check((japanese || mixed_device) && japanese_subpage && expected.at(japanese_pages)==request.command,
                  "Back did not request the immediate parent of the displayed page");
            japanese_subpage=false; break;
        }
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

namespace {
constexpr unsigned cold_config_descriptor=0xadeae0+107*320;
unsigned cold_config_loads{};
}
namespace gen {
void fixture_external(Cpu &c, unsigned unit, unsigned entry, unsigned depth) {
    using namespace ps2;
    (void)depth;
    if (unit == 3 && c.r[31].w[0]==0x1163e4 && menu::chrome_cold_descriptor.load()) {
        // The real emitted guest call must precede all paint commands. The
        // existing named-loader oracle covers parser/I/O internals separately.
        check(c.r[4].d[0]==cold_config_descriptor && ld16(cold_config_descriptor+82)==0,
              "native System requested the wrong cold named texture");
        ++cold_config_loads;
        st16(cold_config_descriptor+82,1);
        c.r[4].d[0]=0;c.r[8].d[0]=0xdeadbeef;
    } else if (unit == 0x0001 && entry == 391) {
        check(frame < frames.size(), "System did not return at scripted cancel");
        if (expected_page) service();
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
        if(exit_receipt_probe) {
            const auto revision=desktop_input::pointer_bridge().source_environment().viewport_revision;
            const auto *picture=menu::pointer_collect(++source_frame,revision,true);
            if(frame==1) {
                check(picture && picture->exit_warning,"the armed exit did not submit a warning image");
                if(show_exit_warning)check(menu::pointer_present(*picture,777),"valid exit image ACK refused");
            }
            if(frame==2 && exit_viewport_changes) {
                auto env=desktop_input::pointer_bridge().source_environment();
                ++env.viewport_revision;
                desktop_input::pointer_bridge().publish_environment(env);
            }
        }
        ++frame;
    } else if (unit == 0x000F && (entry == 138 || entry == 157)) {
        // Decorative animation objects only; not selectors or System widgets.
    } else if (unit == 0x000F && entry == 139) {
    } else if (unit == 0x000F && entry == 158) {
        st8(c.r[4].w[0], 1); // controlled completed decorative fade
    } else if (chrome_reference_active && unit==5 && (entry==24 || entry==39 || entry==88 || entry==99 || entry==20)) {
        using namespace at1::pc_settings;
        const bool wrapper=entry==88 || entry==99,stretched=entry==39 || entry==88;
        Sprite source;std::memcpy(&source,g_ram+c.r[5].w[0],sizeof source);
        const auto r=wrapper?7u:6u;
        auto geometry=Rect{int(c.r[r].w[0]),int(c.r[r+1].w[0]),
            stretched?int(c.r[r+2].w[0]):source.width*16,
            stretched?int(c.r[r+3].w[0]):source.height*16};
        auto mode=stretched?SpriteMode::stretched:SpriteMode::ordinary;
        if(entry==99) {geometry.width=int(c.r[9].w[0])*16;geometry.height=int(c.r[10].w[0])*16;mode=SpriteMode::extent;}
        if(entry==20) {
            geometry.x=(geometry.x+1728)*16;geometry.y=(geometry.y+1824)*16;
            geometry.width=int(fp::cvt_w_s(fp::ee::mul(c.fcr31,fp::cvt_s_w(source.width),ld32(0x56e288))))*16;
            geometry.height=int(fp::cvt_w_s(fp::ee::mul(c.fcr31,fp::cvt_s_w(source.height),ld32(0x56e28c))))*16;
            mode=SpriteMode::mirrored;
        }
        chrome_reference.push_back({source,geometry,mode,chrome_reference_additive,root_caption_source});
    } else if(chrome_reference_active && unit==0x000C && entry==182) {
        const auto text=c.r[5].w[0];
        root_values.push_back({chrome_reference.size(),ld32(text),int(ld32(text+8))-1728*16,int(ld32(text+12))-1824*16});
    } else if (chrome_reference_active && unit==6 && entry==32) {
        c.pc=0x1234;return; // type-5 alpha cleanup; primitive already recorded
    } else if(chrome_reference_active && ((unit==5 && (entry==142 || entry==144)) ||
              (unit==4 && entry==257) || (unit==3 && entry==247))) {
        // Blend/mirror selectors are observed by the separate actual packet
        // oracle; this boundary records the ordered primitive descriptor.
    } else if (unit == 0x0005 && entry == 148) {
        check(c.r[4].w[0]==draw_context,"source list lost its original context argument");
        const unsigned widget=c.r[5].w[0],h=0x01800000-192;
        check(widget<h+128 || widget>=0x01800000,
              "native PC widget reached the retired guest dispatcher");
    } else if (unit == 0x0002 && entry == 76) {
        volume_commits.emplace_back();
        volume_commits.back().input_frame = frame;
    } else if (unit == 0x0091 && entry == 249) {
        const auto command=c.r[5].w[0];
        check(!volume_commits.empty() && command>=176 && command<188 && c.r[4].w[0]==0x00a7eb40 &&
              c.r[6].w[0]==0 && c.r[7].w[0]==0x00a7eb00 && c.r[8].w[0]==16 && c.r[10].w[0]==0,
              "original settings RPC payload drift");
        auto &commit=volume_commits.back();
        ++commit.rpc_count;
        commit.groups[command-176]=ld32(c.r[7].w[0]);
    } else if (unit == 0x00B2 && entry == 303) {
        const auto linear=std::bit_cast<float>(c.f[12]);
        check(linear>0.f && linear<=1.f,"ADX volume logarithm input outside admitted fixture range");
        c.f[0]=std::bit_cast<std::uint32_t>(std::log10(linear));
    } else if (unit == 0x00AA && entry == 70) {
        volume_commits.back().cri.emplace_back(c.r[4].w[0],c.r[5].sw[0]);
    } else if (unit == 0x00A8 && entry == 34) {
        // Stream service is beyond the transport observation boundary.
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
void compare_chrome(std::span<const at1::pc_settings::ChromeSprite> actual,
                    std::span<const at1::pc_settings::ChromeSprite> expected) {
    check(actual.size()==expected.size(),"native chrome primitive count differs from retail");
    for(unsigned i=0;i<actual.size();++i) {
        const auto &a=actual[i],&e=expected[i];
        if(!(a.source==e.source && a.mode==e.mode && a.additive==e.additive &&
             a.caption_source==e.caption_source && a.fixed16.x==e.fixed16.x && a.fixed16.y==e.fixed16.y &&
             a.fixed16.width==e.fixed16.width && a.fixed16.height==e.fixed16.height)) {
            std::cerr<<"primitive="<<i<<" actual="<<a.fixed16.x<<','<<a.fixed16.y<<','<<a.fixed16.width<<','<<a.fixed16.height
                     <<" expected="<<e.fixed16.x<<','<<e.fixed16.y<<','<<e.fixed16.width<<','<<e.fixed16.height<<'\n';
            throw std::runtime_error("native chrome order, UV descriptor, blend or geometry differs from retail");
        }
    }
}
void root_chrome(std::span<const at1::pc_settings::ChromeSprite> actual) {
    for(const auto &item:actual)if(item.mode!=at1::pc_settings::SpriteMode::number)root_actual.push_back(item);
    check(root_actual.size()<=chrome_reference.size(),"native root overran original ordered primitives");
    compare_chrome(root_actual,std::span(chrome_reference).first(root_actual.size()));
}
void check_root_canvas(const at1::native_ui::Canvas &canvas) {
    check(root_reference_ready,"System text preceded the original root paint oracle");
    if(canvas.visual_owner.part>=2) {
        check(root_value_index<root_values.size(),"native System value slot repeated");
        const auto &expected=root_values[root_value_index++];
        unsigned source=0;
        for(unsigned i=0;i<4;++i)source|=unsigned(canvas.glyphs.front().glyph.alpha4[i])<<(8*i);
        check(root_actual.size()==expected.before && source==expected.source &&
              canvas.x*16==expected.x16 && canvas.y*16==expected.y16 &&
              canvas.visual_owner.part==root_value_index+1,
              "native System value source, anchor or order differs from original type16");
    } else {
        check(root_actual.size()==chrome_reference.size() && root_value_index==root_values.size(),
              "native root omitted an original primitive or value slot");
        ++root_lists;root_records+=root_actual.size();
        root_reference_ready=false;root_actual.clear();root_values.clear();root_value_index=0;
    }
}
void fixture_chrome(Cpu &cpu,std::span<const at1::pc_settings::ChromeSprite> actual) {
    using namespace at1::pc_settings;
    const auto &b=at1_system_page_binding;
    const unsigned h=0x01800000-192,owner=h-b.owner_bytes;
    const bool root=ld32(h+12)==1;const auto selected=ld16(owner+b.selected_offset);
    if(root && root_reference_ready) {root_chrome(actual);return;}
    chrome_reference.clear();chrome_reference_active=true;
    root_caption_source=0;
    const auto draw=[&](unsigned art,Rect rect,bool additive=false) {
        constexpr unsigned widget=0x1701000,descriptor=0x1701100;
        std::memset(g_ram+widget,0,48);
        std::memcpy(g_ram+descriptor,b.pc_skin.data()+art,(art==bezel_art?3:9)*sizeof(Sprite));
        st32(widget,descriptor);st16(widget+4,rect.x);st16(widget+6,rect.y);
        st32(widget+16,rect.width);st32(widget+20,rect.height);
        Cpu ref{};ref.budget=100000;ref.fcr31=cpu.fcr31;ref.r[29].sd[0]=0x17e0000;
        st64(ref.r[29].w[0]+2216,0x1234);
        ref.r[21].sd[0]=widget;ref.r[22].sd[0]=(1728+179)*16;
        ref.r[30].sd[0]=(1824+52)*16;ref.r[23].sd[0]=draw_context;
        chrome_reference_additive=additive;
        gen::unit_0005(ref,art==bezel_art?250:175,0);
        check(ref.pc==0x1234,"original chrome reference did not return");
    };
    if(root) {
        constexpr unsigned source_owner=0x1700000,widgets=0x1702000;
        std::memcpy(g_ram+widgets,g_ram+b.widgets,b.widget_bytes);
        st32(source_owner,widgets);st16(source_owner+b.selected_offset,selected);
        Cpu preparation{};preparation.budget=100000;preparation.r[4].w[0]=source_owner;
        preparation.r[28].w[0]=b.global_pointer;preparation.r[31].w[0]=0x1234;
        retail_prepare::unit_0073(preparation,retail_prepare::entries_0073[(0x2cd860-0x2cc000)/4],0);
        check(preparation.pc==0x1234,"independent original root preparation failed");
        root_values.clear();root_actual.clear();root_value_index=0;
        for(unsigned index=0;index<47;++index) {
            const auto widget=widgets+48*index;const auto kind=ld16(widget+12);
            if(std::int16_t(ld16(widget+8))<0 || kind==20)continue;
            const auto source=ld32(widget)+20*ld16(widget+8);
            chrome_reference_additive=std::int16_t(ld16(source+14))>=256;
            root_caption_source=(index==0 || index==7 || index==14 || index==21 || index==30 || index==39)?source:0;
            Cpu ref{};ref.budget=100000;ref.fcr31=cpu.fcr31;ref.r[29].w[0]=0x17e0000;
            st64(ref.r[29].w[0]+2216,0x1234);
            ref.r[21].w[0]=widget;ref.r[22].w[0]=(1728+179)*16;ref.r[30].w[0]=(1824+52)*16;
            ref.r[23].w[0]=draw_context;
            const auto pc=ld32(0x968110+4*kind);
            if(pc<0x118000)gen::unit_0005(ref,gen::entries_0005[(pc-0x114000)/4],0);
            else gen::unit_0006(ref,gen::entries_0006[(pc-0x118000)/4],0);
            check(ref.pc==0x1234,"original root widget did not return");
        }
        root_caption_source=0;
        const bool campaign=ld64(h+40)==b.wrapper_caller;
        const auto action=[&](Rect r,unsigned index) {
            draw(plate_art,r);
            if(selected==index)draw(selection_art,r,true);
            draw(bezel_art,r);
        };
        action(campaign?Rect{98,319,118,30}:Rect{142,319,262,30},6);++pc_entry_plates;
        if(campaign)action({222,319,182,30},7);
        root_reference_ready=true;
    }
    else {
        const auto v=host_view();const auto layout=at1::pc_settings::layout(v);
        const auto row=[&](unsigned i){return Rect{98+44*int(i)/6,25+38*int(i),262,30};};
        const Rect help{142,302,262,44};
        for(unsigned i=0;i<layout.count;++i)draw(plate_art,row(i));
        draw(plate_art,help);draw(selection_art,row(selected),true);
        for(unsigned i=0;i<layout.count;++i)draw(bezel_art,row(i));
        draw(help_art,help);++help_frames;
        const bool adjust=v.section!=menu::Section::controls && !ld64(h+24) && !v.preview && !v.recovery &&
            selected+1u<layout.count && layout.actions[selected]!=menu::Command::apply &&
            menu::adjustment_command(layout.actions[selected]) && menu::setting_enabled(layout.actions[selected],v.fullscreen);
        if(adjust) {
            const auto r=row(selected);const auto sprite=b.pc_skin[arrow_art];
            for(bool right:{false,true}) {
                const int x=right?r.x+r.width+4:r.x-20;
                chrome_reference.push_back({sprite,{(1728+179+x)*16,(1824+52+r.y+5)*16,16*16,20*16},
                    right?SpriteMode::mirrored:SpriteMode::ordinary,true});
            }
        }
        ++chrome_lists;
    }
    chrome_reference_active=false;
    if(root)root_chrome(actual);
    else compare_chrome(actual,chrome_reference);
    chrome_records+=actual.size();
}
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
    // Tests opening PC Settings with Up wrap through one extra action
    // during the campaign, but the Title Options selector is unchanged.
    const bool wrap_past_exit=enabled && !title && !frames.empty() &&
        frames.front().buttons==16 && frames.front().selected==6;
    if(wrap_past_exit)frames.insert(frames.begin(),{16,7});
    struct RestoreScript {bool inserted;~RestoreScript(){if(inserted)frames.erase(frames.begin());}} restore{wrap_past_exit};
    frame = 0; expected_page = enabled;resumed_source=false;
    root_reference_ready=false;root_actual.clear();root_values.clear();root_value_index=0;
    menu::host_reset();
    if (enabled) menu::host_publish(host_view());
    Cpu c{}; c.budget = bounded_budget ? 64 : 1000000;
    allow_preemption = bounded_budget;
    c.r[29].sd[0] = 0x01800000; c.r[28].sd[0] = at1_system_page_binding.global_pointer;
    c.r[31].sd[0] = title ? at1_system_page_binding.title_wrapper_caller : at1_system_page_binding.wrapper_caller;
    if(title)seed_title_origin(c.r[29].w[0]);
    c.r[16].d[0] = 0x1234567890ull; c.r[17].d[0] = 0xabcdef0123ull; c.r[18].d[0] = 0x5678;
    const auto before = c;
    st32(draw_context + 100, 0);
    st8(at1_system_page_binding.fade, 128);
    gen::unit_0073(c, 204, 0);
    // Controlled scheduler only: resume the genuine generated label/entry and
    // real return chain. Original loop boundaries, Cpu/RAM and frame ownership
    // are not replaced with a semantic selector model.
    for (unsigned resumes = 0; c.pc != before.r[31].w[0]; ++resumes) {
        check(resumes < 10000, "translated lifecycle failed to resume");
        if (c.pc & kUnwind) { c.pc &= ~kUnwind; c.budget = bounded_budget ? 64 : 1000000; }
        resumed_source=true;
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
        const bool volume_only=argc==4 && std::string_view(argv[3])=="--volume-only";
        check(argc == 3 || volume_only, "ELF and owned settings path required");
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
        for (unsigned kind = 0; kind < 4; ++kind) {
            ps2::Cpu c{};
            c.r[29].sd[0] = 0x01800000; c.r[28].sd[0] = b.global_pointer;
            c.r[31].sd[0] = b.wrapper_caller;
            if (kind == 0) ++c.r[28].d[0];
            if (kind == 1) ++c.r[31].d[0];
            if (kind == 2) ++c.r[29].d[0];
            if (kind == 3) c.r[29].sd[0] = b.stack_floor;

            const auto before = c;
            const std::vector<std::uint8_t> ram(ps2::g_ram, ps2::g_ram + ps2::kRamSize);
            menu::reserve_page(c, b);
            check(!std::memcmp(&before, &c, sizeof c), "reserve refusal mutated Cpu");
            check(std::equal(ram.begin(), ram.end(), ps2::g_ram), "reserve refusal mutated RAM");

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
        at1::native_ui::install(fixture_canvas, fixture_raster);
        menu::chrome_submitter=fixture_chrome;
        frames = {{16384, 0}}; wrapper(false);
        check(!saw_pc_entry && requests == 0, "unpublished backend installed a page");
        if (volume_only) {
            // Original active-slot state: one BGM handle and one inactive slot.
            ps2::st32(0x00a7eb80, 1); ps2::st32(0x00a7eb90, unsigned(-1));
            ps2::st32(0x00c40720, 0x00c40900);
            ps2::st32(0x00c40734, 1);
            ps2::st32(0x00c40740, unsigned(-1));
            const auto check_edits = [&](bool title, int bgm_before, int se_before, int bgm_after, int se_after) {
                ps2::st8(b.settings+3, se_before); ps2::st8(b.settings+4, bgm_before);
                volume_commits.clear();
                const unsigned bgm_button=bgm_after>bgm_before?32:128;
                const unsigned se_button=se_after>se_before?32:128;
                frames={{64,1},{64,2},{64,3},{bgm_button,3},{64,4},{se_button,4},{16384,4}};
                wrapper(true,false,title);
                check(ps2::ld8(b.settings+3)==se_after && ps2::ld8(b.settings+4)==bgm_after && requests==0,
                      "original volume edits escaped their settings bytes or entered PC settings");
                check(volume_commits.size()>=2, "original volume edit did not publish");
                const auto &bgm=volume_commits[volume_commits.size()-2];
                const auto &se=volume_commits.back();
                check(bgm.input_frame==3 && se.input_frame==5, "volume did not apply on the edit frame");
                const int bgm_gain=bgm_after*125/100;
                check(bgm.rpc_count==12 && se.rpc_count==12 && bgm.groups[0]==bgm_gain && se.groups[0]==bgm_gain,
                      "BGM gain did not reach its original synth group");
                for(unsigned i=1;i<12;++i) {
                    const auto scale=i<4?125:256;
                    check(bgm.groups[i]==se_before*scale/100 && se.groups[i]==se_after*scale/100,
                          "SE gain did not reach its 11 original groups independently of BGM");
                }
                check(bgm.cri.size()==1 && bgm.cri.front().first==0x00c40900 && bgm.cri==se.cri,
                      "active ADX BGM handle bypassed the original SetOutVol producer or followed SE");
                return bgm.cri.front().second;
            };
            const int low=check_edits(false,1,70,2,69);
            const int mute=check_edits(false,1,1,0,0);
            const int full=check_edits(true,99,99,100,100);
            check(mute==-960 && mute<low && low<full && full<=0,
                  "original ADX mute, low and full gain ordering changed");
            std::cout << "Original BGM and SE dispatch independently to the synth RPC and active ADX handle\n";
            return 0;
        }
        settings.path = argv[2]; settings.current.fps = 60; settings.draft = settings.current;
        at1_player_settings::atomic_ini(settings.path, at1_player_settings::video_patch(settings.current));
        frames = {{16,6},{8192,0},{0,0},{8192,0},{0,0},{64,1},{64,2},{64,3}};
        for (int i = 0; i < 6; ++i) { frames.push_back({32,3}); frames.push_back({0,3}); }
        frames.insert(frames.end(), {{64,4},
            {8192,4},{0,4,true}, // actual preview rolled back by focus-loss tick
            {16,3}});
        // Rollback resets the real draft to current=60; reauthor 240 rather
        // than incorrectly assuming that rejected preview values persisted.
        for (int i = 0; i < 6; ++i) { frames.push_back({32,3}); frames.push_back({0,3}); }
        frames.insert(frames.end(), {{64,4},
            {8192,4},{0,4},{8192,4},{0,4}, // preview again then keep/save
            {16384,4},{0,0},{16384,0},{0,6}, // Screen -> PC -> to original parent
            {8192,0},{0,0},{16384,0},{0,6}, // reopen and cancel child
            {16384,6}}); // original parent cancel => original cleanup and return
        const char cold_name[]="res/TIM/config/AT_CONFIG_MOJI.tm2";
        ps2::copy_to_ram(cold_config_descriptor+40,cold_name,sizeof cold_name);
        ps2::st16(cold_config_descriptor+82,0);
        menu::chrome_cold_descriptor=+[](unsigned index)->unsigned {
            return index==107 && ps2::ld16(cold_config_descriptor+82)!=1 ? cold_config_descriptor : 0;
        };
        wrapper(true);
        check(cold_config_loads==1,"native System did not call the cold loader exactly once");
        check(saw_pc_entry && saw_pc_title && pc_entry_plates && native_canvases>30,
              "native System entry or child captions were not published");
        check(begins == 2 && cancels == 2 && applied == 2 && keeps == 1 && focus_rollbacks == 1,
              "transaction lifecycle incomplete");
        check(rates == std::set<int>({90,120,144,165,200,240}), "presentation command domain lost");
        check(at1_player_settings::read_player(settings.path).at("fps_limit") == "240", "real settings backend did not save");
        // Execute the same original full lifecycle from the separately proven
        // title Options caller. No title action dispatcher or save loader runs.
        saw_pc_entry=saw_pc_title=false;
        frames={{16,6},{8192,0},{0,0},{16384,0},{0,6},{16384,6}};
        ps2::st16(cold_config_descriptor+82,0); // cold title after prior owner retirement
        wrapper(true,true,true);
        check(cold_config_loads==2,"title Options did not reload its retired atlas");
        menu::chrome_cold_descriptor=nullptr;
        check(saw_pc_entry&&saw_pc_title,"title Options lost PC child page");
        // Pending begin across reset is invalidated in the guest header and host
        // mailbox; the original parent is drawable/cancellable afterwards.
        frames = {{16,6},{8192,0},{0,6,false,true},{16384,6}};
        wrapper(true, true);
        check(ps2::preemptions>0,"bounded-budget lifecycle never yielded");
        check(resumed_pc_captions>0,"prepared PC captions were lost when actual list traversal crossed VBlank");
        diagnostic_note = "CRCLREIM00SP20\n\x1f\x7f\xff";
        expected_diagnostic_ink="CRCLREIM00SP20????";expected_note_wrap=false;
        frames = {{16,6},{8192,0},{0,0},{16384,0},{0,6},{16384,6}};
        wrapper(true);
        diagnostic_note.assign(95, 'W'); // full host buffer, visible cap30
        expected_diagnostic_ink.assign(30,'W');expected_note_wrap=true;
        wrapper(true);
        // Both views share the same source panel and two-line help well.
        // Overlong edits must not escape onto the background.
        for(bool wide:{false,true}) {
            widescreen=wide;
            for(unsigned count:{22u,23u,24u}) {
                const auto catalog=at1::pc_settings_text::Catalog::parse(
                    "AT1-PC-SETTINGS-LANG 1\nsettings.title = "+std::string(count,'W')+"\n",
                    at1::pc_settings::text_fields);
                check(catalog && !catalog->empty(),"editable PC heading");
                menu::host_set_pc_settings_text(*catalog);
                last_pc_heading.clear();
                wrapper(true);
                const bool fits=108+14*count<=432;
                check(last_pc_heading==(fits?std::u32string(count,U'W'):U"Настройки ПК"),
                      "PC heading did not fall back at the actual canvas edge");
            }
        }
        menu::host_set_pc_settings_text({});
        widescreen=false;
        // A live native receiver owns the source caption throughout the real
        // lifecycle. Its rejection terminates the draw before any text replay.
        diagnostic_note.assign(30, 'W');
        frames = {{16,6},{8192,0},{0,0},{16384,0},{0,6},{16384,6}};
        const auto prior_canvases=native_canvases;
        wrapper(true);
        check(native_canvases>prior_canvases,"native list did not submit its owned canvas");
        const auto reject_draw=[&] {
            const auto prior=native_canvases, attempts=native_attempts;
            reject_native=true;
            bool refused=false;
            try {wrapper(true);}
            catch(const std::runtime_error &error) {
                refused=std::string_view(error.what())=="owned native System text submission refused" ||
                        std::string_view(error.what())=="owned native System value submission refused";
                if(!refused)throw;
            }
            check(refused && native_canvases==prior && native_attempts==attempts+1,
                  "mandatory native refusal replayed or partially submitted System text");
            reject_native=false;
        };
        reject_draw();
        widescreen=true;reject_native=false;
        for(bool title : {false,true}) {
            const auto before=wide_child_canvases;
            wrapper(true,false,title);
            check(wide_child_canvases>before,"actual System/Title selector did not reach the native wide child");
        }
        reject_draw();
        diagnostic_note.clear(); reject_native=false; japanese=true;
        // An override of one Latin-captioned value must not translate the
        // other rows or dispatch even their unedited glyphs to the host font.
        const auto partial=at1::pc_settings_text::Catalog::parse(
            "AT1-PC-SETTINGS-LANG 1\ndisplay.resolution = Size: {width} x {height}\n",at1::pc_settings::text_fields);
        check(partial && !partial->empty(),"partial JP catalog");
        ps2::at1_system_menu::host_set_pc_settings_text(*partial);
        for(japanese_pages=0;japanese_pages<6;++japanese_pages) {
            widescreen = japanese_pages!=0;
            japanese_subpage=true;
            frames = {{16,6},{8192,0},{0,0},{16384,0},{0,6},{16384,6}};
            if(japanese_pages!=0)
                frames.insert(frames.begin()+4,{{0,0},{16384,0}});
            if (japanese_pages==1) {
                // Actual selector movement/down then left on the output FPS row.
                frames.insert(frames.begin()+3,{{64,1},{64,2},{64,3},{128,3},{0,3}});
                frames[8].selected=3;
            }
            if(japanese_pages==5) {
                frames.insert(frames.begin()+3,{{64,1},{64,2}});
                frames[5].selected=2;
            }
            if (japanese_pages!=5) wrapper(true,false,japanese_pages==1);
            else for (bool wide:{false,true}) {
                widescreen=wide;
                for (controls_page=0; controls_page<std::size(control_rows)/menu::HostView{}.key_rows.size(); ++controls_page) {
                    japanese_subpage=true;
                    const auto before=controls_canvases;
                    wrapper(true);
                    check(controls_canvases>before,"JP Controls page refused its canvas");
                }
            }
        }
        check(japanese_ink==63 && japanese_canvases>=6,"JP rendering did not reach all six settings views");
        check(japanese_fps_commands==1,"real Japanese selector did not emit an output-limit command");
        const auto mixed=at1::pc_settings_text::Catalog::parse(
            "AT1-PC-SETTINGS-LANG 1\ndisplay.resolution = Я: {width} x {height}\n",at1::pc_settings::text_fields);
        check(mixed && !mixed->empty(),"mixed JP catalog");
        ps2::at1_system_menu::host_set_pc_settings_text(*mixed);
        mixed_edit=true; japanese_pages=1; widescreen=false; japanese_subpage=true;
        frames={{16,6},{8192,0},{0,0},{16384,0},{0,0},{16384,0},{0,6},{16384,6}};
        wrapper(true);
        check(saw_mixed_ink,"edited Cyrillic setting never reached the Japanese page's submitted canvas");
        mixed_edit=false;
        ps2::at1_system_menu::host_set_pc_settings_text({});
        // The real selector must not submit an edit for left or confirm on the
        // read-only row, and both variants must use the retail JP glyph bank.
        settings.current.fullscreen=true;
        for(bool drawable:{false,true}) {
            japanese_pages=1;japanese_subpage=true;desktop_drawable=drawable;widescreen=drawable;
            const auto before=japanese_canvases, sent=requests;
            frames={{16,6},{8192,0},{0,0},{128,0},{0,0},{8192,0},{0,0},{16384,0},{0,0},{16384,0},{0,6},{16384,6}};
            wrapper(true,false,drawable);
            check(japanese_canvases>before && requests==sent+3,"fullscreen row refused its canvas or submitted a resize");
        }
        mixed_device=true;
        for(bool jp:{false,true})for(bool high:{false,true})for(bool wide:{false,true}) {
            japanese=jp;high_device=high;widescreen=wide;
            japanese_pages=3;japanese_subpage=true;saw_device=false;
            frames={{16,6},{8192,0},{0,0},{16384,0},{0,0},{16384,0},{0,6},{16384,6}};
            wrapper(true);
            check(saw_device,"named audio device lost authenticated Japanese glyph");
        }
        mixed_device=false; high_device=false;
        japanese=false;
        widescreen=false;
        {
            desktop_input::HostEnvironment env{};
            env.published=env.focused=true;env.viewport_revision=1;
            desktop_input::pointer_bridge().publish_environment(env);
            for(bool jp:{false,true}) {
                japanese=jp;
                saw_exit_label=saw_exit_confirmation=false;
                frames={{16,7},{8192,7},{0,7},{16384,7},{0,7},{16384,7}};
                wrapper(true);
                check(!exit_requests && saw_exit_label && saw_exit_confirmation,
                      jp?"Japanese exit label or warning was not rendered":"Russian exit label or warning was not rendered");
            }
            japanese=false;
            exit_receipt_probe=true;
            for(bool wide:{false,true}) {
                widescreen=env.widescreen=wide;
                desktop_input::pointer_bridge().publish_environment(env);
                const auto before=exit_requests;
                frames={{16,7},{8192,7},{0,7},{8192,7},{0,7},{16384,7},{0,7},{16384,7}};
                show_exit_warning=false;
                wrapper(true);
                check(exit_requests==before,"unpresented warning admitted a quit request");
                show_exit_warning=true;
                exit_viewport_changes=true;
                wrapper(true);
                check(exit_requests==before,"a warning shown in a previous viewport admitted a quit request");
                exit_viewport_changes=false;
                env=desktop_input::pointer_bridge().source_environment();
                frames={{16,7},{8192,7},{0,7},{8192,7},{0,7},{16384,7}};
                wrapper(true);
                check(exit_requests==before+1,"presented warning did not admit exactly one quit request");
            }
            exit_receipt_probe=false;
            saw_exit_label=saw_exit_confirmation=false;
            frames={{16,6},{16384,6}};
            wrapper(true,false,true);
            check(!saw_exit_label && !saw_exit_confirmation,"Title Options acquired a campaign-only quit row");
            desktop_input::pointer_bridge().publish_environment({});
        }
        at1::native_ui::install(nullptr, nullptr);
        check(std::equal(original_font.begin(), original_font.end(), ps2::g_ram + font),
              "original FontList/bitmap bank was modified");
        check(std::equal(original.begin(), original.end(), ps2::g_ram + b.widgets), "original template was modified");
        check(chrome_lists > 30 && chrome_records>chrome_lists*60 && help_frames==chrome_lists,
              "incomplete retail chrome traversal");
        check(root_lists>10 && root_records>root_lists*80 && root_value_canvases==root_lists*3,
              "incomplete original root paint/value traversal");
        std::cout << "{\"actual_selector_and_widget_consumers\":true,\"original_stack_restored\":true,"
                     "\"original_template_unchanged\":true,\"game_launched\":false,\"host_requests\":" << requests
                  << ",\"draws\":" << draws
                  << ",\"retail_chrome_lists\":" << chrome_lists << ",\"retail_chrome_records\":" << chrome_records
                  << ",\"sound_help_frames\":" << help_frames
                  << ",\"root_lists\":" << root_lists << ",\"root_records\":" << root_records
                  << ",\"root_value_canvases\":" << root_value_canvases

                  << ",\"original_font_unchanged\":true,\"native_glyph_pixels\":14,\"line_glyph_limit\":30"
                  << ",\"native_canvases\":" << native_canvases << ",\"wide_child_canvases\":" << wide_child_canvases << ",\"native_attempts\":" << native_attempts
                  << ",\"japanese_views\":" << std::popcount(japanese_ink) << ",\"japanese_native_canvases\":" << japanese_canvases
                  << ",\"reserve_refusals\":21,\"title_options_lifecycle\":true,\"reset_cases\":1,\"actual_preemptions\":" << ps2::preemptions << ",\"resumed_pc_captions\":" << resumed_pc_captions << "}\n";
    } catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 1; }
}

