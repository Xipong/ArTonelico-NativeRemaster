"""Native HD CPU/fake-CAPI acceptance. No GPU/window/game or original pack writes.
Run via scripts/agent-storage run --task at-hd -- scripts/agent-python -m unittest discover -s .../tests -p test_native_hd.py -v
Set AT1_HD_ISOLATE_CANONICAL=1 to test canonical HD sources in an owned runtime
source snapshot before the parent stages them; this does not certify live staging.
"""
from pathlib import Path
import os
import shlex
import re
import subprocess
import shutil
import unittest

P = Path(__file__).resolve().parents[1]
W = Path('/home/xipong/agent-work-main')
R = Path(os.environ.get('AT1_RUNTIME_ROOT', P / 'upstream/runtime'))
G = R / 'runtime/src/gs/gpu'
WGPU = Path(os.environ.get('AT1_WGPU_ROOT', P / 'tests/vendor/wgpu-native'))

class NativeHD(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        global R, G
        cls.out = Path(os.environ['AGENT_OUT_DIR'])
        if os.environ.get('AT1_HD_ISOLATE_CANONICAL') == '1':
            # CPU-only source overlay, never stage into the parent's live runtime.
            # This verifies the canonical candidate, NOT its production adoption.
            isolated = Path(os.environ['AGENT_OBJ_DIR']) / 'hd-runtime'
            for part in ('runtime/src', 'runtime/include'):
                shutil.copytree(R/part, isolated/part)
            shutil.copyfile(R/'CMakeLists.txt', isolated/'CMakeLists.txt')
            # gpu.cpp's native presentation boundary is a relative host include.
            (isolated/'host').mkdir()
            shutil.copyfile(R/'host/presentation.hpp', isolated/'host/presentation.hpp')
            R = isolated
            G = R/'runtime/src/gs/gpu'
            for name in ('at1_dds.hpp', 'at1_dds_file.hpp'):
                shutil.copyfile(P/'native'/name, G/name)
            shutil.copyfile(P/'upstream/runtime/runtime/src/gs/gpu/at1_hd_xxhash.h', G/'at1_hd_xxhash.h')
            for name in ('at1_hd_textures.cpp', 'at1_hd_textures.hpp', 'at1_hd_gpu.inc', 'replacement_stream.hpp'):
                shutil.copyfile(P/'upstream/runtime/runtime/src/gs/gpu'/name, G/name)
            shutil.copyfile(P/'src/pcsx2_replacement_key.hpp', G/'pcsx2_replacement_key.hpp')
        cls.flags = ['-std=c++20', '-O1', '-g', '-DPS2_GPU', '-ffp-contract=off', '-pthread',
                     '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections', '-Wall', '-Wextra',
                     '-Werror', '-Wno-unused-function', '-Wno-missing-field-initializers']
        if os.environ.get('AT1_HD_SANITIZE') == '1':
            cls.flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
        cls.includes = ['-I'+str(p) for p in (cls.out, G, R/'runtime/src', R/'runtime/include', P/'native', P/'src', P/'tests', WGPU/'include')]
        cls.binary = cls.compile(P/'tests/native_hd_cpu.cpp', 'native-hd')

    @classmethod
    def compile(cls, fixture, name):
        binary = cls.out/name
        cmd = [*shlex.split(os.environ.get('CXX', 'clang++')), *cls.flags, *cls.includes,
               str(fixture), str(G/'at1_hd_textures.cpp'), '-o', str(binary)]
        p = subprocess.run(cmd, capture_output=True, text=True, timeout=180)
        if p.returncode:
            raise RuntimeError(p.stdout+p.stderr)
        return binary

    def run_binary(self, binary, args=(), mode=0, code=0):
        env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
        env['PS2_GPU_SUBMIT_THREAD'] = str(mode)
        proc = subprocess.run([str(binary), *map(str,args)], env=env, capture_output=True, text=True, timeout=90)
        self.assertEqual(proc.returncode, code, proc.stdout+proc.stderr)
        print(proc.stdout.strip())
        return proc

    def test_real_native_source_palette_key_dds_and_arena_consumer(self):
        for mode in (0,1,2):
            with self.subTest(mode=mode):
                p = self.run_binary(self.binary, [self.out/f'fixture-{mode}'], mode)
                self.assertIn('NATIVE_HD_CPU PASS', p.stdout)
                self.assertIn('native HD planner: PASS (background=1,', p.stdout)

    def test_resident_dds_reuse_across_submits(self):
        for mode in (0,1,2):
            with self.subTest(mode=mode):
                p = self.run_binary(self.binary, ['--resident', self.out/f'resident-{mode}'], mode)
                self.assertIn('NATIVE_HD_RESIDENT PASS', p.stdout)

    def test_gpu_residency_does_not_pin_cpu_cache_or_reuse_expired_identity(self):
        for mode in (0,1,2):
            with self.subTest(mode=mode):
                p = self.run_binary(self.binary, ['--resident-pressure', self.out/f'resident-pressure-{mode}'], mode)
                self.assertIn('NATIVE_HD_RESIDENT_PRESSURE PASS', p.stdout)

    def test_source_lifetime_hash_cache(self):
        binary = self.compile(P/'tests/native_hd_source_cache_cpu.cpp', 'hd-source-cache')
        p = self.run_binary(binary, [self.out/'source-cache'])
        self.assertIn('NATIVE_HD_SOURCE_CACHE PASS', p.stdout)

    def test_bitplane_hazard_and_write_coherence(self):
        binary = self.compile(P/'tests/native_hd_bitplanes_cpu.cpp', 'hd-bitplanes')
        for phase in ('planner', 'writes', 'masks'):
            with self.subTest(phase=phase):
                p = self.run_binary(binary, [phase, self.out/('bitplanes-'+phase)])
                self.assertIn('NATIVE_HD_BITPLANES PASS', p.stdout)

    def test_invalidation_partial_wrap_copy_reset_and_endpoint_bounds(self):
        p = self.run_binary(self.binary, ['--invalidation', self.out/'invalidation'])
        self.assertIn('native HD invalidation: PASS (5 formats', p.stdout)

    def test_unchanged_no_pack_upload_copy_readback_and_presentation(self):
        binary = self.compile(P/'tests/gpu_upload_batch_cpu.cpp', 'hd-no-pack-regression')
        for case in ('bulk','ring','hazards','ordering','aspect'):
            for mode in ((0,1,2) if case in ('bulk','ordering','aspect') else (0,)):
                self.run_binary(binary,[case],mode)

    def test_production_wgsl_bc_and_fractional_sampling_arithmetic(self):
        # Literal mechanical lowering of this bounded snippet, not a WGSL parser
        # or proof of backend acceptance. No hand-copied BC decoder under test.
        text = re.sub(r'//[^\n]*', '', (G/'hwdraw.wgsl').read_text())
        names = ('unpack', 'pc_hd_wrap', 'pc_hd_rgb565', 'pc_hd_decode', 'pc_hd_tap',
                 'pc_hd_texture', 'pc_hd_linear', 'pc_round_sample', 'pc_hd_sample')
        # Top-level closing braces own their own line in the shipped shader.
        def definition(start):
            found = re.search(rf'^{start}.*?^\}}', text, re.M | re.S)
            if found is None:
                self.fail(f'No shader definition for {start}')
            return found[0]
        definitions = [definition(r'struct SceneTexture \{')+';']
        definitions += [definition(rf'fn {name}\(') for name in names]
        text = '\n'.join(definitions).replace('vec3<u32>', 'U3')
        text = re.sub(r'(?m)^(\s+)(\w+): ([\w<>]+),$', r'\1\3 \2;', text)
        def function(m):
            params = re.sub(r'(\w+): ([\w<>]+)', r'\2 \1', m[2])
            return m[3]+' '+m[1]+'('+params+') {'
        text = re.sub(r'fn (\w+)\(([^)]*)\) -> ([\w<>]+) \{', function, text)
        text = re.sub(r'\b(?:let|var) (\w+)\s*=', r'auto \1 =', text)
        text = re.sub(r'case (\d+u) \{', r'case \1: {', text)
        text = text.replace('default {', 'default: {').replace('switch m {', 'switch (m) {')
        self.assertNotRegex(text, r'\b(fn|let|var|override)\b')
        (self.out/'native_hd_sampling_cpu.hpp').write_text(text)
        binary = self.compile(P/'tests/native_hd_sampling_cpu.cpp', 'hd-sampling')
        p = self.run_binary(binary)
        self.assertIn('NATIVE_HD_SAMPLING_CPU PASS', p.stdout)

    def test_device_loss_callback_and_terminal_owner_guards(self):
        binary = self.compile(P/'tests/native_hd_device_lost_cpu.cpp', 'hd-device-loss')
        for op in ('submit','configure','present','redraw','worker','threaded'):
            p = self.run_binary(binary,[op],mode=1 if op=='threaded' else 0,code=1)
            self.assertIn('device lost reason=',p.stderr)
            self.assertIn('terminal device loss: refusing further native GPU work',p.stderr)
        source = (G/'gpu.cpp').read_text()
        self.assertIn('dd.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowSpontaneous;',source)
        self.assertIn('dd.deviceLostCallbackInfo.callback = on_device_lost;',source)

    @unittest.skipUnless(os.environ.get('AT1_HD_READONLY_PACK'), 'set AT1_HD_READONLY_PACK for supplied pack read-only intake')
    def test_readonly_supplied_pack_normalization_and_one_real_dds(self):
        p = self.run_binary(self.binary,['--readonly-pack',os.environ['AT1_HD_READONLY_PACK']])
        self.assertIn('NATIVE_HD_READONLY_PACK PASS indexed=4807',p.stdout)

    def test_canonical_staging_and_shader_contract(self):
        for name in ('at1_dds.hpp','at1_dds_file.hpp'):
            self.assertEqual((P/'native'/name).read_bytes(), (G/name).read_bytes(), name)
        self.assertEqual((P/'upstream/runtime/runtime/src/gs/gpu/at1_hd_xxhash.h').read_bytes(), (G/'at1_hd_xxhash.h').read_bytes())
        for name in ('at1_hd_textures.cpp', 'at1_hd_textures.hpp', 'at1_hd_gpu.inc', 'replacement_stream.hpp'):
            self.assertEqual((P/'upstream/runtime/runtime/src/gs/gpu'/name).read_bytes(), (G/name).read_bytes())
        self.assertEqual((P/'src/pcsx2_replacement_key.hpp').read_bytes(), (G/'pcsx2_replacement_key.hpp').read_bytes())
        shader = (G/'hwdraw.wgsl').read_text()
        self.assertEqual(shader.count((P/'native/at1_hd_sampling.wgsl').read_text().strip()), 1)
        hwdraw = (G/'hwdraw.cpp').read_text()
        # The native draw owner now bounds the eight-word table and validates
        # the selected row before enabling the replacement pipeline constant.
        self.assertRegex(hwdraw, r'constexpr std::size_t hd_words=8;\s*'
                                 r'const bool table_fits=hd_table==~0u \|\| '
                                 r'\(hd_table<=arena.size\(\) && b.setup_count<=\(arena.size\(\)-hd_table\)/hd_words\);\s*'
                                 r'if\(!table_fits\) \{refuse\("replacement table bounds"\);return;\}')
        self.assertRegex(hwdraw, r'if \(hd_table != ~0u\) \{\s*record = hd_table \+ r\[0\]\*hd_words;\s*'
                                 r'const auto h = arena.subspan\(record, hd_words\);\s*if \(h\[0\] != ~0u\) \{\s*'
                                 r'if \(\(s\[0\] & 2u\) == 0 \|\| !scene_replacement_payload\(h, hd_table\)\)\s*'
                                 r'return fail\("replacement image bounds or format"\);\s*rgba8 = h;\s*l.scene_rgba8 = true;')
        self.assertIn('w[42] = record;', hwdraw)
        self.assertIn('bool scene_rgba8 = false;', hwdraw)
        self.assertIn('override PC_SCENE_RGBA8: bool = false;', shader)
        self.assertRegex(hwdraw, r'k\[6\].key = sv\("PC_SCENE_RGBA8"\);\s*k\[6\].value = l.scene_rgba8 \? 1.0 : 0.0;')
        sample = shader[shader.index('} else if (PC_SCENE_RGBA8) {'):]
        self.assertRegex(sample, r'let image = setups\[b \+ 42u\];\s*let format = scene_arena\[image\+7u\];\s*'
                                 r'if \(format == 0x204u \|\| format == 0x404u\) \{[\s\S]+?t = pc_owned_sample\('
                                 r'[\s\S]+?\} else if \(material[^\n]+\{\s*t = pc_hd_material\('
                                 r'[^\n]+\s*\} else \{\s*t = pc_hd_sample\([^\n]+\s*\}\s*'
                                 r'\} else if \(\(flags & F_BILINEAR\) == 0u\)')
        self.assertIn('if (!PC_SCENE_RGBA8 && setups[b+52u]!=0u', shader)
        gpu = (G/'gpu.cpp').read_text()
        self.assertIn('record_scene_input(b,lb,hd_offset);', gpu)
        self.assertIn('hw::scene_batch(batch,mip_selection,material,{g_arena.data(),g_arena.size()});', gpu)
        self.assertIn('rs.code = sv(kHwShader);', hwdraw)
        self.assertIn('g_hd.configure(os::env("PS2_NATIVE_TEXTURES"),', gpu)
        self.assertNotIn('gs::memory()', (P/'upstream/runtime/runtime/src/gs/gpu/at1_hd_textures.cpp').read_text())
        # The slot-independent byte stream and hash library are source-pinned.
        cmake = (R/'CMakeLists.txt').read_text()
        self.assertIn('runtime/src/gs/gpu/at1_hd_textures.cpp', cmake)
        self.assertRegex(cmake, r'-DSRC=\S*/runtime/src/gs/gpu/hwdraw\.wgsl\s+\S+\s+-DNAME=kHwShader\b')

if __name__ == '__main__':
    unittest.main()
