"""Compile the same retail block before and after the production sample transform."""
from native_compilation_fixture import compilation


def write_stereo_block_oracle(directory, body):
    native = compilation('audio').files['unit_00B0.cpp'].decode()
    begin = native.index('L_003C0418:\n')
    native = native[begin:native.index('    set32(c.r[6], ld32((c.r[29].w[0] + 20u)));', begin)]
    source = ''.join(
        f'namespace {name} {{using namespace ps2; void run(Cpu &c) {{'
        + code + 'L_003C06AC: return;}}\n'
        for name, code in [('original_block', body), ('native_block', native)]
    )
    (directory / 'native_adx_real_aot.inc').write_text(source)
