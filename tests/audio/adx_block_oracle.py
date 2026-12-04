"""Compile the same retail block before and after the production sample transform."""
from instrument_audio_units import ADX_PAIRS, replace_adx_pair


def write_stereo_block_oracle(directory, body):
    native = replace_adx_pair(body, ADX_PAIRS['unit_00B0.cpp'])
    source = ''.join(
        f'namespace {name} {{using namespace ps2; void run(Cpu &c) {{'
        + code + 'L_003C06AC: return;}}\n'
        for name, code in [('original_block', body), ('native_block', native)]
    )
    (directory / 'native_adx_real_aot.inc').write_text(source)
