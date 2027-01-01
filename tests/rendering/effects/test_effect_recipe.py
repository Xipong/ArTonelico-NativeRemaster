"""Packet-free wave recipes and private retail AOT comparison."""
from hashlib import sha256
import os
import re
import subprocess

import pytest

from native_fixture_build import WARNINGS, compile_objects, core_includes
from rendering.effects.effect_cpu_fixture import ENGINE, HERE, ROOT, RUNTIME, author_program, effect_inputs, run_native


def recipe_compile_flags():
    return [os.environ.get('AT1_EFFECT_TRACE_CXX', os.environ.get('CXX', 'clang++')),
            '-std=c++20', '-iquote', HERE, '-O1', '-UNDEBUG', '-ffp-contract=off',
            '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
            '-I', ENGINE/'include', '-I', RUNTIME, '-I', ROOT/'native',
            '-I', HERE, *('-I' + str(path) for path in core_includes())]


@pytest.fixture(scope='module')
def recipe_objects(tmp_path_factory):
    # The AT1_RECIPE_* defines and generated AOT includes belong to the
    # harness translation unit. Every variant links these same native owners.
    output = tmp_path_factory.mktemp('recipe-objects')
    sources = (ENGINE/'effect_projection.cpp', ENGINE.parent / 'core/engine/effect_wave.cpp',
               ENGINE.parent / 'core/engine/hse_geometry.cpp', ENGINE.parent/'runtime/src/at1_native_effect_assets.cpp')

    compiler, *flags = recipe_compile_flags()
    return compile_objects(sources, [compiler], [*flags, *WARNINGS], output, jobs=2, compile_timeout=90)


def run(tmp_path, recipe_objects, *flags, args=()):
    binary = tmp_path / 'effect_recipe'
    objects = recipe_objects[:3]
    if '-DAT1_RECIPE_RETAIL' in flags and {'-DAT1_RECIPE_MODE5', '-DAT1_RECIPE_WAVE_FAMILY', '-DAT1_RECIPE_PLAIN'}.intersection(flags):
        objects = recipe_objects
    subprocess.run([*recipe_compile_flags(), '-I', tmp_path, *flags,
                    HERE / 'effect_recipe_cpu.cpp', *objects, '-o', binary],
                   check=True, timeout=90)
    run_native(binary, *args, timeout=20)


def test_mode17_recipe(tmp_path, recipe_objects):
    run(tmp_path, recipe_objects, *WARNINGS)


def test_mode17_recipe_retail(tmp_path, recipe_objects):
    elf = prepare_mode17_retail(tmp_path)
    run(tmp_path, recipe_objects, '-DAT1_RECIPE_RETAIL', args=(elf,))


def test_wave_family_retail(tmp_path, recipe_objects):
    elf = prepare_mode17_retail(tmp_path, family=True)
    run(tmp_path, recipe_objects, '-DAT1_RECIPE_RETAIL', '-DAT1_RECIPE_WAVE_FAMILY', args=(elf,))


def test_mode5_recipe(tmp_path, recipe_objects):
    run(tmp_path, recipe_objects, *WARNINGS, '-DAT1_RECIPE_MODE5')


def test_mode5_recipe_retail(tmp_path, recipe_objects):
    elf = prepare_mode5_retail(tmp_path)
    run(tmp_path, recipe_objects, '-DAT1_RECIPE_RETAIL', '-DAT1_RECIPE_MODE5', args=(elf,))


def test_plain_recipe_retail(tmp_path, recipe_objects):
    elf = prepare_mode17_retail(tmp_path, plain=True)
    run(tmp_path, recipe_objects, '-DAT1_RECIPE_RETAIL', '-DAT1_RECIPE_PLAIN', args=(elf,))


