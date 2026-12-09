"""Build the retail packet producers shared by the shop, preview and footer checks."""
import hashlib
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile

from shop_wide_slices import fixture_slices, numeric_fixture
from ui_source_oracle import assert_wide_screen_preserves_source

TESTS = Path(__file__).resolve().parent
ROOT = TESTS.parent
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_widescreen_units as wide


def pinned_unit(folder, unit, digest):
    source = (folder / f'unit_{unit}.cpp').read_text()
    assert hashlib.sha256(source.encode()).hexdigest() == digest, unit
    return source


def section(source, first, last):
    return source[source.index(f'L_{first:08X}:'):source.index(f'L_{last:08X}:')]


def compile_and_run(source, elf, *, traced_widescreen=None, runtime_include=None, extra_runs=()):
    with tempfile.TemporaryDirectory() as temporary:
        directory = Path(temporary)
        cpp = directory / 'shop.cpp'
        exe = directory / 'shop'
        cpp.write_text(source)
        widescreen = ROOT / 'native/at1_widescreen.cpp'
        if traced_widescreen is not None:
            widescreen = directory / 'at1_widescreen.cpp'
            widescreen.write_text(traced_widescreen)
        flags = ['-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections']
        if os.environ.get('AT1_SYSTEM_MENU_SANITIZE') == '1':
            flags.extend(['-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie'])
        subprocess.run([
            *shlex.split(os.environ.get('CXX', 'g++ -mavx2')), '-std=c++20', '-O1', '-g',
            '-Wno-attributes', *flags, '-I', TESTS, '-I', ROOT / 'native',
            '-I', runtime_include or ROOT / 'upstream/runtime/runtime/include', '-I', ROOT / 'upstream/runtime/engine/include',
            cpp, widescreen, '-o', exe,
        ], check=True)
        failures = []
        for arguments in ((), *extra_runs):
            result = subprocess.run([exe, elf, *arguments])
            if result.returncode:
                failures.append((arguments, result.returncode))
        assert not failures, f'packet scenarios failed: {failures}'



def packet_units():
    folder = Path(os.environ['AT1_WIDE_GENERATED'])
    elf = Path(os.environ['AT1_ELF'])
    wide.elf_binding(elf)
    original = {name: (folder / name).read_bytes() for name in wide.COMPOSITION_UNITS}
    projected, _ = wide.composition_transform(original, True)
    return folder, elf, original, projected


def run_numbers(template, *, extra_runs=()):
    folder, elf, _, projected = packet_units()
    units = {name: projected[f'unit_{name}.cpp'].decode() for name in ('0005', '0006')}
    units['0004'] = pinned_unit(folder, '0004', 'a599c27afd01a5eabc99716e2e11cf49e3d927c10f35266489c8acfcec498909')
    units['00B4'] = pinned_unit(folder, '00B4', 'c330d5456447c87b476a921c1f414b0621e85962a388469b89bc257b5b1ae4ad')
    units['00B5'] = pinned_unit(folder, '00B5', 'ecd4d07c5c8a01d3bd717ef708cbc3f2bd7f4d648d975c25a66d86ecf9fe6d03')
    functions = (
        ('rounding', '00B4', 0x3d25e8, 0x3d2680), ('decompose', '00B5', 0x3d4950, 0x3d49a8),
        ('fontindex', '0004', 0x112afc, 0x112b9c), ('setup', '0006', 0x1199e4, 0x119a54),
        ('wrap', '0006', 0x119a54, 0x119a94), ('glyphs', '0006', 0x119a94, 0x11a22c),
        ('width', '0006', 0x11a22c, 0x11a248), ('width_inner', '0006', 0x11a248, 0x11a3e0),
        ('right', '0006', 0x11a870, 0x11a91c), ('center', '0006', 0x11a7b8, 0x11a870),
        ('draw', '0006', 0x11b958, 0x11baf0), ('token', '0006', 0x11b90c, 0x11b958),
        ('character', '0006', 0x11b744, 0x11b8f0), ('setfont', '0004', 0x113700, 0x113758),
        ('setscale', '0004', 0x113758, 0x113764), ('setcolor', '0004', 0x113764, 0x113784),
        ('descriptor', '0005', 0x117648, 0x117a78),
    )
    bodies = []
    for name, unit, first, last in functions:
        body = section(units[unit], first, last)
        if name == 'descriptor':
            body = 'if(ld16(c.r[21].w[0]+12)==21)goto L_00117864;\n' + body
        labels = re.findall(r'^(L_[A-F0-9]+):', body, re.M)
        cases = ''.join(f'case 0x{label[2:]}:goto {label};' for label in labels)
        body = re.sub(r'if \(t - 0x[0-9A-F]+u < 16384u\).*?\[\[clang::musttail\]\] return dispatch\(c, 0u, depth\);',
                      'switch(t){' + cases + 'default:throw std::runtime_error("local dispatch");}', body)
        bodies.append(f'void {name}(Cpu&c,unsigned depth){{\n{body}}}\n')
    compile_and_run(numeric_fixture(TESTS / template, ''.join(bodies)), elf, extra_runs=extra_runs)


