"""Coverage and failure propagation for the parallel CI entry points."""
from collections import Counter
import os
from pathlib import Path
import runpy
import subprocess
import sys
import textwrap
import threading
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[2]


class SourceOnlyShards(unittest.TestCase):
    def test_partition_covers_every_selected_node_without_splitting_modules(self):
        runner = runpy.run_path(str(ROOT / "tests/run_no_game.py"))
        selected = runner["GROUPS"]["runtime"]
        shard = runner["shard_selection"]
        parts = [shard(selected, (index, 5)) for index in range(5)]
        self.assertEqual(Counter(node for part in parts for node in part), Counter(selected))
        self.assertEqual(shard(selected, (0, 1)), selected)
        modules = [{node.split("::", 1)[0] for node in part} for part in parts]
        self.assertTrue(all(parts))
        self.assertFalse(any(modules[i] & modules[j] for i in range(5) for j in range(i)))
        for spec in ((0, 0), (5, 5), (0, len(selected) + 1)):
            with self.assertRaises(ValueError):
                shard(selected, spec)


class OrdinaryCiSelection(unittest.TestCase):
    def job(self, name):
        lines = (ROOT / ".github/workflows/rendering-components.yml").read_text()
        job = lines.split("\n  " + name + ":\n", 1)[1]
        import re
        return re.split(r"\n  [a-z][a-z-]+:", job, maxsplit=1)[0]

    def test_synthetic_cases_are_owned_by_source_only_gate(self):
        selected = runpy.run_path(str(ROOT / "tests/run_no_game.py"))["GROUPS"]["runtime"]
        for case in ("tests/rendering/presentation/test_visual_clock.py",
                     "tests/rendering/presentation/test_simulation_clock.py",
                     "tests/resources/test_asset_workspace_cli.py",
                     "tests/rendering/presentation/test_native_display_control.py::test_source_draws",
                     "tests/rendering/presentation/test_native_display_control.py::test_scene_demand"):
            self.assertEqual(selected.count(case), 1)
        self.assertNotIn("test_asset_workspace_cli.py", self.job("editor-acceptance"))
        bounds = self.job("native-boundaries-smoke")
        self.assertNotIn("test_visual_clock.py", bounds)
        self.assertNotIn("test_simulation_clock.py", bounds)
        self.assertIn("test_native_display_control.py::test_native_display_control_and_material_state", bounds)
        self.assertNotIn("test_native_display_control.py \\", bounds)

    def test_aot_smoke_partitions_the_original_suite_and_jump_cases(self):
        import re
        aot = self.job("native-aot-smoke-shards")
        selected = re.findall(r"^              (tests/[^\n]+\.py(?:::[a-zA-Z0-9_]+)?)$", aot, re.MULTILINE)
        expected = [
          "tests/rendering/geometry/test_native_model_visibility.py::test_original_model_cull_and_callers",
          "tests/rendering/geometry/test_qmap_atlas_transport.py",
          "tests/build_tools/test_game_source_bindings.py",
          "tests/build_tools/test_retail_native_pipeline.py",
          "tests/test_battle_reinforcement.py",
          "tests/test_battle_result_roster.py",
          "tests/test_hotaru_story_party.py",
          "tests/test_leaf_wallet.py",
          "tests/test_rest_talk_history.py",
          "tests/test_shurelia_school.py",
          "tests/test_soleil_stone.py",
          "tests/test_install_events.py",
          "tests/test_ocarina_event.py",
          "tests/resources/test_resource_archive_hook_count.py",
          "tests/resources/test_archive_service.py",
          "tests/rendering/geometry/test_room_appearance_order.py",
          "tests/rendering/geometry/test_world_resource_lifetimes.py",
          "tests/test_new_game_native_capture.py",
          "tests/rendering/presentation/test_native_capture_source.py",
          "tests/rendering/presentation/test_native_frame_finish.py",
          "tests/rendering/resources/test_vram_retirement.py",
          "tests/rendering/textures/test_native_texture_manager.py",
          "tests/runtime/test_ipu_output.py",
          "tests/ui/test_native_system_menu.py",
          "tests/ui/test_encounter_publication.py",
          "tests/runtime/test_deferred_ram_access.py",
          "tests/runtime/test_recompiler_indexed_jump_table.py"
        ]
        jump = "tests/runtime/test_recompiler_indexed_jump_table.py"
        self.assertCountEqual(selected, expected + [jump])
        self.assertIn("case-shard: 1/2", aot)
        self.assertIn("case-shard: 2/2", aot)
        self.assertIn("--prepared-aot", aot)

    def test_each_gpu_group_selects_its_own_oracle(self):
        gpu = self.job("native-gpu-smoke-shards")
        expected = {"ordering": "ci_renderer_smoke.sh", "motion": "run_native_motion_prefix_vulkan.py",
                    "effects": "test_native_rgb_surface_vulkan.py", "prepared": "--build-jobs 4 --workload prepared-vertices",
                    "field": "run_native_hw_z_vulkan.py --field", "qmap": "run_qmap_apron_vulkan.py"}
        self.assertIn("group: [" + ", ".join(expected) + "]", gpu)
        self.assertIn("--build-jobs 2 --workload prepared-vertices", self.job("native-gpu-shards"))
        for group, command in expected.items():
            body = gpu.split("if: matrix.group == '" + group + "'", 1)[1].split("\n      - name:", 1)[0]
            self.assertIn(command, body)