def test_plain_cut_ownership(tmp_path):
    binary = author_program(
        'effect_plain_cut_cpu.cpp', includes=(RUNTIME, 'native', ENGINE / 'include'),
        flags=('-iquote', HERE, '-UNDEBUG', *WARNINGS),
    ).build(tmp_path / 'plain-cut-ownership')
    for trace, expected in (
        ('', []),
        ('48:48', ['[authored-writer-complete] frame=48 clear=0 hse=0 wave=0 resumes=1 receipt=541']),
    ):
        result = run_native(binary, timeout=20, environment={'AT1_RENDER_TAIL_TRACE': trace})
        assert [line for line in result.stderr.splitlines() if line.startswith('[authored-writer-complete]')] == expected


def test_pooled_hse_motion_retail(tmp_path, recipe_objects):
    elf, units = effect_inputs('HSE motion lifecycle requires pinned retail ELF/AOT')
    from instrument_authored_effect_units import body, plan
    _, transformed = plan(units, elf)
    cases = (
        ('spawn', '001D', 0x175168, 0x175250, 'unsigned depth'),
        ('retire', '001D', 0x175250, 0x175274, ''),
        ('actor_reset', '0009', 0x125c00, 0x125d38, ''),
        ('resource_reset', '000A', 0x12a508, 0x12a528, ''),
        ('effect_rebind', '001F', 0x17c788, 0x17c7b8, ''),
    )
    (tmp_path/'effect_hse_motion_aot.inc').write_text(''.join(
        f'static void {name}(Cpu &c{", " + extra if extra else ""}) {{\n' +
        body(transformed[f'unit_{unit}.cpp'][1].decode('ascii'), first, last) + '\n}\n'
        for name, unit, first, last, extra in cases), encoding='ascii')
    binary = tmp_path/'pooled-hse-motion'
    subprocess.run([
        *recipe_compile_flags(), '-Wall', '-Wextra', '-Werror', '-Wno-unused-label',
        '-I', tmp_path, HERE / 'effect_hse_motion_cpu.cpp',
        *recipe_objects, '-o', binary,
    ], check=True, timeout=90)
    run_native(binary, timeout=20)


def prepare_mode5_retail(tmp_path):
    return prepare_mode17_retail(tmp_path, mode=5)


