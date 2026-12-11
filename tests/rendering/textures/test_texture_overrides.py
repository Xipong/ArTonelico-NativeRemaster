"""SOURCE-only real Consumer/resolver tests, without original assets or a GPU.

Run: python -m unittest discover -s tests -p test_texture_overrides.py -v
Set AT1_HD_SANITIZE=1 for AddressSanitizer + UndefinedBehaviorSanitizer.
"""
from pathlib import Path
import json
import os
import shlex
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
GPU = ROOT / 'upstream/runtime/runtime/src/render/gpu'


class TextureOverrides(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shlex.split(os.environ.get('CXX', 'g++'))
        if not compiler or not shutil.which(compiler[0]):
            raise unittest.SkipTest('C++20 compiler unavailable')
        cls.temp = tempfile.TemporaryDirectory(prefix='at1-texture-overrides-')
        cls.addClassCleanup(cls.temp.cleanup)
        cls.root = Path(cls.temp.name)
        cls.binary = cls.root/'texture-overrides'
        flags = ['-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-pthread']
        if os.environ.get('AT1_HD_SANITIZE') == '1':
            flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                      '-fno-omit-frame-pointer', '-no-pie']
        command = [*compiler, *flags,
                   *['-I'+str(p) for p in (cls.root, GPU, ROOT/'native', ROOT/'src')],
                   str(ROOT/'tests/rendering/textures/native_texture_overrides_test.cpp'),
                   str(GPU/'at1_hd_textures.cpp'), '-o', str(cls.binary)]
        result = subprocess.run(command, capture_output=True, text=True, timeout=180)
        if result.returncode:
            raise RuntimeError(result.stdout + result.stderr)

    def run_case(self, mode):
        result = subprocess.run([str(self.binary), mode, str(self.root/mode)],
                                capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('TEXTURE_OVERRIDES PASS case='+mode, result.stdout)
        print(result.stdout.strip())

    def test_all_source_layer_combinations_and_lazy_lookup(self):
        self.run_case('precedence')

    def test_native_image_ownership_preserves_layer_selection_and_old_revisions(self):
        self.run_case('native-owned')

    def test_source_publications_retain_catalog_and_reject_shapes_before_lookup(self):
        self.run_case('source-publications')

    def test_native_working_set_survives_new_sources_and_aliases(self):
        self.run_case('native-working-set')

    def test_native_snapshots_own_pixels_palette_and_dds_crop(self):
        self.run_case('native-snapshots')

    def test_user_hd_streaming_preserves_draws_priorities_and_frame_publication(self):
        self.run_case('background')

    def test_background_pressure_keeps_visible_images_until_the_scene_stops_using_them(self):
        self.run_case('background-pressure')

    def test_installed_bank_preserves_source_views_mips_and_transactional_admission(self):
        self.run_case('localization-bank')

    def test_localization_startup_set_stays_resident_without_changing_precedence(self):
        self.run_case('localization-startup')

    def test_localization_aliases_share_payload_at_full_cap_without_sharing_identity(self):
        self.run_case('localization-aliases')

    def test_override_layers_preserve_payloads_and_metadata_within_budget(self):
        self.run_case('payload-layers')

    def test_background_arrivals_reuse_pinned_payloads_at_full_budget(self):
        self.run_case('payload-background')

    def test_payload_eviction_waits_for_every_alias_and_reloads_current_bytes(self):
        self.run_case('payload-eviction')

    def test_corrupt_high_priority_replacement_never_falls_through(self):
        self.run_case('corrupt')

    def test_pinned_cache_recovers_without_reconfigure(self):
        self.run_case('pressure')

    def test_palette_identity_and_historical_clut_keep_layer_selection_exact(self):
        self.run_case('palette')

    def test_invalid_roots_reconfigure_lifetime_and_generation(self):
        self.run_case('validation')

    def test_descriptor_populations_preserve_selected_results_and_refusals(self):
        self.run_case('descriptors')

    def test_incompatible_filenames_preserve_original_pixels_and_diagnostic_keys(self):
        self.run_case('filename-filter')

    def test_streamed_dds_preserves_base_payload_and_rejects_invalid_mip_extents(self):
        self.run_case('dds-stream')

    def test_cold_dds_intake_memory_is_bounded_by_base_payload(self):
        binary = self.root/'dds-intake'
        flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-pthread']
        if os.environ.get('AT1_HD_SANITIZE') == '1':
            flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                      '-fno-omit-frame-pointer', '-no-pie']
        command = [*shlex.split(os.environ.get('CXX', 'g++')),
                   *flags,
                   *['-I'+str(p) for p in (self.root, GPU, ROOT/'native', ROOT/'src')],
                   str(ROOT/'tests/rendering/textures/native_hd_dds_intake_bench.cpp'),
                   str(GPU/'at1_hd_textures.cpp'), '-o', str(binary)]
        compiled = subprocess.run(command, capture_output=True, text=True, timeout=180)
        self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
        result = subprocess.run([str(binary), str(self.root/'dds-intake-fixture'), '1024'],
                                capture_output=True, text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        data = json.loads(result.stdout)
        self.assertGreater(data['file_bytes'], data['base_bytes'])
        self.assertLessEqual(data['largest_allocation'], data['base_bytes'] + (64 << 10))
        self.assertLess(data['peak_live_bytes'], data['base_bytes'] + (64 << 10))
        print('DDS_INTAKE_ALLOCATION', json.dumps(data, sort_keys=True))

    def test_dds_header_admission_base_only_intake_and_file_mutation(self):
        self.run_case('intake')

    def test_cache_allocation_failures_preserve_residents_and_retry(self):
        self.run_case('allocation')



if __name__ == '__main__':
    unittest.main()
