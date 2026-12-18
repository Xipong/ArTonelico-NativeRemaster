"""Exercise Qmap fog dispatch with the unmodified retail RGB filters."""
import hashlib

from native_fixture_build import NativeProgram, SANITIZERS, WARNINGS, run_native
from rendering.geometry.geometry_probe import ASAN, HERE, RUNTIME, original_inputs
from retail_render_probe import load_stage

CALLBACKS = (0x135644, 0x13578c, 0x13584c, 0x1358a8,
             0x135958, 0x1359f4, 0x135ac0, 0x135b4c)


def test_native_fog_rgb_matches_retail_aot(tmp_path):
    generated, elf = original_inputs()
    resource_profile = load_stage('resource_profile')
    from aot_stage import source_block as block
    image = resource_profile.validate_elf(elf.read_bytes(), resource_profile.load_profile())
    assert hashlib.sha256(image.read(0x135644, 0x135bdc-0x135644)).hexdigest() == \
        'd08642a1ee32891a5885a71e5fdfbef7c67bf7a6333066e3eee3df903712d47f'
    original = (generated / 'unit_000D.cpp').read_text()
    body = block(original, 0x135644, 0x135bdc)
    assert hashlib.sha256(body.encode()).hexdigest() == \
        '58045defdbb2c07f2372dea03e431029c56a2cd19c1eabfdd6b541267ad7db5a'
    dispatch = ''.join(f'case 0x{pc:x}: goto L_{pc:08X};' for pc in CALLBACKS)
    (tmp_path / 'native_fog_original.inc').write_text(
        'static void original(ps2::Cpu &c) { using namespace ps2; switch(c.pc) {' +
        dispatch + 'default: std::abort();}\n' + body + '}\n')
    program = NativeProgram(
        (HERE / 'native_fog_callbacks_cpu.cpp',), (RUNTIME, 'native', 'upstream/runtime/engine/include', tmp_path),
        ('-O1', '-g', '-mavx2', '-ffp-contract=off', *SANITIZERS, *WARNINGS, '-Wno-unused-label'),
        compiler='clang++',
    )
    run_native(program.build(tmp_path / 'native-fog-callbacks'), elf, environment=ASAN,
               expect=('all 8 source callbacks match',), timeout=60)
