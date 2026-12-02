"""Exercise real source display, status and acknowledgement owners with inert I/O."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]


def production_function(text, signature):
    start = text.index(signature)
    return text[start:text.index("\n}", start) + 2]


class NativeSourcePresentation(unittest.TestCase):
    def test_movie_scene_and_frame_ownership(self):
        renderer = (ROOT / "upstream/runtime/runtime/src/render/renderer.cpp").read_text()
        functions = "\n\n".join(production_function(renderer, signature) for signature in (
            "DisplayPicture display_picture() {",
            "static std::uint32_t submit_source_aspect(std::uint64_t frame)",
            "static void stamp_direct_present() {",
            "void post_present() {",
        ))
        fixture = (ROOT / "tests/rendering/presentation/native_source_presentation.cpp").read_text()
        source_state = renderer[renderer.index("int g_present_aspect = -1;"):
                                renderer.index("static std::uint32_t submit_source_aspect(")]
        fixture = fixture.replace("/*PRODUCTION_SOURCE_STATE*/", source_state)
        wide = (ROOT / "native/at1_widescreen.cpp").read_text()
        fixture = fixture.replace("/*PRODUCTION_MOVIE_OBSERVATION*/", "\n\n".join(
            production_function(wide, sig) for sig in ("void Patch::movie_packet()",
                                                       "void Patch::reset_presentation_timeline()")))
        with tempfile.TemporaryDirectory() as directory:
            temporary = Path(directory)
            source = temporary / "source-presentation.cpp"
            executable = temporary / "source-presentation"
            source.write_text(fixture.replace("/*PRODUCTION_OWNERSHIP*/", functions))
            subprocess.run([
                *shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1", "-g",
                "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                "-fno-sanitize-recover=all", "-no-pie",
                "-I" + str(ROOT / "native"),
                "-I" + str(ROOT / "upstream/runtime/host"),
                "-I" + str(ROOT / "upstream/runtime/runtime/include"),
                "-I" + str(ROOT / "upstream/runtime/runtime/src"),
                str(source), str(ROOT / "upstream/runtime/runtime/src/graphics_sync.cpp"),
                "-o", str(executable),
            ], check=True, timeout=90)
            for scenario in ("movie-scene", "disabled", "source-queue", "direct-present",
                             "missing-frame", "frame-open-failure", "hardware-events", "timeline-rewind"):
                with self.subTest(scenario=scenario):
                    subprocess.run([str(executable), scenario], check=True, timeout=15,
                                   env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})


if __name__ == "__main__":
    unittest.main()
