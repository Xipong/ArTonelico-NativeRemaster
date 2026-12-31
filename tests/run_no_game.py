"""Strict source-only acceptance selections; pytest owns execution and reporting."""
import argparse
import os
from pathlib import Path
import shlex
import shutil
import sys

ROOT = Path(__file__).resolve().parents[1]
CORE = (
    "tests/rendering/presentation/test_compare_native_recording_bench.py",
    "tests/rendering/presentation/test_presentation_handoff.py",
    "tests/runtime/test_lzr_rejection.py",
    "tests/runtime/test_published_lease.py",
    "tests/rendering/presentation/test_visual_clock.py",
    "tests/rendering/presentation/test_scene_raster.py",
    "tests/rendering/presentation/test_ordered_render_journal.py",
    "tests/rendering/geometry/test_native_model_visibility.py::test_sparse_depth_bucket_order",
    "tests/rendering/geometry/test_native_model_visibility.py::test_native_model_collection_across_resumes",
    "tests/input/test_native_input_events.py::test_timeline",
    "tests/input/test_native_controller.py::test_native_controller_host",
    "tests/input/test_native_pc_mouse.py::NativePcMouse::test_presented_pc_row_consumer",
)
RUNTIME = CORE + (
    "tests/runtime/test_lzr_codec.py",
    "tests/runtime/test_iop_event_delivery.py",
    "tests/resources/test_archive_residency.py",
    "tests/resources/test_archive_service.py::test_archive_warm_worker_and_demand_publication",
    "tests/audio/test_native_mono_archive.py::test_stalled_archive_preserves_music_refills",
    "tests/audio/test_native_mono_archive.py::test_synchronous_prefix_waits_at_vblank_without_stalling_host",
    "tests/audio/test_native_mono_archive.py::test_music_restore_awaits_only_initial_pcm_per_live_lane",
    "tests/audio/test_native_mono_archive.py::test_voice_and_music_restore_share_admission",
    "tests/audio/test_native_mono_archive.py::test_resident_first_music_block",
    "tests/audio/test_native_mono_archive.py::test_released_music_chunk_refills_without_another_mixer_poll",
    "tests/audio/test_native_mono_archive.py::test_music_retires_at_exact_or_partial_chunk_end",
    "tests/audio/test_native_mono_archive.py::test_cancelled_music_skips_orphan_decode",
    "tests/audio/test_native_mono_archive.py::test_partial_prefix_and_replaced_voice",
    "tests/resources/test_asset_workspace_cli.py",
    "tests/resources/test_native_disc_resources.py::NativeDiscResources",
    "tests/build_tools/test_composition_delivery.py::test_source_archive_rejects_missing_or_changed_resource_importer",
    "tests/test_component_disc_reader.py::test_installed_file_reads",
    "tests/test_component_disc_reader.py::test_short_component_read_does_not_publish_and_can_retry",
    "tests/test_component_disc_reader.py::test_layout_admits_more_directories_than_the_admission_cache",
    "tests/test_component_disc_reader.py::test_installed_program_bytes",
    "tests/test_component_disc_reader.py::test_installed_rejects_incoherent_roster",
    "tests/test_component_disc_reader.py::test_layout_refuses_invalid_sources",
    "tests/test_component_disc_reader.py::test_refuses_filesystem_redirects",
    # The complete module also checks callers in the retail ELF.
    "tests/test_native_file_io.py::test_real_file_reads_and_existing_fd_state",
    "tests/test_native_file_io.py::test_bounded_whole_files_and_actual_module_consumer",
    "tests/test_native_file_io.py::test_native_post_open_truncation_is_not_zero_filled",
    "tests/test_native_file_io.py::test_iopheap_method_body_reads_and_publishes_mirrored_memory",
    "tests/test_native_file_io.py::test_iopheap_short_read_publishes_only_completed_chunks_and_closes_fd",
    "tests/runtime/test_graphics_sync.py",
    "tests/runtime/test_ee_hotload.py",
    "tests/runtime/test_deferred_ram_access.py",
    "tests/runtime/test_replay_journal.py::test_checkpoints_keep_their_original_positions",
    "tests/runtime/test_native_state_layout.py::test_state_restore_and_rollback_timeline_without_retail_package",
    "tests/runtime/test_native_movie_subtitles.py",
    "tests/rendering/textures/test_native_image_resources.py",
    "tests/rendering/textures/test_qmap_sheet.py",
    "tests/rendering/resources/test_world_retirement_lookup.py",
    "tests/rendering/textures/test_native_image_views.py",
    "tests/rendering/textures/test_native_texture_program.py",
    "tests/rendering/textures/test_texture_overrides.py::TextureOverrides::test_source_publications_retain_catalog_and_reject_shapes_before_lookup",
    "tests/rendering/materials/test_source_material_program.py",
    "tests/rendering/geometry/test_room_visibility.py",
    "tests/runtime/test_native_movie_stream.py::test_unbound_layout_cannot_enable_movie_route",
    "tests/rendering/presentation/test_native_display_control.py::test_source_draws",
    "tests/rendering/presentation/test_native_display_control.py::test_scene_demand",
    "tests/rendering/presentation/test_native_clock.py",
    "tests/ui/test_native_dialogue_ink.py",
    "tests/ui/test_native_text_flow.py",
    "tests/test_story_corpus_index.py",
    "tests/test_review_dialogue.py",
    "tests/test_native_text_plan.py",
    "tests/ui/test_native_settings_schema.py",
    "tests/ui/test_native_pc_window.py::NativePcWindow::test_retail_chrome_glyph_canvas_and_source_hit_bounds",
    "tests/input/test_native_input_protocol.py",
    "tests/input/test_native_input_events.py::test_live_and_recorded_controller_ticks",
    "tests/input/test_input_contracts.py::test_pointer_presentation_retirement",
    "tests/input/test_keymap_atomic_file.py",
    "tests/input/test_public_control_defaults.py",
    "tests/input/test_keycap_rebind.py",
    "tests/audio/test_audio_codec_boundary.py",
    "tests/audio/test_player_music_pack.py::test_authored_pack_probes_and_decodes_selected_window[checker-16]",
    "tests/audio/test_player_music_pack.py::test_authored_pack_probes_and_decodes_selected_window[checker-24]",
    "tests/audio/test_player_music_pack.py::test_flac_damage_after_loop_is_reported_on_full_decode[checker]",
)
VULKAN = (
    "tests/rendering/presentation/test_present_capture.py",
    "tests/rendering/textures/test_native_texture_cache.py",
)
if sys.platform.startswith("linux"):
    RUNTIME += ("tests/ui/test_portable_guest_font.py",
                "tests/test_retail_workload_clock.py::OverlayTest",
                "tests/runtime/test_ee_icache.py::test_ee_pending",
                "tests/runtime/test_vu0_runtime.py",
                # Needs SDL2 development files, supplied by the source-only job.
                "tests/rendering/presentation/test_simulation_clock.py",
                # Inject partial writes and late edits at the POSIX fsync boundary.
                "tests/ui/test_player_settings_atomic_io.py",
                # Exercise POSIX directory handles with synthetic disc images.
                "tests/resources/test_component_data_import.py",
                "tests/resources/test_component_data_package.py")

