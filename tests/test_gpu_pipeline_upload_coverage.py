"""Bounded CPU-only production planner/consumer proof, no GPU/game/window.

Run through scripts/agent-storage. Instrumentation is one increment in the real
uploads_overlap; the historical control changes only emit_pre's grouping loop.
"""
import hashlib
import json
import os
from pathlib import Path
import shlex
import subprocess
import unittest
from test_gpu_upload_batch import PROJECT, RUNTIME, WGPU
from test_gpu_present_ack import scope

OLD_GROUPING = '''    std::size_t i = 0;
    while (i < g_pre.size()) {
        const PreOp &first = g_pre[i];
        const bool clut = g_pre[i].clut;
        std::size_t j = i + 1;
        while (j < g_pre.size() && g_pre[j].clut == clut) {
            bool overlap = false;
            if (!clut)
                for (std::size_t k = i; k < j && !overlap; ++k) overlap = uploads_overlap(g_pre[k], g_pre[j]);
            if (overlap) break;
            ++j;
        }
'''


class GPUPipelineUploadCoverageCPU(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.out = Path(os.environ['AGENT_OUT_DIR'])
        cls.source = (RUNTIME / 'runtime/src/gs/gpu/gpu.cpp').read_text()
        cls.binaries = {}
        cls.metrics = []

    @classmethod
    def tearDownClass(cls):
        (cls.out / 'gpu-pipeline-coverage-result.json').write_text(json.dumps({
            'scope': 'CPU production upload planner + fake WebGPU C API; not GPU pixel or native timing acceptance',
            'gpu_cpp_sha256': hashlib.sha256(cls.source.encode()).hexdigest(),
            'fixture_sha256': hashlib.sha256((PROJECT / 'tests/gpu_pipeline_upload_coverage_cpu.cpp').read_bytes()).hexdigest(),
            'metrics': cls.metrics,
        }, indent=2) + '\n')

    @classmethod
    def compile(cls, variant='candidate'):
        if variant in cls.binaries:
            return cls.binaries[variant]
        source = cls.source
        if variant == 'baseline':
            original = scope(source, 'void emit_pre() {')
            prefix, suffix = original.split('        const std::uint32_t count =', 1)
            replacement = 'void emit_pre() {\n' + OLD_GROUPING + '        const std::uint32_t count =' + suffix
            source = source.replace(original, replacement, 1)
        elif variant == 'unsafe':
            old = 'const bool separate = covered && j - i >= kCoverageFrom && coverage.add(op);'
            if source.count(old) != 1:
                raise AssertionError('broad-phase bypass control did not match')
            source = source.replace(old, 'const bool separate = covered;', 1)
        marker = 'bool uploads_overlap(const PreOp &a, const PreOp &b) {'
        if source.count(marker) != 1:
            raise AssertionError('operation counter did not match the production predicate')
        source = source.replace(marker, 'std::uint64_t gpu_pipeline_overlap_checks = 0;\n'
                                'std::uint64_t gpu_pipeline_coverage_words = 0, gpu_pipeline_coverage_clears = 0;\n' + marker +
                                '\n    ++gpu_pipeline_overlap_checks;', 1)
        source = source.replace('void clear() { cells.fill(0); }',
                                'void clear() { ++gpu_pipeline_coverage_clears; cells.fill(0); }', 1)
        source = source.replace('auto &used = cells[row * 2 + word];',
                                '++gpu_pipeline_coverage_words; auto &used = cells[row * 2 + word];', 1)
        overlay = cls.out / variant
        target = overlay / 'gs/gpu/gpu.cpp'
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(source)
        binary = overlay / 'gpu-pipeline-coverage-cpu'
        flags = ['-std=c++20', '-O2', '-g', '-ffp-contract=off', '-DPS2_GPU',
                 '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                 '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
                 '-Wno-missing-field-initializers', '-pthread']
        if os.environ.get('AT1_GPU_PIPELINE_SANITIZE') == '1':
            flags += ['-O1', '-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
        command = [*shlex.split(os.environ.get('CXX', 'clang++')), *flags,
                   '-I' + str(overlay), '-I' + str(RUNTIME / 'runtime/src/gs/gpu'),
                   '-I' + str(RUNTIME / 'runtime/src'), '-I' + str(RUNTIME / 'runtime/include'),
                   '-I' + str(WGPU / 'include'), str(PROJECT / 'tests/gpu_pipeline_upload_coverage_cpu.cpp'),
                   str(RUNTIME / 'runtime/src/gs/gpu/at1_hd_textures.cpp'), '-o', str(binary)]
        p = subprocess.run(command, capture_output=True, text=True, timeout=180)
        if p.returncode:
            raise RuntimeError(p.stdout + p.stderr)
        cls.binaries[variant] = binary
        return binary

    def run_case(self, case, mode=0, variant='candidate', failure=False):
        env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
        env['PS2_GPU_SUBMIT_THREAD'] = str(mode)
        if variant == 'baseline':
            env['AT1_PIPELINE_BASELINE'] = '1'
        p = subprocess.run([str(self.compile(variant)), case], env=env,
                           capture_output=True, text=True, timeout=45)
        self.assertEqual(p.returncode, 1 if failure else 0, p.stdout + p.stderr)
        if failure:
            self.assertIn('upload dispatch partition changed', p.stderr)
        else:
            self.assertIn('GPU pipeline coverage CPU: PASS', p.stdout)
        print(variant, p.stdout.strip(), p.stderr.strip())
        for line in p.stdout.splitlines():
            if line.startswith('{'):
                self.metrics.append(json.loads(line))

    def test_1120_production_records_operation_count_and_cpu_witness(self):
        self.run_case('witness')
        self.run_case('witness', variant='baseline')

    def test_real_image_producers_identical_partition_records_and_vram(self):
        for mode in (0, 1, 2):
            with self.subTest(mode=mode):
                self.run_case('producer', mode)
        self.run_case('producer', variant='baseline')

    def test_partial_image_clut_history_alias_local_copy_and_readback(self):
        for mode in (0, 1, 2):
            with self.subTest(mode=mode):
                self.run_case('ordering', mode)
        self.run_case('ordering', variant='baseline')

    def test_unsafe_coordinate_only_coalescing_is_rejected(self):
        self.run_case('producer', variant='unsafe', failure=True)


if __name__ == '__main__':
    unittest.main()
