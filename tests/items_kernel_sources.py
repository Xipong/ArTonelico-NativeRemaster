"""Production sources linked by the Items desktop coordinator/kernel fixtures."""
import os
from pathlib import Path
import shlex

from native_fixture_build import build_fixture
from native_input_link_profiles import PC_DESKTOP_LINK_MODULES

_ROOT = Path(__file__).resolve().parents[1]
_NATIVE = _ROOT / "native"
ITEMS_KERNEL_INCLUDES = tuple(
    f"-I{path}" for path in (_NATIVE, _ROOT / "upstream/runtime/runtime/include",
                             _ROOT / "upstream/runtime/engine/include", _ROOT / "upstream/runtime/host")
)
ITEMS_KERNEL_SOURCES = tuple(_NATIVE / f'{name}.cpp' for name in PC_DESKTOP_LINK_MODULES)


def build_kernel_fixture(source, binary, owners, flags, *, sanitize=False, compiler=None):
    sanitizer = ['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie'] if sanitize else []
    common = ['-std=c++20', '-ffunction-sections', '-fdata-sections', '-pthread', '-I', _ROOT / 'tests',
              *ITEMS_KERNEL_INCLUDES, f'-DAT1_KERNEL_CPP="{_ROOT}/upstream/runtime/runtime/src/kernel.cpp"']
    return build_fixture(binary, [source, *owners], compiler or shlex.split(os.environ.get('CXX', 'g++ -mavx2')),
                         [*common, *flags, *sanitizer], ['-Wl,--gc-sections', '-pthread', *sanitizer])


def run_shop_desktop(source, elf, *, optimization='-O0', case_args=((),)):
    """Compile the complete pointer coordinator once, then start each case with fresh guest RAM."""
    import os
    import shlex
    import subprocess
    import tempfile

    with tempfile.TemporaryDirectory() as temporary:
        directory = Path(temporary)
        cpp, exe = directory / 'shop.cpp', directory / 'shop'
        cpp.write_text(source)
        subprocess.run([
            *shlex.split(os.environ.get('CXX', 'g++ -mavx2')), '-std=c++20', optimization, '-g',
            '-Wno-attributes', '-ffunction-sections', '-fdata-sections', '-fsanitize=address,undefined',
            '-fno-sanitize-recover=all', '-no-pie', '-pthread', *ITEMS_KERNEL_INCLUDES, '-I', _ROOT / 'tests',
            f'-DAT1_KERNEL_CPP="{_ROOT / "upstream/runtime/runtime/src/kernel.cpp"}"',
            cpp, *ITEMS_KERNEL_SOURCES, '-Wl,--gc-sections', '-o', exe,
        ], check=True, timeout=240)
        for args in case_args:
            subprocess.run([exe, elf, *args], check=True, timeout=30)


def selector_fixture(name: str) -> tuple[str, str]:
    tests = _ROOT / "tests"
    host = (tests / "items_kernel_host.hpp").read_text()
    support = (tests / "items_selector_support.hpp").read_text()
    return host, support + (tests / f"items_{name}_kernel_fixture.cpp").read_text()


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
#include "at1_desktop_pointer.hpp"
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


WIDE_LIST_KERNEL_SOURCES = ITEMS_KERNEL_SOURCES + (
    _NATIVE / "at1_text_overlay.cpp",
    _NATIVE / "at1_texture_labels.cpp",
)


def wide_list_producers(text_stage: Path, elf: Path) -> str:
    """Extract the cap, fill and strip writers used by the displayed list."""
    import instrument_screen_ui_units as screen
    import instrument_texture_residency_units as residency
    import instrument_widescreen_units as wide

    wide.elf_binding(elf)
    files = {name: (text_stage / name).read_bytes() for name in wide.COMPOSITION_UNITS}
    composed, _ = wide.composition_transform(files, True)
    name = "unit_0005.cpp"
    retail = elf.read_bytes()
    sprites = screen.instrument_unit(name, composed[name].decode("ascii"), retail)
    sprites = residency.instrument_unit(name, sprites, retail)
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
