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


def test_discovered_retail_switch_targets_match_elf(composed):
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
    elf = Path(report['elf']).read_bytes()
    for site, address, count in ((0x24F8E8, 0xA2788C, 95), (0x26C3C8, 0xA27A1C, 51)):
        entries = struct.unpack_from(f'<{count}I', elf, address - 0x100000 + 0x1000)
        assert tables[site] == list(entries)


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


# Every generated unit still gets syntax-checked, but independent groups can
# run on separate CI runners instead of one large serial critical path.
@pytest.mark.parametrize('chunk', range(6))
def test_complete_final_screen_units_compile_against_native_runtime(composed, chunk):
    _, _, stages, report = composed
    final = stages['screen']
    units = sorted(final.glob('unit_*.cpp'))
    assert units, 'no generated compilation units'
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
