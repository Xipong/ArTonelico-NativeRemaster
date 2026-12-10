"""Retail native calls, expressed at decoded guest instructions and ABI values."""
from pathlib import Path
import os
import subprocess
import tempfile

from aot_stage import ELF_VMA_BIAS, plain_path, read_inputs, retail_elf_binding, sha


GENERATED_STAGES = ('fastboot',)
FASTBOOT_WORDS = {
    0x14c8bc: 0x27bdfff0, 0x14cfe4: 0x27bdfe30, 0x14d05c: 0xdfb001b0,
    0x2d37d4: 0x0c05322f, 0x2d37d8: 0x24040023,
    0x14ceec: 0x15e0000b, 0x14cefc: 0x31ef0008, 0x14cf00: 0x11e00007,
    0x14cf08: 0x838f8ffc, 0x14cf10: 0x24020002, 0x14d02c: 0x0c053381,
    0x14d034: 0x14400007, 0x14d054: 0x0c0533cc, 0x59255c: 0x00990910,
    0x305ca8: 0x3c1000d1, 0x305cac: 0x0c053381, 0x305cb0: 0x26047710,
    0x305cb4: 0x50400004, 0x305cbc: 0x0c0c1735, 0x305cc0: 0x26047710,
    0x305cfc: 0x0c0533cc, 0x305d04: 0xae1101a8,
}


class NativePlan:
    def __init__(self):
        self.events = []

    def before(self, pc, word, header, callee, *arguments, result='continue'):
        self.events.append(('before', f'{pc:08X}', f'{word:08X}', header, callee, result, *arguments))

    def encode(self):
        return ('at1-native-plan-v1\n' + ''.join('\t'.join(event) + '\n' for event in self.events)).encode()


def plan_for(mode, image):
    if mode != 'fastboot':
        raise ValueError('unknown native plan: ' + mode)
    binding = retail_elf_binding(image, FASTBOOT_WORDS)
    opening = b'movie/AT_OP01.sfd\0'
    offset = 0x990910 - ELF_VMA_BIAS
    if image[offset:offset + len(opening)] != opening:
        raise ValueError('title-opening filename witness drift')
    pcs = (0x14c8bc, 0x14cf00, 0x14cfe4, 0x14d05c)
    plan = NativePlan()
    for pc in pcs:
        plan.before(pc, FASTBOOT_WORDS[pc], 'at1_fastboot.hpp',
                    'ps2::at1_fastboot::session().before_instruction', 'cpu', 'pc', 'source_ram')
    encoded = plan.encode()
    return encoded, {'format': 'at1-native-plan-v1', 'elf': binding,
                  'opening_sha256': sha(opening), 'plan_sha256': sha(encoded),
                  'hooks': {event[1]: {'event': event[0], 'callee': event[4],
                                     'result': event[5], 'arguments': list(event[6:])}
                            for event in plan.events}}


def generate_native(mode, original, provenance, elf, translator, entries, *, run=None, cache=None):
    """Replay the admitted producer with a native plan; raw stays an independent oracle."""
    plan, receipt = plan_for(mode, plain_path(elf).read_bytes())
    if translator is None or entries is None:
        raise ValueError('native generation requires the admitted translator and entries')
    translator, entries = plain_path(translator), plain_path(entries)
    inputs = provenance['inputs']

    def identity():
        return {name: sha(path.read_bytes()) for name, path in
                (('translator', translator), ('entries', entries), ('elf', plain_path(elf)))}

    admitted = {name: inputs.get(name) for name in ('translator', 'entries', 'elf')}
    if identity() != admitted:
        raise ValueError('native generation producer differs from admitted raw translator/entries/ELF')
    flags = inputs.get('flags')
    if not isinstance(flags, list) or any(not isinstance(flag, str) for flag in flags):
        raise ValueError('native generation requires admitted translator flags')
    environment = {name: os.environ.get(name) for name in ('PS2_EE_COUNTDOWN', 'LD_LIBRARY_PATH', 'LD_PRELOAD')}
    if 'environment' in inputs and inputs['environment'] != environment:
        raise ValueError('native generation environment differs from admitted raw translator')
    receipt['translator_sha256'] = admitted['translator']
    receipt['instrumenter_sha256'] = sha(Path(__file__).read_bytes())

    def produce():
        with tempfile.TemporaryDirectory(prefix='at1-native-') as temporary:
            root = Path(temporary)
            plan_path = root / 'native-plan.tsv'
            plan_path.write_bytes(plan)
            output = root / 'generated'
            command = [str(translator), str(elf), '--entries', str(entries), *flags,
                       '--native-plan', str(plan_path), '--out', str(output)]
            if run is None:
                result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                if result.returncode:
                    raise ValueError('native generator failed: ' + result.stderr.decode(errors='replace'))
            else:
                run(command)
            emitted = read_inputs(output)
        if set(emitted) != {name for name in original if name.endswith(('.cpp', '.hpp'))}:
            raise ValueError('native generation unit inventory differs from raw translation')
        return {**original, **emitted}, receipt

    result = produce() if cache is None else cache.run(mode, original, produce,
        producer={'inputs': inputs, 'environment': environment, 'plan': sha(plan)})
    if (identity() != admitted or
            environment != {name: os.environ.get(name) for name in environment}):
        raise ValueError('native generation producer changed during invocation')
    return result