class WindowsSyntaxChecks(unittest.TestCase):
    def runner(self):
        with patch.object(sys, "path", [str(ROOT / "tools"), *sys.path]):
            return runpy.run_path(str(ROOT / "tools/check_windows_source.py"))

    def test_every_unit_is_checked_and_compiler_processes_overlap(self):
        runner = self.runner()
        sources = tuple(ROOT / f"source-{i}.cpp" for i in range(8))
        barrier = threading.Barrier(4)
        called = []
        lock = threading.Lock()

        def run(command, *, check):
            self.assertTrue(check)
            if command[-1] == "--version":
                return
            self.assertIn("-fsyntax-only", command)
            with lock:
                called.append(command[-1])
            barrier.wait(timeout=5)

        with patch.dict(runner["check"].__globals__, SOURCES=sources), patch("subprocess.run", side_effect=run):
            runner["check"]("compiler", jobs=4)
        self.assertCountEqual(called, sources)

    def test_a_single_failing_translation_unit_fails_parallel_command(self):
        runner = self.runner()
        sources = tuple(ROOT / f"source-{i}.cpp" for i in range(4))

        def run(command, *, check):
            self.assertTrue(check)
            if command[-1] == sources[2]:
                raise subprocess.CalledProcessError(1, command)

        with patch.dict(runner["check"].__globals__, SOURCES=sources), patch("subprocess.run", side_effect=run):
            with self.assertRaises(subprocess.CalledProcessError):
                runner["check"]("compiler", jobs=4)


class ExactModelPartition(unittest.TestCase):
    def test_definitions_and_dispatch_are_preserved_exactly(self):
        from tempfile import TemporaryDirectory
        from rendering.geometry.model_fixture_partition import ModelFunction, write_model_units
        functions = [
            ModelFunction("first", "Cpu &c", "L_00000010:\n    c.pc=16; return;\n"),
            ModelFunction("second", "Cpu &c,unsigned entry",
                          "switch(entry) {case 0x20: goto L_00000020; default: throw 1;}\n"
                          "L_00000020:\n    model_call(c, 0x40); return;\n", 0x20),
            ModelFunction("third", "Cpu &c", "    c.pc=48; return;\n"),
            ModelFunction("fourth", "Cpu &c", "    c.pc=64; return;\n"),
        ]
        names = {function.name for function in functions}
        with TemporaryDirectory() as work:
            folder = Path(work)
            sources = write_model_units(folder, functions, names)
            first = [source.read_text() for source in sources]
            second = [source.read_text() for source in write_model_units(folder, functions, names)]
            self.assertEqual(first, second)
            declarations = (folder / "model_visibility_aot.inc").read_text()
            self.assertEqual(declarations, "".join(function.declaration() for function in functions))
            joined = "".join(first)
            for function in functions:
                self.assertEqual(joined.count(function.definition()), 1)
            self.assertIn("void run(Cpu &c,unsigned entry=0x20);", declarations)
            self.assertNotIn("entry=0x20", joined)
            shape = write_model_units(folder, functions, names, partitions=1, stem="shape_packet")
            self.assertEqual(len(shape), 1)
            self.assertEqual((folder / "shape_packet_aot.inc").read_text(), declarations)
            self.assertEqual((folder / "model_visibility_aot.inc").read_text(), declarations)
            self.assertIn('#include "shape_packet_aot.inc"', shape[0].read_text())
            for function in functions:
                self.assertEqual(shape[0].read_text().count(function.definition()), 1)
            with self.assertRaises(ValueError):
                write_model_units(folder, functions[:-1], names)
            with self.assertRaises(ValueError):
                write_model_units(folder, functions + [functions[0]], names)


class SyntheticFixtureCache(unittest.TestCase):
    def test_compiler_launcher_only_applies_to_plain_objects(self):
        from native_fixture_build import compile_objects
        src = ROOT / "one.cpp"
        obj = ROOT / "scratch"
        with patch.dict(os.environ, NATIVE_CI_CCACHE="/usr/bin/ccache"), patch("subprocess.run") as run:
            compile_objects([src], ["clang++"], ["-O1"], obj, jobs=1)
            self.assertEqual(run.call_args.args[0][:3], ["/usr/bin/ccache", "clang++", "-O1"])
            compile_objects([src], ["clang++"], ["-O0"], obj, jobs=1, dependencies=True)
            self.assertEqual(run.call_args.args[0][:2], ["clang++", "-O0"])
        with patch.dict(os.environ, NATIVE_CI_CCACHE=""), patch("subprocess.run") as run:
            compile_objects([src], ["clang++"], ["-O1"], obj, jobs=1)
            self.assertEqual(run.call_args.args[0][:2], ["clang++", "-O1"])


