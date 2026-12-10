"""Dispatch scaffolding for fixtures that execute excerpts of generated AOT.

Each fixture owns its instruction ranges, witnesses and controlled callees.
Only labels present in that body are admitted through the original entry table;
omitted direct branches and external calls remain traps.
"""
import re

_ENTRY_TABLE = re.compile(r'case (\d+)u: goto (L_[0-9A-F]+);')


def text_hooks(pc):
    """The text plan's owner calls at one decoded instruction, as AOT emits them."""
    import sys
    from pathlib import Path
    tools = str(Path(__file__).resolve().parents[1] / 'tools')
    if tools not in sys.path:
        sys.path.insert(0, tools)
    from native_plan import TEXT_CALLEES
    return [f"if ({callee}({', '.join(['c', *(f'0x{pc:08X}u' for value in arguments if value == 'pc')])})) return;"
            for _, callee, *arguments in TEXT_CALLEES[pc]]


def unit_file(pc):
    return f'unit_{(pc - 0x100000) // 0x4000:04X}.cpp'


def block(source, first, last):
    """Select an independent fixture's half-open PC interval from an admitted unit."""
    begin = source.index(f'L_{first:08X}:\n')
    end = source.index(f'L_{last:08X}:\n') if last else source.rindex('\n}\n\n}')
    if end <= begin:
        raise ValueError(f'reversed fixture AOT span at {first:08X}')
    return source[begin:end]


def pc_labels(body):
    return re.findall(r'^L_([0-9A-F]{8}):$', body, re.M)


def pc_dispatch(body, on_unknown):
    cases = ''.join(f'case 0x{pc}u:goto L_{pc};' for pc in pc_labels(body))
    return f'switch(pc){{{cases}default:{on_unknown}}}'


def pc_function(name, body, on_unknown, *, redispatch=False):
    """Keep AOT's three-argument ABI for original musttail calls."""
    signature = f'void {name}([[maybe_unused]]Cpu &c,unsigned pc,[[maybe_unused]]unsigned depth=0){{'
    dispatch = pc_dispatch(body, on_unknown)
    if redispatch:
        dispatch = 'dispatch_pc:' + dispatch
    return [signature, dispatch, body, '}']


def entry_pc_function(name, source, on_unknown, *, admitted_body=None):
    labels = set(pc_labels(admitted_body)) if admitted_body is not None else None
    return [f'unsigned {name}(unsigned entry){{switch(entry){{',
            *(f'case {entry}u:return 0x{label[2:]}u;' for entry, label in _ENTRY_TABLE.findall(source)
              if labels is None or label[2:] in labels),
            f'default:{on_unknown}}}}}']


def retarget_aot_calls(body):
    return re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)', r'callee(c,0x\1,\2,depth+1)', body)


def unit_source(source, unit, body, *, function=None, table=None,
                extra_entries=(), prologue=''):
    function = function or f'unit_{unit}'
    table = table or f'entries_{unit}'
    manifest = re.search(rf'const std::uint16_t entries_{unit}\[4096\] = \{{.*?\n\}};', source, re.S)
    if manifest is None:
        raise AssertionError(f'missing AOT entry table for {unit}')
    labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
    entries = [(entry, label) for entry, label in _ENTRY_TABLE.findall(source) if label in labels]
    entries.extend(extra_entries)
    cases = ''.join(f'case {entry}u: goto {label};\n' for entry, label in entries)
    # Compute admission before adding traps: a missing branch must not become
    # an allowed entry merely because its label is needed to compile the slice.
    missing = set(re.findall(r'goto (L_[0-9A-F]+);', body)) - labels
    traps = ''.join(f'\n{label}: throw std::runtime_error("omitted AOT edge {unit}:{label}");\n'
                    for label in sorted(missing))
    return (manifest[0].replace(f'entries_{unit}', table) +
            f'\nvoid {function}(Cpu &c,std::uint32_t entry,std::uint32_t depth){{\n'
            f'{prologue}\ndispatch_entry:\nswitch(entry){{\n{cases}'
            f'default: throw std::runtime_error("omitted AOT entry {unit}:"+'
            'std::to_string(entry)+" pc="+std::to_string(c.pc));\n}\n' +
            body.replace(f'entries_{unit}', table) + traps + '}\n')


