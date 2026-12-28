"""Production sources linked by the Items desktop coordinator/kernel fixtures."""
import os
from pathlib import Path
import shlex
import subprocess
from tempfile import TemporaryDirectory

from items_list_sources import original_list_bodies, part, wrap

from native_fixture_build import build_fixture, compile_objects, core_includes, SANITIZERS
from native_input_link_profiles import PC_DESKTOP_LINK_MODULES

_ROOT = Path(__file__).resolve().parents[1]
_NATIVE = _ROOT / "native"
ITEMS_KERNEL_INCLUDES = tuple(
    f"-I{path}" for path in (_NATIVE, _ROOT / "tests", _ROOT / "upstream/runtime/runtime/include",
                             _ROOT / "upstream/runtime/runtime/src", _ROOT / "upstream/runtime/engine/include", _ROOT / "upstream/runtime/host", *core_includes())
)
ITEMS_KERNEL_SOURCES = tuple(_NATIVE / f'{name}.cpp' for name in PC_DESKTOP_LINK_MODULES)


KERNEL_FLAGS = ('-std=c++20', '-ffunction-sections', '-fdata-sections', '-pthread',
                *ITEMS_KERNEL_INCLUDES, f'-DAT1_KERNEL_CPP="{_ROOT}/upstream/runtime/core/runtime/src/ee/kernel.cpp"')


def kernel_compiler():
    return shlex.split(os.environ.get('CXX', 'g++ -mavx2'))


def compile_flags(flags, sanitize):
    instrumentation = (flag for flag in SANITIZERS if flag != '-no-pie') if sanitize else ()
    return [*KERNEL_FLAGS, *flags, *instrumentation]


def build_kernel_fixture(source, binary, owners, flags, *, sanitize=False, compiler=None, jobs=2, link=()):
    sanitizer = SANITIZERS if sanitize else ()
    return build_fixture(binary, [source, *owners], compiler or kernel_compiler(),
                         compile_flags(flags, sanitize),
                         ['-Wl,--gc-sections', '-pthread', *sanitizer, *link], jobs=jobs)


def desktop_objects(directory, optimization, sanitize):
    """Build only the common sources, without driver-specific macros."""
    flags = compile_flags((optimization, '-g', '-Wno-attributes'), sanitize)
    return compile_objects(ITEMS_KERNEL_SOURCES, kernel_compiler(), flags, directory)


def run_items_kernel(source, elf, *, optimization='-O0', case_args=((),),
                     owners=ITEMS_KERNEL_SOURCES, sanitize=True, flags=(), sdl=False, link=()):
    libs = link
    if sdl:
        from sdl_host_build import sdl_flags
        cflags, sdl_libs = sdl_flags()
        libs = (*libs, *sdl_libs)
        flags = (*flags, *cflags)
        owners = (*owners, _ROOT / 'upstream/runtime/host/keymap.cpp')
    with TemporaryDirectory() as temporary:
        directory = Path(temporary)
        cpp, exe = directory / 'items.cpp', directory / 'items'
        cpp.write_text(source)
        build_kernel_fixture(cpp, exe, owners, [optimization, '-g', '-Wno-attributes', *flags],
                             sanitize=sanitize, jobs=2, link=libs)
        for args in case_args:
            subprocess.run([exe, elf, *args], check=True, timeout=60)


DESKTOP_PREAMBLE = '''#include "desktop_pointer.hpp"
#include "input/desktop/coordinator.hpp"
#include AT1_KERNEL_CPP
#include "ps2/generated.hpp"
#include <fstream>
#include <iostream>
#include <cstring>
#include <vector>
#include <thread>
#include "items_kernel_host.hpp"
'''


def selector_fixture(name: str) -> str:
    tests = _ROOT / "tests"
    support = (tests / "items_selector_support.hpp").read_text()
    return support + (tests / f"items_{name}_kernel_fixture.cpp").read_text()