class RequiredCiGates(unittest.TestCase):
    def gate_script(self, job):
        lines = (ROOT / ".github/workflows/rendering-components.yml").read_text().splitlines()
        start = lines.index("  " + job + ":") + 1
        for line in lines[start:]:
            if line and not line.startswith("    "):
                self.fail("missing gate script for " + job)
            if line.strip() == "run: |":
                offset = lines.index(line, start) + 1
                body = []
                for command in lines[offset:]:
                    if command.strip() and len(command) - len(command.lstrip()) <= len(line) - len(line.lstrip()):
                        break
                    body.append(command)
                return textwrap.dedent("\n".join(body))
        self.fail("missing gate script for " + job)

    def invoke_gate(self, job, **status):
        return subprocess.run(["bash", "-e", "-o", "pipefail", "-c", self.gate_script(job)],
                              env=dict(os.environ, **status), capture_output=True).returncode

    def test_gpu_requires_success_of_selected_matrix_only(self):
        defaults = dict(SCOPE_RESULT="success", FULL="false", RENDERER="success",
                        AOT="skipped", FULL_GPU="skipped", SMOKE_GPU="success")
        self.assertEqual(self.invoke_gate("native-gpu", **defaults), 0)
        for key in ("SCOPE_RESULT", "RENDERER", "SMOKE_GPU"):
            for status in ("failure", "cancelled", "skipped"):
                self.assertNotEqual(self.invoke_gate("native-gpu", **(defaults | {key: status})), 0)
        full = defaults | dict(FULL="true", AOT="success", FULL_GPU="success", SMOKE_GPU="skipped")
        self.assertEqual(self.invoke_gate("native-gpu", **full), 0)
        self.assertNotEqual(self.invoke_gate("native-gpu", **(full | {"FULL_GPU": "failure"})), 0)
        self.assertNotEqual(self.invoke_gate("native-gpu", **(full | {"AOT": "skipped"})), 0)

    def test_boundary_gate_keeps_source_only_and_selected_boundary_checks_required(self):
        defaults = dict(SCOPE_RESULT="success", FULL="false", SOURCE_ONLY="success",
                        SAVE="skipped", FULL_BOUNDARIES="skipped", SMOKE_BOUNDARIES="success")
        self.assertEqual(self.invoke_gate("native-boundaries", **defaults), 0)
        for key in ("SCOPE_RESULT", "SOURCE_ONLY", "SMOKE_BOUNDARIES"):
            for status in ("failure", "cancelled", "skipped"):
                self.assertNotEqual(self.invoke_gate("native-boundaries", **(defaults | {key: status})), 0)
        full = defaults | dict(FULL="true", SAVE="success", FULL_BOUNDARIES="success",
                               SMOKE_BOUNDARIES="skipped")
        self.assertEqual(self.invoke_gate("native-boundaries", **full), 0)
        for key in ("SOURCE_ONLY", "SAVE", "FULL_BOUNDARIES"):
            self.assertNotEqual(self.invoke_gate("native-boundaries", **(full | {key: "failure"})), 0)

    def test_aot_gate_requires_preparation_and_selected_workers(self):
        ordinary = dict(SCOPE_RESULT="success", FULL="false", PREPARED="success",
                        FULL_AOT="skipped", SMOKE_AOT="success")
        self.assertEqual(self.invoke_gate("native-aot", **ordinary), 0)
        for key in ("SCOPE_RESULT", "PREPARED", "SMOKE_AOT"):
            for status in ("failure", "cancelled", "skipped"):
                self.assertNotEqual(self.invoke_gate("native-aot", **(ordinary | {key: status})), 0)
        full = ordinary | dict(FULL="true", FULL_AOT="success", SMOKE_AOT="skipped")
        self.assertEqual(self.invoke_gate("native-aot", **full), 0)
        self.assertNotEqual(self.invoke_gate("native-aot", **(full | {"FULL_AOT": "failure"})), 0)

    def test_source_only_gate_requires_every_shard(self):
        self.assertEqual(self.invoke_gate("no-game", SCOPE_RESULT="success", RESULT="success"), 0)
        for status in ("skipped", "failure", "cancelled"):
            self.assertNotEqual(self.invoke_gate("no-game", SCOPE_RESULT="success", RESULT=status), 0)


if __name__ == "__main__":
    unittest.main()