GROUPS = {"core": CORE, "runtime": RUNTIME, "vulkan": VULKAN}


def shard_selection(selected, shard):
    """Keep a module and every selected node together on one isolated runner."""
    index, count = shard
    modules = tuple(dict.fromkeys(node.split("::", 1)[0] for node in selected))
    if not 0 <= index < count <= len(modules):
        raise ValueError(f"invalid shard {index}/{count} for {len(modules)} modules")
    assigned = set(modules[index::count])
    return tuple(node for node in selected if node.split("::", 1)[0] in assigned)


def shard_spec(value):
    try:
        index, count = map(int, value.split("/"))
    except ValueError as exc:
        raise argparse.ArgumentTypeError("expected INDEX/COUNT") from exc
    if not 0 <= index < count:
        raise argparse.ArgumentTypeError("require 0 <= INDEX < COUNT")
    return index, count


class RequireExecuted:
    """A missing dependency, xfail or skip is not acceptance evidence."""
    def __init__(self):
        self.skipped = set()

    def pytest_collectreport(self, report):
        if report.skipped:
            self.skipped.add(report.nodeid)

    def pytest_runtest_logreport(self, report):
        if report.skipped or getattr(report, "wasxfail", None):
            self.skipped.add(report.nodeid)

    def pytest_sessionfinish(self, session, exitstatus):
        if self.skipped:
            if exitstatus == 0:
                session.exitstatus = 1
            terminal = session.config.pluginmanager.get_plugin("terminalreporter")
            if terminal:
                terminal.write_sep("=", "Unexecuted required source-only checks")
                for name in sorted(self.skipped):
                    terminal.write_line(name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--group", choices=GROUPS, default="runtime")
    parser.add_argument("--compiler", default=os.environ.get("CXX") or "clang++")
    parser.add_argument("--vulkan-sdk", type=Path,
                        default=Path(os.environ.get("AT1_LINUX_VULKAN_ROOT", ROOT / "build/vulkan-sdk")))
    parser.add_argument("--junitxml", type=Path)
    parser.add_argument("--shard", type=shard_spec, default=(0, 1),
                        help="Zero-based module shard INDEX/COUNT (default: all tests)")
    parser.add_argument("--list", action="store_true")
    args = parser.parse_args()
    try:
        selected = shard_selection(GROUPS[args.group], args.shard)
    except ValueError as exc:
        parser.error(str(exc))
    if args.list:
        print("\n".join(selected))
        return 0
    if sys.platform != "linux" or sys.maxsize < (1 << 32):
        parser.error("source-only acceptance requires 64-bit Linux")
    if sys.flags.optimize:
        parser.error("Python assertions must be enabled")
    compiler = shlex.split(args.compiler)
    if not compiler or not shutil.which(compiler[0]):
        parser.error("a C++20 compiler is required")
    if args.group == "runtime" and (not shutil.which("g++") or not shutil.which("ffmpeg")):
        parser.error("runtime acceptance requires g++ and ffmpeg")
    sdk = args.vulkan_sdk.resolve()
    if args.group == "vulkan" and not (sdk / "lib/libat1_vulkan.so").is_file():
        parser.error("build the native Vulkan SDK or pass --vulkan-sdk; no fake GPU backend")
    xml = args.junitxml.resolve() if args.junitxml else None
    # Do not let an installed game, external AOT, or another checkout silently
    # satisfy the source-only contract. Explicit SDK is the only AT1 input.
    for key in list(os.environ):
        if key.startswith(("AGENT_", "AT1_", "PS2_", "PYTEST_")) or key in (
            "WINDOWS_CXX", "PYTHONOPTIMIZE",
        ):
            del os.environ[key]
    os.environ.update(CXX=args.compiler, PYTEST_DISABLE_PLUGIN_AUTOLOAD="1",
                      PYTHONDONTWRITEBYTECODE="1")
    if args.group == "vulkan":
        os.environ["AT1_LINUX_VULKAN_ROOT"] = str(sdk)
    os.chdir(ROOT)
    import pytest
    options = ["-q", "-rs", "-p", "no:cacheprovider", *selected]
    if xml:
        options.append("--junitxml=" + str(xml))
    return pytest.main(options, plugins=[RequireExecuted()])


if __name__ == "__main__":
    raise SystemExit(main())
