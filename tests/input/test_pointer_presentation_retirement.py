"""A skipped source image must not erase the next menu draw or presentation."""
from pathlib import Path
import os
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def test_pointer_presentation_retirement(tmp_path):
    dependencies = "\n".join(line for line in (ROOT / "native/at1_desktop_pointer.hpp").read_text().splitlines()
                             if line.startswith("#include"))
    source = (ROOT / "tests/input/pointer_presentation_retirement.cpp").read_text()
    fixture = tmp_path / "retirement.cpp"
    fixture.write_text(source.replace("/*COORDINATOR_DEPENDENCIES*/", dependencies))
    sources = ("pointer", "pointer_runtime", "crafting_pointer", "dialogue_pointer", "recipe_pointer",
               "items_pointer", "items_categories", "items_confirmation", "items_target", "shop_pointer",
               "battle_pointer", "input_prompts", "desktop_pointer", "system_menu", "widescreen")
    for name in ("dialogue_pointer", "desktop_pointer", "items_pointer", "recipe_pointer", "shop_pointer"):
        for suffix, folder in (("hpp", "include"), ("cpp", "src")):
            path = f"at1_{name}.{suffix}"
            assert (ROOT / "native" / path).read_bytes() == (ROOT / "upstream/runtime/runtime" / folder / path).read_bytes()
    binary = tmp_path / "retirement"
    subprocess.run([*shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1", "-g",
                    "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections", "-pthread",
                    "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie",
                    "-Wno-deprecated-declarations", "-I" + str(ROOT / "native"),
                    "-I" + str(ROOT / "upstream/runtime/host"),
                    "-I" + str(ROOT / "upstream/runtime/runtime/include"), str(fixture),
                    *(str(ROOT / "native" / f"at1_{name}.cpp") for name in sources), "-o", str(binary)],
                   check=True, timeout=180)
    result = subprocess.run([str(binary)], check=False, capture_output=True, text=True, timeout=30,
                            env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
    assert result.returncode == 0, result.stdout + result.stderr
    assert "pointer presentation retirement PASS:" in result.stdout
