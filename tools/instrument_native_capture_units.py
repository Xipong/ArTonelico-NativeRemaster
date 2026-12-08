"""Replace the authenticated 134420 tile author's graphics work with native RGB spans."""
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
    copy_code = elf[0x1348d0-0xff000:0x134964-0xff000]
    if hashlib.sha256(copy_code).hexdigest() != '9aeee7c9f28c2d2f49d180f2da51a7623150013961de870b593dab1e75430bf0':
        raise ValueError('native bank copy ELF source drift')
    copy_words = ','.join(str(byte) for byte in copy_code)
    return ('namespace {\n'
            f'const std::uint8_t native_capture_code[]{{{words}}};\n'
            'const ps2::at1_native_capture_source::CaptureGuard native_capture_guards[]{'
            '{0x134420u,native_capture_code}};\n'
            'const ps2::at1_native_capture_source::CaptureBinding native_capture_binding{native_capture_guards};\n'
            f'const std::uint8_t native_bank_copy_code[]{{{copy_words}}};\n'
            'const ps2::at1_native_capture_source::CaptureGuard bank_copy_guards[]{{0x1348d0u,native_bank_copy_code}};\n'
            'const ps2::at1_native_capture_source::CaptureBinding bank_copy_binding{bank_copy_guards};\n'
            '}\n')


def instrument_unit(source, elf):
    a, b = source.index('L_00134420:\n'), source.index('L_00134590:\n')
    if hashlib.sha256(source[a:b].encode()).hexdigest() != AOT_HASH:
        raise ValueError('native capture AOT source drift')
    first, last = source.index('L_001344AC:\n', a), source.index('L_00134538:\n', a)
    labels = re.findall(r'^(L_[0-9A-F]{8}):$', source[first:last], re.M)
    ns = 'ps2::at1_native_capture_source'
    body = ('L_001344AC:\n'
            f'    {ns}::capture_native_span(c,native_capture_binding);\n'
            '    goto L_00134538;\n')
    body += ''.join(label + ':\n' for label in labels[1:])
    body += f'    {ns}::retired_capture_continuation();\n'
    source = source[:first] + body + source[last:]
    start, end = source.index('L_001348D0:\n'), source.index('L_001349F8:\n')
    if hashlib.sha256(source[start:end].encode()).hexdigest() != 'ae9838ba1845e529bcd8efea65c04702d0b05eab53cc771f3c66f0e8a00f12aa':
        raise ValueError('native bank copy AOT source drift')
    row_label = 'L_001348EC:\n'
    source = source.replace(row_label, row_label + f'    {ns}::copy_bank_prefix(c,bank_copy_binding,true);\n', 1)
    block = 'L_00134900:\n'
    first_half = source.index(block)+len(block)
    second_half = source.index('    c.r[5].d[0] = ld64((c.r[15].w[0] + 32u));', first_half)
    # Four doublewords are always overwritten in r5-r8 by the second
    # half before the first suspension or return. Keep the original loads
    # for foreign/MMIO operands that cannot be represented as a RAM move.
    source = (source[:first_half] + f'    if (!{ns}::copy_bank_prefix(c,bank_copy_binding,false)) {{\n' +
              source[first_half:second_half] + '    }\n' + source[second_half:])
    source = source.replace('namespace gen {', 'namespace gen {\n' + binding(elf), 1)
    return '#include "at1_native_capture_source.hpp"\n' + source
