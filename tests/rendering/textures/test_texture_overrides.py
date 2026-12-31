"""SOURCE-only real Consumer/resolver tests, without original assets or a GPU.

Run: python -m unittest discover -s tests -p test_texture_overrides.py -v
Set AT1_HD_SANITIZE=1 for AddressSanitizer + UndefinedBehaviorSanitizer.
"""
import json
import os
import shlex
import shutil
import unittest

from native_fixture_build import NativeProgram, NativeTestCase, ROOT, WARNINGS, run_native

GPU = ROOT / 'upstream/runtime/runtime/src/render/gpu'


def override_program(source, *optimization):
    flags = (*optimization, *WARNINGS, '-pthread')
    # Only the intake probe prefixes allocations with a measurement header.
    # Keep allocation and deallocation in the same MinGW runtime for it.
    link = ('-static',) if os.name == 'nt' and source == 'native_hd_dds_intake_bench.cpp' else ()
    if os.environ.get('AT1_HD_SANITIZE') == '1':
        flags += ('-fno-omit-frame-pointer',)
    return NativeProgram(
        (ROOT / 'tests/rendering/textures' / source, GPU / 'at1_hd_textures.cpp'),
        includes=(GPU, 'native', 'src'), flags=flags, link=link,
        compiler='g++', sanitize_env='AT1_HD_SANITIZE', timeout=180,
    )


def override(mode):
    def execute(self):
        run_native(self.executable, mode, self.executable.parent / mode,
                   expect=('TEXTURE_OVERRIDES PASS case=' + mode,), timeout=60)
    return execute


class TextureOverrides(NativeTestCase):
    program = override_program('native_texture_overrides_test.cpp', '-O1', '-g')

    @classmethod
    def setUpClass(cls):
        compiler = shlex.split(os.environ.get('CXX', 'g++'))
        if not compiler or not shutil.which(compiler[0]):
            raise unittest.SkipTest('C++20 compiler unavailable')
        super().setUpClass()

    test_all_source_layer_combinations_and_lazy_lookup = override('precedence')
    test_native_image_ownership_preserves_layer_selection_and_old_revisions = override('native-owned')
    test_source_publications_retain_catalog_and_reject_shapes_before_lookup = override('source-publications')
    test_native_working_set_survives_new_sources_and_aliases = override('native-working-set')
    test_native_snapshots_own_pixels_palette_and_dds_crop = override('native-snapshots')
    test_user_hd_streaming_preserves_draws_priorities_and_frame_publication = override('background')
    test_background_pressure_keeps_visible_images_until_the_scene_stops_using_them = override('background-pressure')
    test_installed_bank_preserves_source_views_mips_and_transactional_admission = override('localization-bank')
    test_localization_startup_set_stays_resident_without_changing_precedence = override('localization-startup')
    test_localization_aliases_share_payload_at_full_cap_without_sharing_identity = override('localization-aliases')
    test_override_layers_preserve_payloads_and_metadata_within_budget = override('payload-layers')
    test_background_arrivals_reuse_pinned_payloads_at_full_budget = override('payload-background')
    test_payload_eviction_waits_for_every_alias_and_reloads_current_bytes = override('payload-eviction')
    test_temporary_io_failure_retries_without_changing_layers = override('retry-io')
    test_corrupt_high_priority_replacement_never_falls_through = override('corrupt')
    test_pinned_cache_recovers_without_reconfigure = override('pressure')
    test_palette_identity_and_historical_clut_keep_layer_selection_exact = override('palette')
    test_invalid_roots_reconfigure_lifetime_and_generation = override('validation')
    test_descriptor_populations_preserve_selected_results_and_refusals = override('descriptors')
    test_incompatible_filenames_preserve_original_pixels_and_diagnostic_keys = override('filename-filter')
    test_streamed_dds_preserves_base_payload_and_rejects_invalid_mip_extents = override('dds-stream')
    test_dds_header_admission_base_only_intake_and_file_mutation = override('intake')
    test_cache_allocation_failures_preserve_residents_and_retry = override('allocation')

    def test_cold_dds_intake_memory_is_bounded_by_base_payload(self):
        root = self.executable.parent
        binary = override_program('native_hd_dds_intake_bench.cpp', '-O2').build(root / 'dds-intake')
        result = run_native(binary, root / 'dds-intake-fixture', '1024', timeout=60)
        data = json.loads(result.stdout)
        self.assertGreater(data['file_bytes'], data['base_bytes'])
        self.assertLessEqual(data['largest_allocation'], data['base_bytes'] + (64 << 10))
        self.assertLess(data['peak_live_bytes'], data['base_bytes'] + (64 << 10))
        print('DDS_INTAKE_ALLOCATION', json.dumps(data, sort_keys=True))


if __name__ == '__main__':
    unittest.main()