def external_stubs(units, *, provided=()):
    referenced = {unit for body in units.values()
                  for unit in re.findall(r'\bunit_([0-9A-F]{4})\(', body)}
    return ''.join(f'void unit_{unit}(Cpu &,std::uint32_t entry,std::uint32_t){{'
                   f'throw std::runtime_error("omitted AOT callee {unit}:"+std::to_string(entry));}}\n'
                   for unit in sorted(referenced - units.keys() - set(provided)))


def dispatch_source(sources, *, signature='void sliced_dispatch(ps2::Cpu &c,std::uint32_t depth)',
                    namespace='gen'):
    parts = [signature + '{switch(c.pc&~0x3fffu){\n']
    qualifier = f'{namespace}::' if namespace else ''
    for unit, source in sources.items():
        base = int(re.search(r'^L_([0-9A-F]+):', source, re.M)[1], 16) & ~0x3fff
        parts.append(f'case 0x{base:x}: {qualifier}unit_{unit}(c,{qualifier}entries_{unit}[(c.pc-0x{base:x})>>2],depth);return;\n')
    parts.append('default: throw std::runtime_error("omitted AOT dispatch PC "+std::to_string(c.pc));}}\n')
    return ''.join(parts)


def emit_fixture(directory, groups, *, namespace, boundary, modes=(), stages=None,
                 elf=None, translator=None, entries=None, raw=None, raw_output=None):
    """Emit PC-bounded EE routines; paired headers use namespace and namespace_raw."""
    if raw_output is not None and not modes:
        raise ValueError('paired fixtures require a native plan')
    import os
    from pathlib import Path
    import subprocess
    import sys
    import tempfile

    tools = str(Path(__file__).resolve().parents[1] / 'tools')
    if tools not in sys.path:
        sys.path.insert(0, tools)
    from aot_stage import RAW_RECEIPT, load_binding, require_retail_elf, sha
    from native_plan import plan_for
    from build_windows import retail_aot_args

    elf, translator, entries, raw = (Path(path or os.environ[key]) for path, key in (
        (elf, 'AT1_ELF'), (translator, 'AT1_TRANSLATOR'), (entries, 'AT1_ENTRIES'), (raw, 'AT1_GENERATED')))
    image = require_retail_elf(elf.read_bytes())
    inputs = load_binding(raw / RAW_RECEIPT)['inputs']
    flags = retail_aot_args(sha(image))
    if (inputs['translator'], inputs['elf'], inputs['entries'], inputs['flags']) != (
            sha(translator.read_bytes()), sha(image), sha(entries.read_bytes()), list(flags)):
        raise ValueError('fixture producer differs from raw translation')
    rows = ['at1-fixture-plan-v1', f'namespace\t{namespace}', f'boundary\t{boundary}']
    rows.extend(f'group\t{name}\t{first:08X}\t{end:08X}'
                for name, ranges in groups.items() for first, end in ranges)
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=directory) as work:
        fixture = Path(work) / 'fixture.tsv'
        fixture.write_text('\n'.join(rows) + '\n', encoding='ascii')
        command = [translator, elf, '--entries', entries, *flags, '--fixture-plan', fixture, '--out', directory]
        if modes:
            encoded, _, assets = plan_for(modes, image, stages=stages or modes)
            plan = Path(work) / 'native.tsv'
            plan.write_bytes(encoded)
            command.extend(('--native-plan', plan))
            if raw_output is not None:
                if Path(raw_output).resolve() == directory.resolve():
                    raise ValueError('paired fixture outputs must be separate')
                command.extend(('--raw-out', raw_output))
            for name, data in assets.items():
                (directory / name).write_bytes(data)
        subprocess.run(command, check=True, timeout=90)
    return directory / 'fixture.hpp'
