"""Dispatch scaffolding for fixtures that execute excerpts of generated AOT.

Each fixture owns its instruction ranges, witnesses and controlled callees.
Only labels present in that body are admitted through the original entry table;
omitted direct branches and external calls remain traps.
"""
import re


def unit_source(source, unit, body, *, function=None, table=None,
                extra_entries=(), prologue=''):
    function = function or f'unit_{unit}'
    table = table or f'entries_{unit}'
    manifest = re.search(rf'const std::uint16_t entries_{unit}\[4096\] = \{{.*?\n\}};', source, re.S)
    if manifest is None:
        raise AssertionError(f'missing AOT entry table for {unit}')
    labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
    entries = [(entry, label) for entry, label in
               re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', source) if label in labels]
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
