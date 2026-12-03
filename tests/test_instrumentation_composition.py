"""Fresh exact-retail composition and a bounded CPU event-readiness witness."""
from __future__ import annotations
from concurrent.futures import ThreadPoolExecutor
import hashlib
import importlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile

import pytest
from retail_test_inputs import private_path

ROOT = Path(__file__).resolve().parents[1]


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def copy_verified_raw(aot, root, destination, command):
    """Consume the exact authenticated raw translation, not an existing cache."""
    old_command = aot['commands'][1]
    seed_name = 'bootstrap-entries.txt'
    expected_command = [*command[:-1], str(root)]
    expected_command[expected_command.index('--entries')+1] = str(root / seed_name)
    assert old_command == expected_command, 'raw AOT command drift'
    expected = aot['generated_sha256']
    assert sha(destination / seed_name) == expected[seed_name], 'raw AOT seed drift'
    actual = {p.name for p in root.iterdir() if p.is_file()}
    assert actual == expected.keys(), 'raw AOT inventory drift'
    for name, pinned in expected.items():
        source = root / name
        target = destination / name
        shutil.copy2(source, target)
        assert sha(target) == pinned, 'raw AOT content drift: ' + name


@pytest.fixture(scope='session')
def composed():
    if not os.environ.get('AGENT_OBJ_DIR') or not os.environ.get('AGENT_OUT_DIR'):
        pytest.fail('run through agent-storage; owned output required')
    elf = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
    if elf is None or not elf.is_file():
        pytest.skip('explicit retail AT1_ELF or AT1_PRIVATE_ROOT required')
    portable = os.environ.get('AT1_AOT_RECEIPT')
    if portable:
        receipt_path = Path(portable)
        aot = json.loads(receipt_path.read_text())
        assert aot['status'] == 'passed', 'portable AOT generation was not validated'
        for name, digest in aot['sources'].items():
            assert sha(ROOT / name) == digest, 'translator input changed: ' + name
        prior = {'translator': {'path': str(receipt_path.parent / 'eerecomp'),
                                'sha256': aot['eerecomp_sha256']},
                 'elf_sha256': aot['elf_sha256'], 'bootstrap_entries': aot['bootstrap_entries']}
    else:
        frozen = os.environ.get('AT1_COMPOSITION_BUILD_RECEIPT')
        if not frozen or not Path(frozen).is_file():
            pytest.skip('AT1_AOT_RECEIPT or AT1_COMPOSITION_BUILD_RECEIPT required')
        frozen = Path(frozen)
        prior = json.loads(frozen.read_text())
    translator = Path(prior['translator']['path'])
    if not translator.is_file():
        pytest.skip('proven existing translator unavailable')
    assert sha(translator) == prior['translator']['sha256']
    assert sha(elf) == prior['elf_sha256']
    sys.path.insert(0, str(ROOT/'tools'))
    build = importlib.import_module('build_windows')
    seeds = build.bootstrap_entries(elf)
    assert {name: hex(value) for name, value in seeds.items()} == prior['bootstrap_entries']
    modules = {mode: importlib.import_module(build.hook_script(mode).stem)
               for mode, _ in build.NATIVE_TRANSFORMS}
    stems = ('at1_text', 'at1_ui_text', 'at1_system_menu', 'at1_name_text', 'at1_input_prompts', 'at1_story_controls',
             'at1_texture_labels', 'at1_font', 'at1_fastboot', 'at1_widescreen', 'at1_pointer', 'at1_crafting_pointer',
             'at1_dialogue_pointer', 'at1_desktop_pointer', 'at1_recipe_pointer', 'at1_battle_pointer', 'at1_native_')
    bound = [Path(module.__file__) for module in modules.values()] + [
        p for p in (ROOT/'native').glob('*') if p.name.startswith(stems)]
    before = {str(p.relative_to(ROOT)): sha(p) for p in bound if p.is_file()}
    obj = Path(tempfile.mkdtemp(prefix='composition-',dir=os.environ['AGENT_OBJ_DIR']))
    out = Path(os.environ['AGENT_OUT_DIR'])
    report = {'scope': 'fresh raw translation + complete production source transforms; no game/GPU',
              'translator': prior['translator'], 'elf': str(elf), 'elf_sha256': sha(elf), 'stages': [],
              'bootstrap_entries': {name: hex(value) for name, value in seeds.items()},
              'source_before': before}
    stage = obj/'composition-raw'
    stage.mkdir()
    entries = stage/'bootstrap-entries.txt'
    entries.write_text(''.join(f'{value:x}\n' for value in seeds.values()))
    # Frozen historical translators predate the option; a source-bound fresh
    # portable translator must exercise the current production profile.
    aot_args = build.retail_aot_args(report['elf_sha256']) if portable else ()
    command = [str(translator), str(elf), '--entries', str(entries), *aot_args, '--out', str(stage)]
    if portable:
        raw = receipt_path.parent / 'generated-raw'
        copy_verified_raw(aot, raw, stage, command)
        report['translation'] = {'status': 'PASS', 'command': aot['commands'][1],
                                 'source': 'verified portable AOT'}
    else:
        p = subprocess.run(command, capture_output=True, text=True, timeout=120)
        assert p.returncode == 0, p.stdout+p.stderr
        report['translation'] = {'status': 'PASS', 'command': command,
                                 'stdout': p.stdout, 'stderr': p.stderr}
    receipts, stages = {}, {'raw': stage}
    try:
        for mode, module in modules.items():
            destination = obj/('composition-'+mode)
            if mode in ('fmv', 'authored_effect'):
                # Exercise the real snapshot/apply entrypoint shared by Windows
                # build and CI; retain the receipt as the successor will see it.
                binding_path = obj/(mode+'-hooks-binding.json')
                cli = [sys.executable, str(build.hook_script(mode))]
                args = ['--input', str(stage), '--elf', str(elf), '--binding', str(binding_path)]
                for verb, extra in (('snapshot', []), ('apply', ['--output', str(destination)])):
                    invoked = subprocess.run([*cli, verb, *args, *extra], capture_output=True, text=True, timeout=60)
                    assert invoked.returncode == 0, invoked.stdout + invoked.stderr
                receipt = json.loads((destination/dict(build.NATIVE_TRANSFORMS)[mode]).read_text())
                assert (receipt['input'] if mode == 'fmv' else receipt) == json.loads(binding_path.read_text())
            elif mode in ('text', 'widescreen', 'ui_text', 'name_text', 'audio', 'texture_label'):
                receipt = module.instrument(stage, destination, elf, module.snapshot(stage, elf))
            else:
                options = {'desktop_modal': True} if mode in ('pointer', 'recipe_pointer') else {}
                receipt = module.instrument(stage, destination, elf, **options)
            # Mirror the production driver: API helpers may also write their
            # own receipt name, while the build owns one stable artifact name.
            receipt_path = destination / dict(build.NATIVE_TRANSFORMS)[mode]
            if receipt_path.exists():
                assert json.loads(receipt_path.read_text()) == receipt
            else:
                receipt_path.write_text(json.dumps(receipt, indent=2) + '\n')
            # Every stage is an authenticated fresh copy; the next stage may not
            # hide a lost callback behind a stale sidecar.
            receipts[mode] = receipt
            stages[mode] = destination
            report['stages'].append({'stage': mode, 'status': 'PASS',
                                     'receipt_sha256': hashlib.sha256(json.dumps(receipt, sort_keys=True).encode()).hexdigest()})
            print(mode+' PASS', flush=True)
            stage = destination
        after = {name: sha(ROOT/name) for name in before}
        authored_binding = 'authored_effect-hooks-binding.json'
        shutil.copy2(obj/authored_binding, stage/authored_binding)
        report['source_unchanged'] = before == after
        assert before == after, 'canonical source changed during composition; source-only snapshot must be rerun'
        yield modules, receipts, stages, report
    finally:
        (out/'instrumentation-composition.json').write_text(json.dumps(report, indent=2)+'\n')


