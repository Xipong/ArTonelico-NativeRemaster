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
from native_fixture_build import core_includes, runtime_core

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
    from aot_stage import RAW_RECEIPT, load_binding
    raw_record = load_binding(root / RAW_RECEIPT)
    assert raw_record['files'] == expected, 'raw producer inventory drift'
    shutil.copy2(root / RAW_RECEIPT, destination / RAW_RECEIPT)
    actual = {p.name for p in root.iterdir() if p.is_file() and p.name != RAW_RECEIPT}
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
    if not portable:
        pytest.skip('prepare the current translator with tests/run_portable.py --aot')
    receipt_path = Path(portable)
    aot = json.loads(receipt_path.read_text())
    assert aot['status'] == 'passed', 'portable AOT generation was not validated'
    for name, digest in aot['sources'].items():
        assert sha(ROOT / name) == digest, 'translator input changed: ' + name
    translator = receipt_path.parent / 'eerecomp'
    assert sha(translator) == aot['eerecomp_sha256']
    assert sha(elf) == aot['elf_sha256']
    sys.path.insert(0, str(ROOT/'tools'))
    build = importlib.import_module('build_windows')
    seeds = build.bootstrap_entries(elf)
    assert {name: hex(value) for name, value in seeds.items()} == aot['bootstrap_entries']
    from aot_stage import source_inventory
    before = source_inventory(ROOT)
    obj = Path(tempfile.mkdtemp(prefix='composition-',dir=os.environ['AGENT_OBJ_DIR']))
    out = Path(os.environ['AGENT_OUT_DIR'])
    report = {'scope': 'fresh raw translation + complete production source transforms; no game/GPU',
              'translator': {'path': str(translator), 'sha256': aot['eerecomp_sha256']}, 'elf': str(elf), 'elf_sha256': sha(elf), 'stages': [],
              'bootstrap_entries': {name: hex(value) for name, value in seeds.items()},
              'source_before': before}
    stage = obj/'composition-raw'
    stage.mkdir()
    entries = stage/'bootstrap-entries.txt'
    entries.write_text(''.join(f'{value:x}\n' for value in seeds.values()))
    command = [str(translator), str(elf), '--entries', str(entries),
               *build.retail_aot_args(aot['elf_sha256']), '--out', str(stage)]
    copy_verified_raw(aot, receipt_path.parent / 'generated-raw', stage, command)
    report['translation'] = {'status': 'PASS', 'command': aot['commands'][1],
                             'source': 'verified portable AOT'}
    receipts, stages = {}, {'raw': stage}
    try:
        for mode in ('texture_label', 'screen'):
            product = build.compile_native_sources(stage, elf, ROOT / 'upstream/runtime',
                                                   translator=translator, entries=entries, through=mode)
            destination = obj / ('composition-' + mode)
            product.write(destination)
            stages[mode] = destination
            receipts = product.stages
        report['stages'] = [{'stage': mode, 'status': 'PASS'} for mode in receipts]
        after = source_inventory(ROOT)
        report['source_unchanged'] = before == after
        assert before == after, 'canonical source changed during compilation'
        yield receipts, stages, report
    finally:
        (out/'instrumentation-composition.json').write_text(json.dumps(report, indent=2)+'\n')


def test_discovered_retail_switch_targets_match_elf(composed):
    _, stages, report = composed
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
    _, stages, report = composed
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
            *('-I' + str(path) for path in core_includes()),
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
               'ps2::guest_source_ram());')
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
    _, stages, report = composed
    final = stages['texture_label']
    include = tmp_path/'at1_event_readiness.inc'
    event_readiness_slice(final, include)
    upstream = ROOT/'upstream/runtime'
    runtime = upstream/'runtime'
    binary = tmp_path/'event-readiness'
    sources = [ROOT/'tests/composed_event_readiness.cpp', runtime_core()/'runtime/src/dispatch.cpp',
               ROOT/'native/at1_event_script.cpp', upstream/'engine/event.cpp']
    sanitize = ('-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie') \
        if os.environ.get('AT1_EVENT_SANITIZE') == '1' else ()
    subprocess.run([*shlex.split(os.environ.get('CXX', 'clang++')), '-mavx2', '-std=c++20', '-O1',
                    *sanitize,
                    *('-I'+str(path) for path in (tmp_path, runtime/'include', ROOT/'native', upstream/'engine/include', *core_includes())),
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
    _, stages, report = composed
    final = stages['screen']
    units = sorted(final.glob('unit_*.cpp'))
    assert units, 'no generated compilation units'
    command = [*shlex.split(os.environ.get('CXX', 'clang++')), '-std=c++20', '-mavx2',
               '-ffp-contract=off', '-Wno-attributes', '-fsyntax-only',
               '-I'+str(ROOT/'native'), '-I'+str(ROOT/'upstream/runtime/runtime/include'),
               '-I'+str(ROOT/'upstream/runtime/host'),
               '-I'+str(ROOT/'upstream/runtime/engine/include'), '-I'+str(final),
               *('-I'+str(path) for path in core_includes())]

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


def test_fmv_compiled_slots_and_raw_admission(composed, tmp_path):
    receipts, stages, report = composed
    elf = Path(report['elf'])
    code = (stages['screen'] / 'unit_0013.cpp').read_text()
    callees = [site['callee'] for site in receipts['fmv']['hooks'].values() if 'callee' in site]
    assert {name.split('::')[-1] for name in callees} == {
        'initialize_native_descriptor', 'begin_native', 'bind_native_column'}
    for callee in callees:
        assert code.count(callee + '(') == 1
    import build_windows as build
    foreign = tmp_path / 'foreign.elf'
    data = elf.read_bytes()
    foreign.write_bytes(data[:-1] + bytes([data[-1] ^ 1]))
    with pytest.raises(ValueError, match='ELF'):
        build.compile_native_sources(stages['raw'], foreign, ROOT / 'upstream/runtime',
                                     translator=Path(report['translator']['path']),
                                     entries=stages['raw'] / 'bootstrap-entries.txt', through='fmv')
    with pytest.raises(ValueError, match='raw translation'):
        build.compile_native_sources(stages['texture_label'], elf, ROOT / 'upstream/runtime',
                                     translator=Path(report['translator']['path']),
                                     entries=stages['raw'] / 'bootstrap-entries.txt', through='fmv')