def shop_coordinator_source(source, declarations):
    host = '#include "fixtures/ee_slice.hpp"'
    assert source.count(host) == 1, 'Shop fixture host boundary drift'
    head, body = source.split(host)
    row_draw = 'capture_ok=bridge.row_draw(ram(),{0x11715c,c.r[29].w[0],c.r[21].w[0]});'
    assert body.count(row_draw) == 1, 'Shop fixture draw seam drift'
    body = body.replace(row_draw, row_draw + 'co.items_target_observe(c,0x11715c,ram());')
    return head + '''#include "ps2/generated.hpp"
#include "items_kernel_host.hpp"
#include <iostream>
#include <fstream>
#include <vector>
using namespace ps2;
using ee_fixture::check;
namespace dp=ps2::at1_desktop_pointer;
auto &co=dp::session();
auto &transport=desktop_input::pointer_bridge();
''' + declarations + '\n' + body


def bind_selector_cancel(source):
    operand = 'ld32((c.r[15].w[0] - 5584u))'
    read = f'    set32(c.r[15], {operand});\n    c.r[15].d[0] = c.r[15].d[0] & 16384ull;'
    assert source.count(read) == 1, 'Expected one cancel read before the selector mask'
    bound = ('ps2::at1_desktop_pointer::session().selector_pressed('
             'c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30),true)')
    return source.replace(read, read.replace(operand, bound))


def desktop_list_bodies(elf, raw, *, cancel=False):
    bodies = original_list_bodies(elf, raw)
    coordinator = 'ps2::at1_desktop_pointer::session()'
    observe = coordinator + '.recipe_observe(c,ps2::at1_recipe_pointer::Seam::'
    read = ',std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30))'
    patches = {
        ' check(bridge.row_draw(ram(),{0x117e68,c.r[29].w[0],c.r[21].w[0]}),"post-render row capture");':
            observe + 'row_rendered,ram());',
        ' check(bridge.finish_draw(ram(),{0x142704,c.r[17].w[0],c.r[29].w[0]},snapshot),"finish original list render");':
            observe + 'list_rendered,ram());',
        'L_00142338:\n': 'L_00142338:\n' + observe + 'list_begin,ram());\n',
        'L_002C4CA8:\n': 'L_002C4CA8:\n' + coordinator + '.items_observe(c,0x2c4ca8,ram());\n',
        'set32(c.r[15],fixture_operand);': f'set32(c.r[15],{coordinator}.selector_pressed(c{read});',
    }
    for before, after in patches.items():
        assert bodies.count(before) == 1, f'Items fixture seam drift: {before}'
        bodies = bodies.replace(before, after)
    return bind_selector_cancel(bodies) if cancel else bodies


def desktop_items_source(tail, bodies, *, endpoints=None, wide=False):
    tests = _ROOT / 'tests'
    if endpoints is None:
        endpoints = (tests / 'items_source_endpoints.hpp').read_text()
    support = '#include "input/items_list_state.hpp"\n'
    includes = DESKTOP_PREAMBLE
    if wide:
        includes = '#include "at1_battle_hud.hpp"\n#include "at1_widescreen.hpp"\n' + includes
    return controlled_geometry(includes + support + endpoints + bodies + tail,
                               wide_geometry='true' if wide else 'false')


def run_items_selector(name, desktop_kernel):
    elf, raw = (Path(os.environ[key]) for key in ('AT1_ELF', 'AT1_SYSTEM_MENU_GENERATED'))
    bodies = desktop_list_bodies(elf, raw)
    mover = (raw / 'unit_0007.cpp').read_text()
    bodies += wrap('category_move_native', part(mover, 0x11efbc, 0x11f238))
    tail = selector_fixture(name)
    desktop_kernel(desktop_items_source(tail, bodies), elf, optimized=True)