def test_discovered_retail_switch_entries_survive_production_composition(composed):
    _, _, stages, report = composed
    if '--discover-indexed-jump-tables' not in report['translation']['command']:
        pytest.skip('fresh retail discovery translator required')
    import build_windows
    command = [report['translator']['path'], report['elf'], '--entries',
               str(stages['raw'] / 'bootstrap-entries.txt'),
               *build_windows.retail_aot_args(report['elf_sha256']), '--stats']
    checked = subprocess.run(command, capture_output=True, text=True, timeout=180, check=True)
    tables = {}
    for line in checked.stdout.splitlines():
        if line.startswith('indexed-table '):
            site, *targets = map(lambda value: int(value, 16), line.split()[1:])
            assert targets
            tables[site] = targets
    assert len(tables) > 2, 'automatic retail discovery only found the mandatory crash anchors'
    assert len(tables[0x24F8E8]) == 95 and len(tables[0x26C3C8]) == 51
    slots = set(pc for targets in tables.values() for pc in targets)

    # Check every proved address, not just the two battle tables. Dense entry
    # indices are consumed by the real dispatcher; the runtime witness below
    # separately invokes the actual emitted code for the known crash anchors.
    for stage in ('raw', 'texture_label'):
        root = stages[stage]
        registered = (root / 'table.cpp').read_text()
        registry = re.findall(r'\{(0x[0-9A-F]+)u, (\d+)u, &(unit_[0-9A-F]+), (entries_[0-9A-F]+)\}', registered)
        remaining = set(slots)
        for base, size, unit, entries in registry:
            base, size = int(base, 16), int(size)
            expected = {pc for pc in remaining if base <= pc < base + size}
            if not expected:
                continue
            body = (root / (unit + '.cpp')).read_text()
            dense = re.search(r'const std::uint16_t ' + entries + r'\[\d+\]\s*=\s*\{([^}]+)\};', body)
            assert dense, (stage, unit)
            ids = [int(value) for value in re.findall(r'\d+', dense[1])]
            entry_switch = body.split('dispatch_entry:', 1)[1].split('default: bad_entry', 1)[0]
            destinations = {int(key): int(pc, 16)
                            for key, pc in re.findall(r'case (\d+)u: goto L_([0-9A-F]+);', entry_switch)}
            for pc in expected:
                entry = ids[(pc - base) // 4]
                assert entry and destinations.get(entry) == pc, (stage, hex(pc), entry)
            remaining.difference_update(expected)
        assert not remaining, (stage, sorted(map(hex, remaining)))


def test_retail_battle_switch_survives_production_composition(composed, tmp_path):
    _, _, stages, report = composed
    if '--indexed-jump-table' not in report['translation']['command']:
        pytest.skip('fresh retail translator required (tests/run_portable.py --aot)')
    elf = Path(report['elf']).read_bytes()
    # The pinned retail ELF supplies both battle dispatch tables. The split-guard
    # table starts with the observed retail miss 0x0024F8F0; exercise every case
    # through the generated registry before and after production instrumentation.
    split_slots = struct.unpack_from('<95I', elf, 0xA2788C - 0x100000 + 0x1000)
    assert split_slots[0] == 0x0024F8F0
    inline_slots = struct.unpack_from('<51I', elf, 0xA27A1C - 0x100000 + 0x1000)
    slots = tuple(dict.fromkeys((*split_slots, *inline_slots)))
    compiler = shlex.split(os.environ.get('CXX', 'clang++'))
    for stage in ('raw', 'texture_label'):
        source_root = stages[stage]
        root = tmp_path / stage
        root.mkdir()
        shutil.copy2(source_root / 'units.hpp', root / 'units.hpp')
        table = (source_root / 'table.cpp').read_text()
        (root / 'table.cpp').write_text(table)
        registry = re.findall(r'\{(0x[0-9A-F]+)u, (\d+)u, &(unit_[0-9A-F]+), (entries_[0-9A-F]+)\}', table)
        sizes = {unit: int(size) for _, size, unit, _ in registry}
        selected = {unit for base, size, unit, _ in registry
                    if any(int(base, 16) <= pc < int(base, 16) + int(size) for pc in slots)}
        assert selected, 'retail destinations have no registered translation'
        # Stop at the first entered basic block. Registration, dense entry
        # lookup and the generated dispatch execute as emitted; replacing each
        # callee body with a distinct observation avoids running unrelated game
        # state and catches a missing or misrouted target at runtime.
        for unit in selected:
            source = (source_root / (unit + '.cpp')).read_text()
            labels = list(re.finditer(r'^L_([0-9A-F]+):$', source, re.M))
            assert labels, 'cannot observe translated basic blocks in ' + unit
            observed = ''.join(f'L_{label[1]}: c.r[2].w[0]=0x{label[1]}u; return;\n' for label in labels)
            (root / (unit + '.cpp')).write_text(source[:labels[0].start()] + observed + '}\n}\n')
        declarations = (root / 'units.hpp').read_text()
        omitted = set(re.findall(r'void (unit_[0-9A-F]+)\(', declarations)) - selected
        stubs = '#include "units.hpp"\n#include <stdexcept>\nnamespace gen {\n'
        for unit in sorted(omitted):
            suffix = unit.removeprefix('unit_')
            stubs += (f'void {unit}(ps2::Cpu &, std::uint32_t, std::uint32_t)'
                      '{throw std::runtime_error("unexpected unit");}\n'
                      f'const std::uint16_t entries_{suffix}[{max(1, sizes.get(unit, 4)//4)}]={{}};\n')
        (root / 'stubs.cpp').write_text(stubs + '}\n')
        program = r'''#include "units.hpp"
#include <cassert>
#include <span>
#include <stdexcept>
void register_generated_code();
std::span<const ps2::UnitInfo> registered;
namespace ps2 {
void register_units(const UnitInfo *units,std::uint32_t count){registered={units,count};}
void bad_entry(Cpu &,std::uint32_t){throw std::runtime_error("missing generated entry");}
}
int main(){
    register_generated_code();
    const unsigned targets[]={TARGETS};
    for(const auto pc:targets){
        bool reached=false;
        for(const auto &unit:registered)if(pc>=unit.base && pc-unit.base<unit.size){
            ps2::Cpu c{};c.pc=pc;c.r[2].w[0]=~pc;
            unit.function(c,unit.entries[(pc-unit.base)/4],0);
            assert(c.r[2].w[0]==pc);reached=true;break;
        }
        assert(reached);
    }
}
'''.replace('TARGETS', ','.join(hex(pc) + 'u' for pc in slots))
        (root / 'observe.cpp').write_text(program)
        binary = root / 'dispatch-targets'
        compiled = subprocess.run([*compiler, '-std=c++20', '-O1',
            '-I' + str(root), '-I' + str(ROOT / 'native'),
            '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
            '-I' + str(ROOT / 'upstream/runtime/engine/include'),
            *map(str, sorted(root.glob('*.cpp'))), '-o', str(binary)],
            capture_output=True, text=True, timeout=120)
        assert compiled.returncode == 0, compiled.stdout + compiled.stderr
        run = subprocess.run([str(binary)], capture_output=True, text=True, timeout=30)
        assert run.returncode == 0, run.stdout + run.stderr
    report['retail_battle_switch'] = {'slots': len(slots), 'executed_targets': len(set(slots))}


def event_readiness_slice(final, output):
    source = (final/'unit_0025.cpp').read_text()
    # Keep the real dispatch table/cases and contiguous generated bodies. Every
    # omitted fallthrough traps in place; only the original caller's successful
    # continuation at 196104 is a deliberately observed stopping point.
    spans = ((0x194FD0, 0x195104), (0x195D4C, 0x196030), (0x1960F8, 0x196104))
    pieces = []
    for lo, hi in spans:
        body = source[source.index(f'\nL_{lo:08X}:\n'):source.index(f'\nL_{hi:08X}:\n')]
        pieces.extend((body, f'\nL_{hi:08X}:\n',
                       '    c.pc = 0x196104; return;\n' if hi == 0x196104 else
                       f'    throw std::runtime_error("omitted fallthrough {hi:08X}");\n'))
    body = ''.join(pieces)
    desktop = ('ps2::at1_desktop_pointer::session().before_instruction(c, 0x00195D74u, '
               'std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));')
    assert body.count(desktop) == 1
    body = body.replace(desktop, '++desktop_boundaries;')  # No input/presentation state in this fixture.
    labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
    for label in sorted(set(re.findall(r'goto (L_[0-9A-F]+);', body)) - labels):
        body += f'\n{label}: throw std::runtime_error("omitted branch {label}");\n'
    entries = re.search(r'const std::uint16_t entries_0025\[4096\] = \{.*?\n\};', source, re.S)
    cases = [match[0] for match in re.finditer(r'case \d+u: goto (L_[0-9A-F]+);', source)
             if match[1] in labels]
    registry = re.search(r'^\s*\{0x[0-9A-F]+u, \d+u, &unit_0025, entries_0025\},$',
                         (final/'table.cpp').read_text(), re.M)
    assert entries and registry, 'generated event dispatch table or registry row missing'
    output.write_text('\n'.join((entries[0],
        'void unit_0025(Cpu &c, std::uint32_t entry, std::uint32_t depth) {',
        'dispatch_entry: switch (entry) {', *cases, 'default: throw std::runtime_error("omitted event entry");',
        '}', body, '}', f'const ps2::UnitInfo event_unit[] = {{ {registry[0]} }};')))


def test_composed_event_readiness_reaches_guest_continuations(composed, tmp_path):
    _, _, stages, report = composed
    final = stages['texture_label']
    include = tmp_path/'at1_event_readiness.inc'
    event_readiness_slice(final, include)
    upstream = ROOT/'upstream/runtime'
    runtime = upstream/'runtime'
    binary = tmp_path/'event-readiness'
    sources = [ROOT/'tests/composed_event_readiness.cpp', runtime/'src/dispatch.cpp',
               ROOT/'native/at1_event_script.cpp', upstream/'engine/event.cpp']
    sanitize = ('-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie') \
        if os.environ.get('AT1_EVENT_SANITIZE') == '1' else ()
    subprocess.run([*shlex.split(os.environ.get('CXX', 'clang++')), '-mavx2', '-std=c++20', '-O1',
                    *sanitize,
                    *('-I'+str(path) for path in (tmp_path, runtime/'include', ROOT/'native', upstream/'engine/include')),
                    *map(str, sources), '-o', str(binary)], check=True, timeout=120)
    result = subprocess.run([str(binary), report['elf']], capture_output=True, text=True, timeout=30)
    assert result.returncode == 0, result.stdout + result.stderr
    report['event_readiness'] = {'scope': ('generated slices and real dispatch; synthetic named media; '
                                          'text and desktop boundary witnesses only'),
                                 'result': result.stdout.strip()}
    print(result.stdout, end='')


def test_final_composition_uses_native_source_publications(composed):
    _, receipts, stages, report = composed
    from instrument_screen_units import module_sources
    final=stages['screen']
    assert receipts['screen']['module_sources']==module_sources(ROOT)
    screen=(final/'unit_0005.cpp').read_text()
    writer=screen[screen.index('L_001147E8:'):screen.index('L_00114A28:')]
    assert 'submit_screen(c,draw)' in writer
    assert 'at1_texture_labels::draw_source(c,at1_texture_label_binding,draw)' in writer
    assert '10694C' not in writer and 'st64((c.r[13]' not in writer
    report['native_publication_stage']={'status':'PASS','receipt':receipts['screen']['format']}


# Every generated unit still gets syntax-checked, but independent groups can
# run on separate CI runners instead of one large serial critical path.
@pytest.mark.parametrize('chunk', range(6))
def test_complete_final_screen_units_compile_against_native_runtime(composed, chunk):
    _, _, stages, report = composed
    final = stages['screen']
    units = sorted(final.glob('unit_*.cpp'))
    assert len(units) == 177, 'complete retail translation must retain all registered units'
    assert {path.name for path in units} == {path.name for path in stages['raw'].glob('unit_*.cpp')}
    command = [*shlex.split(os.environ.get('CXX', 'clang++')), '-std=c++20', '-mavx2',
               '-ffp-contract=off', '-Wno-attributes', '-fsyntax-only',
               '-I'+str(ROOT/'native'), '-I'+str(ROOT/'upstream/runtime/runtime/include'),
               '-I'+str(ROOT/'upstream/runtime/engine/include'), '-I'+str(final)]

    def compile_unit(path):
        result = subprocess.run([*command, str(path)], capture_output=True, text=True, timeout=120)
        return path.name, result.returncode, result.stdout+result.stderr

    selected = units[chunk::6]
    with ThreadPoolExecutor(max_workers=4) as pool:
        results = list(pool.map(compile_unit, selected))
    failures = {name: output for name, code, output in results if code}
    report.setdefault('final_screen_cpp', {})[str(chunk)] = {
        'status': 'FAIL' if failures else 'PASS', 'units': len(selected),
        'command': command, 'failures': failures}
    assert not failures, json.dumps(failures, indent=2)


def test_fmv_stage_authenticates_and_preserves_the_complete_production_unit(composed):
    modules, receipts, stages, report = composed
    fmv = modules['fmv']
    unit = 'unit_0013.cpp'
    prior = (stages['widescreen']/unit).read_text()
    fmv_source = (stages['fmv']/unit).read_text()
    final = (stages['texture_label']/unit).read_text()
    assert receipts['fmv']['input']['files'] == {p.name: sha(p) for p in stages['widescreen'].iterdir()}
    assert receipts['fmv']['files'][unit] == sha(stages['fmv']/unit)
    assert receipts['fmv']['input']['elf']['sha256'] == report['elf_sha256']
    assert (stages['texture_label']/fmv.RECEIPT_NAME).read_bytes() == (stages['fmv']/fmv.RECEIPT_NAME).read_bytes()

    # The replacement's runtime behavior is exercised against the original
    # author by test_native_movie_images. Here the delivery boundary binds the
    # actual transformed candidate and preserves later source composition.
    for pc,(_,word) in fmv.SITES.items():
        assert receipts['fmv']['input']['elf']['words'][f'{pc:08X}'] == f'{word:08X}'
    # Replay both later HiP stages on the exact FMV predecessor.
    hip = modules['resource'].hip_textures
    expected = hip.instrument_unit(fmv_source, unit, Path(report['elf']).read_bytes())
    expected = modules['authored_effect'].graph_unit(unit, expected)
    assert final == expected
    from native_header_delivery import check_resource_header
    for name in ('at1_fmv_hooks.hpp', 'at1_fmv_frame.hpp', 'at1_fmv_subtitles.hpp'):
        check_resource_header(name)
    report['fmv_exact_composition'] = 'PASS'


def test_scene_list_boundary_preserves_original_unit(composed):
    modules, _, stages, _ = composed
    wide = modules['widescreen']
    name = 'unit_0013.cpp'
    transformed = (stages['widescreen']/name).read_text()
    fastboot = (stages['fastboot']/name).read_text()
    predecessor = transformed.removeprefix(wide.INCLUDE)
    movie = 'L_0014D554:\n'
    assert wide.model_visibility_stage(predecessor, inverse=True) == fastboot.replace(
        movie, movie+wide.MOVIE_CALL, 1)
    with pytest.raises(ValueError, match='native scene owner inverse body drift'):
        wide.model_visibility_stage(predecessor.replace('::model_pass(c,', '::foreign(c,', 1), inverse=True)


def test_fmv_stage_refuses_foreign_elf_unit_and_stage_order(composed, tmp_path):
    modules, _, stages, report = composed
    fmv = modules['fmv']
    elf = Path(report['elf'])
    source = tmp_path/'fmv-input'
    source.mkdir()
    (source/'units.hpp').write_bytes((stages['widescreen']/'units.hpp').read_bytes())
    unit = source/'unit_0013.cpp'
    prior = (stages['widescreen']/unit.name).read_bytes()
    unit.write_bytes(prior)
    binding = fmv.snapshot(source, elf)
    destination = tmp_path/'not-created'
    for bad in ((stages['raw']/unit.name).read_bytes(), (stages['fastboot']/unit.name).read_bytes(),
                (stages['fmv']/unit.name).read_bytes(), (stages['resource']/unit.name).read_bytes(),
                prior + b'// foreign edit outside hooks\n', prior.replace(b'.movie_packet()', b'.foreign()', 1)):
        unit.write_bytes(bad)
        forged = {**binding, 'files': {**binding['files'], unit.name: sha(unit)}}
        with pytest.raises(ValueError, match='FMV .*composition'):
            fmv.instrument(source, destination, elf, forged)
        assert not destination.exists()
    unit.write_bytes(prior)
    foreign = tmp_path/'foreign.elf'
    data = elf.read_bytes()
    foreign.write_bytes(data[:-1] + bytes([data[-1] ^ 1]))
    with pytest.raises(ValueError, match='retail FMV ELF'):
        fmv.instrument(source, destination, foreign, binding)
    assert not destination.exists()
    assert fmv.snapshot(source, elf) == binding
    foreign_unit = source/'unit_0014.cpp'
    foreign_unit.write_bytes(b'#include "at1_fmv_hooks.hpp"\n')
    with pytest.raises(ValueError, match='already contains producer hooks'):
        fmv.snapshot(source, elf)


def test_new_text_dialogue_inverse_keeps_complete_pins(composed):
    modules, _, stages, report = composed
    dialogue, recipe = modules['dialogue_pointer'], modules['recipe_pointer']
    name = 'unit_0010.cpp'
    upstream = (stages['widescreen']/name).read_text()
    current = (stages['pointer']/name).read_text()
    # New text-only input and redirected dialogue both reconstruct the pinned
    # original unit. A foreign edit outside the seam still fails closed.
    original = (stages['raw']/name).read_text()
    assert dialogue.original_unit(name, upstream) == original
    assert recipe.desktop_original(name, current) == original
    for bad in (upstream+'// foreign\n', upstream.replace('0x001401E0u', '0x001401E4u'),
                upstream.replace('return;\n', 'return;\n    foreign(c);\n', 1)):
        with pytest.raises(ValueError, match='drift'):
            dialogue.transform_unit(name, bad)
    for bad in (current+'// foreign\n', current.replace('.before_draw(c, ', '.after_draw(c, ', 1)):
        with pytest.raises(ValueError, match='drift'):
            recipe.desktop_original(name, bad)
    report['complete_pin_and_inverse_refusals'] = 'PASS'


def test_page_full_pins_authenticate_composed_selector_without_dropping_hooks(composed):
    modules, receipts, stages, report = composed
    ui, battle = modules['ui_text'], modules['battle_pointer']
    profile = ui.load_profile()
    owners = {f"unit_{span['unit']}.cpp" for span in profile.menu_evidence['source_spans']
              if span['name'] in ui.PAGE_BODY_NAMES}
    name = 'unit_0007.cpp'
    raw = (stages['raw']/name).read_text()
    # Both optional paths are production inputs: text/UI alone, desktop before
    # battle, and desktop+battle. The raw+battle path uses the same exact owner.
    variants = {stage: (stages[stage]/name).read_text()
                for stage in ('raw', 'text', 'pointer', 'recipe_pointer', 'battle_pointer')}
    variants['raw_battle'] = battle.transform_unit(name, raw)
    sources = {path.name: path.read_text() for path in stages['raw'].glob('unit_*.cpp')}
    for stage, selector in variants.items():
        ui.validate_page_aot(profile, {**sources, name: selector})
        assert ui.page_selector_original(selector) == raw
    for stage in ('pointer', 'battle_pointer', 'raw_battle'):
        selector = variants[stage]
        for bad in (selector+'// foreign edit outside all page spans\n',
                    selector.replace('5584u', '5580u', 1),
                    selector.replace('    c.budget -= 4;\n', '    foreign(c);\n    c.budget -= 4;\n', 1),
                    selector.replace('#include ', '// removed include ', 1)):
            with pytest.raises(ValueError, match='complete AOT body drift'):
                ui.validate_page_aot(profile, {**sources, name: bad})
    assert (stages['ui_text']/name).read_text() == variants['battle_pointer']
    report['page_full_pin_composition_and_foreign_edit_refusals'] = 'PASS'


def test_recipe_pins_preserve_exact_menu_keyboard_overlap(composed):
    modules, _, stages, report = composed
    ui = modules['ui_text']
    recipe, modal = 'unit_0085.cpp', 'unit_000F.cpp'
    predecessor = {name: (stages['battle_pointer']/name).read_text() for name in (recipe, modal, 'unit_0005.cpp')}
    # The two dialogue-anchor observers share this unit. Removing exactly their
    # authenticated insertions must recover the complete earlier modal owner.
    modal_after = (stages['ui_text']/modal).read_text()
    for pc in ('0013F9E4', '0013FCC0'):
        label = f'L_{pc}:\n'
        hook = f'    ps2::at1_text::observe(c, 0x{pc}u);\n'
        modal_after = modal_after.replace(label + hook, label, 1)
    assert modal_after == predecessor[modal]
    image = ui.PROFILE.validate(Path(report['elf']).read_bytes())
    assert (stages['ui_text']/recipe).read_text() == ui.instrument_recipe_message(predecessor[recipe], image)
    for bad in (predecessor[modal].replace('menu_keyboard_observe(c, 0x0013CC38u,',
                                          'menu_keyboard_observe(c, 0x0013CC3Cu,', 1),
                predecessor[modal].replace('L_0013CCA4:\n', 'L_0013CCA4:\n    foreign(c);\n', 1)):
        assert bad != predecessor[modal]
        with pytest.raises(ValueError, match='Recipe complete AOT body drift 0013CC18'):
            ui.validate_recipe_consumers({**predecessor, modal: bad})
    report['recipe_modal_predecessor_and_foreign_edit_refusals'] = 'PASS'


def test_selector_inverse_requires_complete_recipe_and_battle_replay(composed):
    modules, _, stages, report = composed
    recipe, battle, ui = (modules[mode] for mode in ('recipe_pointer', 'battle_pointer', 'ui_text'))
    name = 'unit_0007.cpp'
    raw = (stages['raw']/name).read_text()
    upstream = (stages['pointer']/name).read_text()
    current = (stages['recipe_pointer']/name).read_text()
    battled = (stages['battle_pointer']/name).read_text()
    assert recipe.desktop_selector_original(upstream) == raw
    assert recipe.desktop_selector_original(current) == raw
    assert battle.transform_unit(name, current) == battled
    assert ui.page_selector_original(current) == raw
    assert ui.page_selector_original(battled) == raw
    # Downstream recovery must not make the recipe producer accept itself.
    with pytest.raises(ValueError, match='pinned complete desktop AOT unit drift'):
        recipe.transform_unit(name, current, desktop_modal=True)
    observer = next(line+'\n' for line in current.splitlines() if '.shop_quantity_observe(' in line)
    cancelled = next(line+'\n' for line in current.splitlines() if '.selector_cancel_pressed(' in line)
    original_cancel = '    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));\n'
    for bad in (
            current.replace(observer, '', 1),
            current.replace(observer, observer+observer, 1),
            current.replace(cancelled, original_cancel, 1),
            current.replace('.shop_quantity_pressed(c, ', '.shop_quantity_pressed(foreign, ', 1),
            current+'// foreign edit outside recipe seams\n'):
        for recover in (recipe.desktop_selector_original, ui.page_selector_original):
            with pytest.raises(ValueError, match='drift'):
                recover(bad)
        with pytest.raises(ValueError, match='pinned complete AOT unit drift'):
            battle.transform_unit(name, bad)
    operand = 'ld32((c.r[15].w[0] - 5584u))'
    ring = f'ps2::at1_battle_pointer::scoped_ring_read(c, {operand}, 0x11edf4u)'
    for bad in (battled.replace(ring, operand), battled.replace(ring, ring.replace('0x11edf4u', '0x11edf8u')),
                battled.replace('::scoped_ring_read(c,', '::scoped_ring_read(d,', 1),
                battled.replace('.shop_quantity_pressed(c,', '.shop_quantity_pressed(d,', 1),
                battled+'// foreign\n'):
        assert bad != battled
        with pytest.raises(ValueError, match='drift'):
            ui.page_selector_original(bad)
    assert (stages['recipe_pointer']/name).read_text() == current
    assert (stages['battle_pointer']/name).read_text() == battled
    report['selector_complete_recipe_and_battle_replay'] = 'PASS'


def test_scene_sprite_preserves_the_authenticated_wide_visibility(composed):
    modules, _, stages, report = composed
    wide, resource = modules['widescreen'], modules['resource']
    name = 'unit_000A.cpp'
    raw = (stages['raw']/name).read_text()
    predecessor = (stages['name_text']/name).read_text()
    current = (stages['resource']/name).read_text()
    assert wide.visibility_original(predecessor, name) == raw
    assert resource.instrument_sprite_capture(predecessor, name) == current
    assert resource.inverse_sprite_capture(current) == predecessor
    predicate = wide.sprite_visibility_rejection(0x128144)
    for bad in (predecessor.replace(predicate, wide.sprite_visibility_rejection(0x1284f8), 1),
                predecessor.replace(predicate, 'const bool t = c.r[2].d[0] != 0ull;', 1),
                predecessor+'// foreign sprite predecessor edit\n'):
        assert bad != predecessor
        with pytest.raises(ValueError, match='drift'):
            resource.instrument_sprite_capture(bad, name)
    report['scene_sprite_authenticated_wide_visibility'] = 'PASS'


def test_page_glyph_pins_authenticate_wide_predecessor_without_rewriting_output(composed):
    modules, receipts, stages, report = composed
    ui, wide = modules['ui_text'], modules['widescreen']
    profile = ui.load_profile()
    owners = {f"unit_{span['unit']}.cpp" for span in profile.menu_evidence['source_spans']
              if span['name'] in ui.PAGE_BODY_NAMES}
    sources = {path.name: path.read_text() for path in stages['raw'].glob('unit_*.cpp')}
    name = 'unit_000C.cpp'
    predecessor = (stages['fastboot']/name).read_text()
    native_backdrop = {unit: (stages['fastboot']/unit).read_bytes()
                       for unit in (name, 'unit_000D.cpp')}
    modules['menu_keyboard'].retire_backdrop_transfers(native_backdrop)
    backdrop_include = '#include "at1_backdrop_source.hpp"\n'
    native_predecessor = native_backdrop[name].decode().removeprefix(backdrop_include)
    for stage in ('raw', 'text', 'fastboot', 'widescreen', 'recipe_pointer', 'battle_pointer'):
        source = (stages[stage]/name).read_text()
        ui.validate_page_aot(profile, {**sources, name: source})
        if stage in ('widescreen', 'recipe_pointer', 'battle_pointer'):
            assert ui.page_glyph_original(source) == (native_predecessor if stage == 'battle_pointer' else predecessor)
    wide_source = (stages['battle_pointer']/name).read_text()
    seam = 'text_xyz(c.r[14].d[0])'
    text_pc = next(pc for pc, owner in receipts['text']['hooks'].items() if owner == name)
    observer = f'ps2::at1_text::observe(c, 0x{text_pc}u)'
    for bad in (
            wide_source.replace(seam, 'text_xyz(c.r[15].d[0])', 1),
            wide_source.replace(observer, observer.replace('observe', 'foreign'), 1),
            wide_source + '// foreign predecessor edit outside glyph body\n',
            wide_source.replace(wide.INCLUDE, '', 1),
            wide_source.replace(wide.FLOOR_CAMERA_CALL, wide.FLOOR_CAMERA_CALL * 2, 1),
            wide_source.replace(wide.FLOOR_CAMERA_INCLUDE, '', 1),
            backdrop_include + wide.floor_camera_original(wide_source.removeprefix(backdrop_include), name),
            wide_source.replace('at1_backdrop_source::require_source();', 'at1_backdrop_source::require_source(); /* foreign edit */', 1),
            wide_source.replace('retired IMAGE transfer continuation', 'foreign retired continuation', 1)):
        assert bad != wide_source
        with pytest.raises(ValueError, match='System glyph'):
            ui.page_glyph_original(bad)
        with pytest.raises(ValueError, match='complete AOT body drift: glyph_packet'):
            ui.validate_page_aot(profile, {**sources, name: bad})
    # Authentication retains both adjacent observers and unchanged source XYZ stores.
    ui_source = (stages['ui_text']/name).read_text()
    assert (stages['battle_pointer']/name).read_text() == wide_source
    report['page_glyph_wide_predecessor_and_foreign_edit_refusals'] = 'PASS'


def test_name_stage_authenticates_ui_list_and_complete_predecessor(composed, tmp_path):
    modules, receipts, stages, report = composed
    ui, names = modules['ui_text'], modules['name_text']
    recipe_list = (stages['recipe_pointer']/'unit_0005.cpp').read_text()
    assert modules['recipe_pointer'].desktop_row_original(recipe_list) == (stages['raw']/'unit_0005.cpp').read_text()
    elf = Path(os.environ.get('AT1_ELF', ROOT/'game-data/boot.elf'))
    source = tmp_path/'ui-name-input'
    source.mkdir()
    for name in ('units.hpp', 'unit_0005.cpp', 'unit_000C.cpp'):
        (source/name).write_bytes((stages['ui_text']/name).read_bytes())
    unit = source/'unit_0005.cpp'
    original = unit.read_text()
    binding = names.snapshot(source, elf)
    destination = tmp_path/'name-output'
    names.instrument(source, destination, elf, binding)
    assert (destination/unit.name).read_bytes() == (stages['name_text']/unit.name).read_bytes()
    assert unit.read_text() == original
    caller = receipts['ui_text']['system_page']['binding']['native_list_caller']
    field = f'.native_list_caller = {caller}u'
    branch = 'goto L_00116404;'
    observer = next(line+'\n' for line in original.splitlines() if '.recipe_observe(' in line)
    target = next(line+'\n' for line in original.splitlines() if '.items_target_observe(' in line)
    for index, bad in enumerate((
            original.replace(field, f'.native_list_caller = {caller + 4}u', 1),
            original.replace(branch, 'goto L_00116408;', 1),
            original.replace(observer, '', 1),
            original.replace(target, '', 1),
            original.replace(target, target+target, 1),
            original + '// foreign complete predecessor edit\n',
            original.removeprefix('#include "at1_system_menu.hpp"\n'))):
        assert bad != original
        unit.write_text(bad)
        try:
            with pytest.raises(ValueError, match='unreviewed complete name consumer unit'):
                names.snapshot(source, elf)
            # Even a freshly forged inventory cannot bless a foreign UI body.
            fresh = {**binding, 'files': names.inventory(source)}
            refused = tmp_path/f'refused-name-{index}'
            with pytest.raises(ValueError, match='unreviewed complete name consumer unit'):
                names.instrument(source, refused, elf, fresh)
            assert not refused.exists()
        finally:
            unit.write_text(original)
    with pytest.raises(ValueError, match='name input already instrumented'):
        names.snapshot(destination, elf)
    assert names.snapshot(source, elf) == binding
    report['name_ui_list_predecessor_and_tamper_refusals'] = 'PASS'


def test_portrait_predecessor_rejects_missing_duplicate_and_foreign_observers(composed):
    modules, _, stages, _ = composed
    wide, recipe = modules['widescreen'], modules['recipe_pointer']
    name = 'unit_0005.cpp'
    original = (stages['raw']/name).read_text()
    predecessor = (stages['widescreen']/name).read_text()
    assert recipe.desktop_original(name, predecessor) == original
    hooks = tuple(f'    {wide.SESSION}.portrait_packet_store(c, {kind}u);\n' for kind in (0, 3))
    for bad in (predecessor.replace(hooks[0], ''),
                predecessor.replace(hooks[1], 2*hooks[1]),
                predecessor.replace(hooks[0], hooks[0].replace('0u','1u')),
                predecessor + '// foreign edit outside both portrait writers\n'):
        assert bad != predecessor
        with pytest.raises(ValueError, match='drift'):
            recipe.desktop_original(name, bad)


def test_party_sprite_predecessor_rejects_replayed_and_foreign_observers(composed):
    modules, _, stages, _ = composed
    wide, ui = modules['widescreen'], modules['ui_text']
    hooks = [wide.BATTLE_SPRITE_STORES[pc] for pc in (0x114a00, 0x114f14)]
    name = 'unit_0005.cpp'
    predecessor = (stages['widescreen'] / name).read_text()
    ui.instrument_native_list(predecessor)
    for bad in (predecessor.replace(hooks[0], hooks[0] * 2),
                predecessor.replace(hooks[1], hooks[1].replace('true', 'false'))):
        assert bad != predecessor
        with pytest.raises(ValueError, match='drift'):
            ui.instrument_native_list(bad)