def prepare_mode17_retail(tmp_path, *, family=False, mode=17, plain=False):
    elf, units = effect_inputs('wave source comparison requires fresh retail AOT in CI',
                                'requires private pinned JP ELF and original generated units')
    from rendering.effects.retail_author import authenticate_elf, transform_unit

    authenticate_elf(elf.read_bytes())

    def unit(n):
        path = units/f'unit_{n:04X}.cpp'
        return transform_unit(path.name, path.read_bytes()).decode('ascii')

    def body(source, lo, hi=None):
        first = source.index(f'\nL_{lo:08X}:\n')+1
        last = source.index(f'\nL_{hi:08X}:\n')+1 if hi else source.rindex('\n}\n\n}')+1
        return source[first:last]

    def emit(n, source, entries, blocks):
        if plain or mode==5 and n in (9,10):
            # These source helpers select their internal entries through the
            # actual retail jump table. Include every reachable sliced label,
            # rather than a hand-picked subset of the prior wave branches.
            labels=set(re.findall(r'^L_([0-9A-F]+):', ''.join(blocks), re.M))
            entries += [(int(slot),int(pc,16)) for slot,pc in
                        re.findall(r'case (\d+)u: goto L_([0-9A-F]+);',source) if pc in labels]
        cases = ''
        for pc in dict(entries).values():
            # Preserve the real dispatch mapping in the executable slice.
            match = re.search(rf'case (\d+)u: goto L_{pc:08X};', source)
            if match is None:
                raise ValueError(f'missing source entry {pc:08X}')
            cases += f'case {match.group(1)}: goto L_{pc:08X};'
        dispatch = 'dispatch_entry:' if any('goto dispatch_entry;' in b for b in blocks) else ''
        # No removed fallthrough may reach the next disjoint block.
        text = 'std::abort();\n'.join(blocks)
        return (f'void unit_{n:04X}(Cpu& c,unsigned entry,unsigned depth){{{dispatch}'
                f'switch(entry){{{cases}default: std::fprintf(stderr,"unexpected unit_{n:04X} slot %u, ra=%08x\\n",entry,c.r[31].w[0]); std::abort();}}\n{text}std::abort();}}\n')

    e, f, writer, hse_writer, projected = map(unit, (0x1E, 0x1F, 4, 9, 0x16))
    producer = (units/'unit_0015.cpp').read_text('ascii')
    projection_entry = body(producer, 0x157FC8)
    # Expanding the grouped save of r16, r17, r18, ra at sp+80..104 into
    # four st64 calls reproduces the previous projection slice byte for byte.
    assert sha256(projection_entry.encode('ascii')).hexdigest() == 'c018efce385a8f54c2d128b50f63d100ff09177d3871a3e64821b52dcbe10046'
    trace = (HERE / 'retail_effect_author_cpu.cpp').read_text('ascii')
    harness = trace[:trace.index('\nstatic void typed_test()')]
    hse_tail = ('L_00126410:\nL_00126EDC:\nL_00126EE0:\nL_00126EE4:\n'
                'for (unsigned i=16;i<=23;++i) c.r[i].d[0]=ld64(c.r[29].w[0]+48+8*(i-16));\n'
                'c.r[30].d[0]=ld64(c.r[29].w[0]+112); c.r[31].d[0]=ld64(c.r[29].w[0]+120);\n'
                'set32(c.r[29],c.r[29].w[0]+144); c.pc=c.r[31].w[0]; return;\n')
    dispatch_start, dispatch_end = (0x17f1a0,0x17f1b0) if mode==5 else (0x17f23c,0x17f254)
    extra, dispatcher, dispatch_entries = '', body(f,dispatch_start,dispatch_end)+'L_0017F270:\nc.pc=0x17f270; return;\n', []
    e_dispatch, e_dispatch_entries = '', []
    if family or plain:
        assert mode==17
        # Use the retail bounds check, jump-table lookup, unsigned subtype
        # branch, layout setter and dispatcher bracket; never select the
        # author's axis from the native classifier inside this oracle.
        dispatcher = body(f,0x17f0bc,0x17f2a4)
        dispatch_entries += [(183,0x17f0bc),(190,0x17f1b0),(193,0x17f21c)]
        e_dispatch = body(e,0x17995c,0x1799b0)
        e_dispatch_entries += [(209,0x17995c),(227,0x179d38)]
        extra = f[f.index('const std::uint16_t entries_001F'):f.index('\n};')+4]
        start = harness.index('static constexpr auto entries_001E=')
        end = harness.index('}();',start)+4
        harness = (harness[:start] + e[e.index('const std::uint16_t entries_001E'):e.index('\n};')+4] + harness[end:])
    if plain:
        # Keep the actual dispatcher and layered author, including their
        # writes and branch decisions. Source hooks only observe these calls.
        dispatch_entries += [(int(slot), int(pc, 16)) for slot, pc in
                             re.findall(r'case (\d+)u: goto L_([0-9A-F]+);', f)
                             if 0x17f0bc <= int(pc, 16) < 0x17f2a4]
        dispatch_entries.append((150, 0x17e110))
        dispatcher = body(f, 0x17e110, 0x17e5f0) + dispatcher
    wave = body(f,0x17c000,0x17c35c)
    actor_bodies = [body(hse_writer,0x126328,0x126410)+hse_tail]
    actor_projection = ''
    if mode==5:
        # Execute the direct projected HSE writer selected by the real type-0
        # mode-5 continuation. Read its packed vertices after the author runs.
        unit_9 = (units/'unit_0009.cpp').read_text('ascii')
        unit_a = (units/'unit_000A.cpp').read_bytes()
        assert sha256(unit_a).hexdigest() == '35effddd3255f02f42b4ff383ed1c7c1606b9e8a6e76b98542e465ba82c5ef3a'
        unit_a = unit_a.decode('ascii')
        actor = body(unit_9,0x127a0c).replace('L_00127A58:\n','L_00127A58:\n    collect_projected_hse();\n')
        actor = actor.replace('L_00127F08:\n','L_00127F08:\n    capture_projected_hse(c,2);\n')
        actor_bodies.append(actor)
        writers = body(unit_a,0x128000,0x1287d8)
        for pc in (0x128210,0x1285c0):
            label=f'L_{pc:08X}:\n'
            writers=writers.replace(label,label+'    capture_projected_hse(c,4);\n')
        actor_projection = emit(10,unit_a,[],[writers,body(unit_a,0x128f2c,0x12903c)])
        harness = harness.replace('#include "effect_source_slices.inc"',
            '#include "effect_mode5_projected_capture.inc"\n#include "effect_source_slices.inc"')
    (tmp_path/'effect_recipe_retail_harness.inc').write_text(harness, encoding='ascii')
    (tmp_path/'effect_source_slices.inc').write_text(extra+''.join([
        emit(4, writer, [(127,0x1119f0)]+([(145,0x111f58)] if plain else []),
             [body(writer,0x1119f0,0x111b00)]+([body(writer,0x111f58,0x1120b8)] if plain else [])),
        emit(0x1f, f, [(1,0x17c000),(2,0x17c044)]+
             ([(169,0x17ea7c),(188,0x17f1a0)] if mode==5 else [(160,0x17e5f0),(196,0x17f23c)])+dispatch_entries,
             [wave, body(f,0x17ea7c,0x17f050) if mode==5 else body(f,0x17e5f0,0x17ea7c),
              dispatcher]),
        emit(0x1e, e, [(210,0x1799b0),(229,0x179d5c),(315,0x17abd8),(342,0x17b1dc),(347,0x17b348),
                       (351,0x17b454),(354,0x17b6cc),(365,0x17bb2c),(374,0x17bf44)]+e_dispatch_entries,
             [e_dispatch+body(e,0x1799b0,0x179ea0),body(e,0x17abd8)]),
        emit(0x15, producer, [(258,0x157fc8)], [projection_entry]),
        emit(0x16, projected, [(1,0x158000),(25,0x15873c)]+([(8,0x15811c)] if plain else []),
             [body(projected,0x158000,0x1582e4 if plain else 0x15811c),body(projected,0x15873c,0x15884c)]),
        emit(9, hse_writer, [(146,0x126328)], actor_bodies), actor_projection,
    ]), encoding='ascii')
    return elf


def test_wave_author_finishes_before_graphics_across_yield(tmp_path):
    elf, generated = effect_inputs('wave admission requires pinned retail ELF/AOT')
    from instrument_authored_effect_units import authenticate_elf, body
    authenticate_elf(elf.read_bytes())
    original = (generated/'unit_001F.cpp').read_text('ascii')
    source = body(original,0x17e5f0,0x17e7ac)
    assert sha256(source.encode('ascii')).hexdigest() == '8f8feff6fec449e1b16dea35143d9c5b742907763d92f975c6d2aa95280879c2'
    (tmp_path/'hse_wave_prologue.inc').write_text(
        'void prologue(Cpu &c,unsigned depth=0) {\n'
        '    if(c.pc==0x17e64c)goto L_0017E64C;\n'
        '    goto L_0017E5F0;\n'+source+'}\n', encoding='ascii')
    binary = tmp_path/'hse-wave-admission'
    subprocess.run([*recipe_compile_flags(),'-Wall','-Wextra','-Werror','-Wno-unused-label',
                    '-I',tmp_path,HERE / 'hse_wave_admission_cpu.cpp','-o',binary],
                   check=True,timeout=60)
    run_native(binary, timeout=10)