def controlled_geometry(source: str, *, wide_geometry: str = "false") -> str:
    """Keep the existing extracted-AOT fixture's renderer boundary explicit.

    These fixtures execute the native draw/capture/selector bodies but stop at
    renderer endpoints. The controlled image uses only the real Coordinator's
    immutable Source, published by that draw, never a reconstructed action map.
    Actual packet emission, recording/rejection, clipping and retained native
    colors are covered by native_hud_source and the real Vulkan fixture.
    """
    source = source.replace("co.on_frame_submitted(",
                            "fixture_render::submitted<[] { return " + wide_geometry + "; }>(co,")
    source = source.replace("co.on_frame_presented(", "fixture_render::presented(co,")
    return r'''
#include "desktop_pointer.hpp"
#include "input/desktop/coordinator.hpp"
namespace fixture_render {
namespace pg=at1::presented_geometry;
inline bool renderer_geometry=true; // explicit missing/partial-image fault
struct Image {
    std::uint64_t frame{};
    desktop_input::GeometryReceipt geometry;
};
inline std::array<Image,4> images;
template<auto WideGeometry>
void submitted(ps2::at1_desktop_pointer::Coordinator &co,
               std::span<const std::uint8_t> ram,std::uint64_t frame,bool aspect=true) {
    const auto environment=desktop_input::pointer_bridge().environment();
    const bool recorded=renderer_geometry && (!environment.widescreen || WideGeometry());
    const float scale=environment.widescreen ? at1::camera::active_x_scale() : 1.f;
    // The original fixture deliberately stops at the template renderer. One
    // controlled invocation supplies its missing packet boundary, if needed.
    if(pg::active.identity.source==frame && !pg::parts)pg::issue();
    co.on_frame_submitted(ram,frame,aspect);
    auto &image=images[frame%images.size()];image={frame,{}};
    const auto source=at1::hud_source::seal_roster(frame).pointer;
    if(!recorded || !source)return;
    pg::Roster roster;
    for(unsigned i=0;i<source->parts;++i)
        roster.accept(frame,source->ticket.identity.serial,source->ticket.packet_epoch,i);
    if(roster.complete(*source))image.geometry=pg::project(source,frame,scale);
}
bool presented(ps2::at1_desktop_pointer::Coordinator &co,std::uint64_t frame,
               bool success,bool aspect=true) {
    const auto &image=images[frame%images.size()];
    const auto geometry=image.frame==frame ? image.geometry : desktop_input::GeometryReceipt{};
    if(success)desktop_input::pointer_bridge().shown_scene(0,frame,{},geometry);
    return co.on_frame_presented(frame,success,aspect,0,geometry);
}
}
''' + source


WIDE_LIST_EXTRAS = (
    _NATIVE / "at1_text_overlay.cpp",
    _NATIVE / "at1_texture_labels.cpp",
)


WIDE_LIST_KERNEL_SOURCES = ITEMS_KERNEL_SOURCES + WIDE_LIST_EXTRAS


def wide_list_producers(raw: Path, elf: Path) -> str:
    """Extract the cap, fill and strip writers used by the displayed list."""
    import instrument_screen_ui_units as screen
    from ui_source_oracle import wide_features

    files, composed = wide_features(raw=raw, elf=elf, texture_readiness=True)
    name = "unit_0005.cpp"
    retail = elf.read_bytes()
    sprites = screen.instrument_unit(name, composed[name].decode("ascii"), retail)
    strip = files["unit_0008.cpp"].decode("ascii")

    # The list harness has no caption catalogue or System Menu page. Their real
    # observers still run at the completed screen draw, with empty bindings.
    source = r'''
#include "at1_ui_screen.hpp"
#include "at1_texture_labels.hpp"
#include "at1_text_overlay.hpp"
namespace {
constexpr ps2::at1_texture_labels::Binding at1_texture_label_binding{};
constexpr ps2::at1_system_menu::PageBinding at1_system_page_binding{};
bool accept_list_sprite(ps2::Cpu &, const ps2::screen_source::Draw &draw) {
    return draw.count == 2 && !draw.material_only &&
           draw.topology == ps2::scene_source::WorldTopology::rectangle;
}
struct ListScreenSink {
    ps2::screen_source::Submit previous = ps2::screen_source::submit.exchange(accept_list_sprite);
    ~ListScreenSink() { ps2::screen_source::submit.store(previous); }
};
}
'''
    for writer, unit, first, end in (
        ("caps", sprites, 0x1147E8, 0x114A28),
        ("fill", sprites, 0x114CCC, 0x114F44),
        ("strip", strip, 0x123BD8, 0x123F40),
    ):
        start = unit.index(f"L_{first:08X}:")
        finish = unit.index(f"L_{end:08X}:", start)
        source += f"void {writer}(Cpu &c, unsigned depth) {{\nListScreenSink sink;\n"
        source += unit[start:finish] + "}\n"
    return source