def panel_producers():
    folder, elf, original, projected = packet_units()
    for name in ('unit_0005.cpp', 'unit_0006.cpp'):
        assert_wide_screen_preserves_source(name,original[name].decode(),projected[name].decode(),wide)
    s4 = pinned_unit(folder, '0004', 'a599c27afd01a5eabc99716e2e11cf49e3d927c10f35266489c8acfcec498909')
    s7 = pinned_unit(folder, '0007', '18d9161be631d24d2bd5c30e5f4937ea8fecb7ace482be49b85b33bfdc1b1ce6')
    s5 = projected['unit_0005.cpp'].decode()
    s8 = projected['unit_0008.cpp'].decode()
    arrow = s4[s4.index('L_00113E98:'):].rsplit('\n}', 2)[0]
    for entry, pc in ((19, 0x114720), (13, 0x11449c), (3, 0x114010), (2, 0x114004)):
        arrow = arrow.replace(f'[[clang::musttail]] return unit_0005(c, {entry}u, depth);', f'goto L_{pc:08X};')
    frame = s7[s7.index('L_0011FDD0:'):].rsplit('\n}', 2)[0]
    for entry, label in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', s8):
        frame = frame.replace(f'[[clang::musttail]] return unit_0008(c, {entry}u, depth);', f'goto {label};')
    producers = {'arrow': arrow + section(s5, 0x114000, 0x114764),
                 'frame': frame + section(s8, 0x120000, 0x120f24)}
    for name, unit, first, last in (
        ('caps', s5, 0x1147e8, 0x114a28), ('sprite_wrapper', s5, 0x114a28, 0x114a90),
        ('fill', s5, 0x114ccc, 0x114f44), ('fill_wrapper', s5, 0x1158f0, 0x115948),
        ('strip', s8, 0x123bd8, 0x123f40), ('rotate_x', s4, 0x113784, 0x1137bc),
        ('rotate_y', s4, 0x1137bc, 0x1137f4), ('scaled_sprite', s5, 0x115a28, 0x115cbc),
        ('strip_init', s8, 0x123b90, 0x123bd8), ('frame_init', s7, 0x11fbf0, 0x11fc64),
    ):
        producers[name] = section(unit, first, last)
    return elf, original, projected, producers


def run_panels(template, *, party=False, extra_runs=()):
    elf, original, projected, producers = panel_producers()
    s5 = projected['unit_0005.cpp'].decode()
    cached = section(projected['unit_000C.cpp'].decode(), 0x131c2c, 0x131f14)
    restored = cached
    for offset in (72, 88):
        store = f'    st64((c.r[12].w[0] + {offset}u), c.r[14].d[0]);\n'
        restored = restored.replace(store + '    (void)ps2::at1_widescreen::session().text_xyz(c.r[14].d[0]);\n', store, 1)
    assert restored == section(original['unit_000C.cpp'].decode(), 0x131c2c, 0x131f14)
    producers['cached_text'] = cached
    prologue = section(s5, 0x116588, 0x116608).split('    c.r[15].sd[0] = static_cast<std::int32_t>(0x00A80000u);')[0]
    if party:
        producers['geometry'] = prologue + 'goto L_0011700C;\n' + section(s5, 0x11700c, 0x11715c) + 'c.pc=0x11715c; return;\n'
    else:
        producers['geometry'] = (prologue + 'if(ld16(c.r[21].w[0]+12)==11)goto L_00116D20;goto L_0011700C;\n'
                                 + section(s5, 0x116d20, 0x11715c) + 'c.pc=0x11715c; return;\n')
        producers['geometry_strip'] = prologue + 'goto L_00117DEC;\n' + section(s5, 0x117dec, 0x117e68) + 'c.pc=0x117e68;return;\n'
    bodies = ''.join(f'void {name}(Cpu &c,unsigned depth){{\n{body}}}\n' for name, body in producers.items())
    source = (TESTS / template).read_text().replace('// PRODUCERS', fixture_slices(bodies))
    compile_and_run(source, elf, extra_runs=extra_runs)
