"""Real native dialogue painter with controlled RAM/font/output boundaries."""
if __name__ == '__main__':
    import sys
    from pathlib import Path
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from native_fixture_build import NativeProgram, NativeTestCase, native_case, SECTIONS, SANITIZERS, ROOT
from native_ui_text_build import ui_text_sources


class NativeDialogueInk(NativeTestCase):
    program = NativeProgram(
        ('tests/ui/native_dialogue_ink_cpu.cpp', *ui_text_sources(ROOT)),
        includes=('native', 'upstream/runtime/runtime/include'),
        flags=('-O1', '-g', *SECTIONS, *SANITIZERS),
        link=('-Wl,--gc-sections',), compiler='g++', timeout=90,
    )
    environment = {'ASAN_OPTIONS': 'detect_leaks=0'}

    test_centered_card_compensates_fixed_count_once = native_case('centered-widget')
    test_cache_capacity_never_changes_supported_glyphs = native_case('glyph-capacity')
    test_immutable_coverage_preserves_dynamic_draw_parameters = native_case('coverage-parameters')
    test_empty_reveal_completes_the_placement_without_a_canvas = native_case('empty-reveal')
    test_full_source_dialogue_canvas = native_case(cases=(('wide',), ('tall',), ('full-source',)))
    test_repeated_dialogue_respects_fade_position_and_refused_draws = native_case('stable-ink')
    test_translated_text_respects_source_edits_and_font_changes = native_case('translated-source-proof')
    test_speaker_pixels_follow_text_face_tint_and_position = native_case('speaker-ink')
    test_saved_dialogue_continuation = native_case('saved-continuation')
    test_local_scale_follows_the_authored_line_height_and_reset = native_case('local-scale')
    test_normal_dialogue_cells_preserve_fine_stroke_coverage = native_case('fine-coverage')
    test_selected_dialogue_profile_does_not_leak_into_stock_labels = native_case('selected-dialogue-profile')
    test_refused_owned_draw_never_replays_source = native_case(cases=(
        ('refused-receipt',), ('allocation-refusal',), ('submit-allocation-refusal',)))


if __name__ == '__main__':
    import unittest
    unittest.main()
