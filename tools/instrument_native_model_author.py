"""Opt-in private HiP author observer; does not alter any original branch/call."""
from hashlib import sha256

UNIT_SHA = '46abb7e92b6ceceedb507c0f23714fb57d11f68a04654c794a962810ada55872'
ELF_SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
ANCHOR = '    { c.r[31].sd[0] = static_cast<std::int32_t>(0x00337E98u); set32(c.r[6], 0u + 8u);'
HOOK = '    ps2::at1_native_model_author::pre_vif(c);\n'
INCLUDE = '#include "at1_native_model_author.hpp"\n'


def instrument(source: bytes, elf: bytes) -> bytes:
    if sha256(source).hexdigest() != UNIT_SHA or sha256(elf).hexdigest() != ELF_SHA:
        raise ValueError('unsupported private HiP author input')
    text = source.decode('ascii')
    if text.count(ANCHOR) != 1:
        raise ValueError('HiP source hook drift')
    return (INCLUDE + text.replace(ANCHOR, HOOK + ANCHOR, 1)).encode('ascii')
