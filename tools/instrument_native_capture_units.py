"""Replace the authenticated 134420 tile author's graphics work with native RGB reads."""
import hashlib
import re

FIRST, LAST = 0x134420, 0x134590
ELF_HASH = '056f457634e4748da4d35a0bd08bd9fe6a4d175a9b6e647ba571b81650a1ab4e'
AOT_HASH = 'bef6ddd68d91e9177edb6af4d7e2ae7e1b0957b90041aa1ef9f87b8f5f33b9cd'


def binding(elf):
    code = elf[FIRST-0xff000:LAST-0xff000]
    if hashlib.sha256(code).hexdigest() != ELF_HASH:
        raise ValueError('native capture ELF source drift')
    words = ','.join(str(byte) for byte in code)
    return ('namespace {\n'
            f'const std::uint8_t native_capture_code[]{{{words}}};\n'
            'const ps2::gs::at1_new_game_transition::CaptureGuard native_capture_guards[]{'
            '{0x134420u,native_capture_code}};\n'
            'const ps2::gs::at1_new_game_transition::CaptureBinding native_capture_binding{native_capture_guards};\n'
            '}\n')


def instrument_unit(source, elf):
    a, b = source.index('L_00134420:\n'), source.index('L_00134590:\n')
    if hashlib.sha256(source[a:b].encode()).hexdigest() != AOT_HASH:
        raise ValueError('native capture AOT source drift')
    first, last = source.index('L_001344AC:\n', a), source.index('L_00134538:\n', a)
    labels = re.findall(r'^(L_[0-9A-F]{8}):$', source[first:last], re.M)
    ns = 'ps2::gs::at1_new_game_transition'
    body = ('L_001344AC:\n'
            f'    {ns}::capture_native_tile(c,native_capture_binding);\n'
            '    goto L_00134538;\n')
    body += ''.join(label + ':\n' for label in labels[1:])
    body += f'    {ns}::retired_capture_continuation();\n'
    source = source[:first] + body + source[last:]
    source = source.replace('namespace gen {', 'namespace gen {\n' + binding(elf), 1)
    return '#include "at1_native_capture_source.hpp"\n' + source
