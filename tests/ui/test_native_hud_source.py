"""Actual HUD post-store callbacks and instrumented stores, without retail data.

Tiny invented AOT units reuse the established instrumentation fixture. Only
their complete hashes are pinned inside this test; shipped retail pins are
unchanged. The compiled three-line seams come from the production transformer:
the original store, its host geometry observation, and the HUD source witness.
"""
from pathlib import Path
import importlib.util
import os
import re
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]


def module(path, name):
    spec = importlib.util.spec_from_file_location(name, path)
    loaded = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(loaded)
    return loaded


# PC, packet base register, byte offset, original value register, sprite source.
# These are the existing pinned store operands, including r17's second digit
# endpoint and the first untouched RGBA store in the solid bar leaf.
SITES = (
    (0x10F784, 13, 8, 14, "bar"), (0x10F7BC, 13, 8, 14, "bar"),
    (0x1149AC, 13, 48, 14, "c.r[17].w[0]"), (0x114A00, 13, 64, 14, "c.r[17].w[0]"),
    (0x114E98, 12, 48, 14, "c.r[17].w[0]"), (0x114F14, 12, 64, 14, "c.r[17].w[0]"),
    (0x115C58, 11, 48, 14, "c.r[16].w[0]"), (0x115C8C, 11, 64, 14, "c.r[16].w[0]"),
    (0x11A110, 19, 72, 14, "number"), (0x11A1B0, 19, 88, 17, "number"),
    (0x120C90, 15, 72, 17, "ld32(ld32((c.r[29].w[0] + 36u)))"),
    (0x120C98, 15, 88, 16, "ld32(ld32((c.r[29].w[0] + 36u)))"),
    (0x120590, 13, 72, 15, "0x49d7c8u"), (0x1205C0, 13, 88, 14, "0x49d7c8u"),
    (0x1209C8, 15, 72, 17, "0x49d7c8u"), (0x1209D0, 15, 88, 16, "0x49d7c8u"),
)


@pytest.fixture
def transformed(tmp_path, monkeypatch):
    fixtures = module(ROOT / "tests/test_widescreen_instrumentation.py", "_hud_source_aot_fixtures")
    wide = fixtures.wide
    folder = fixtures.put_sources(tmp_path / "invented-aot")
    files = {name: (folder / name).read_bytes() for name in wide.COMPOSITION_UNITS}
    monkeypatch.setattr(wide, "COMPOSITION_UNITS", {name: wide.sha(data) for name, data in files.items()})
    output, witnesses = wide.composition_transform(files, True)
    pairs = []
    delay_prefix = "{ const bool t = c.r[23].d[0] != c.r[15].d[0]; "
    delay_suffix = "  if (t) { goto L_00120724; } }"
    for name, data in output.items():
        lines = data.decode().splitlines()
        for index, line in enumerate(lines):
            if re.search(r"\.hud_(panel|number|bar)_store\(", line):
                assert index >= 2
                store, callback = lines[index - 2].strip(), line.strip()
                delay_slot = store.startswith(delay_prefix)
                if delay_slot:
                    assert name == "unit_0008.cpp" and callback.endswith(delay_suffix)
                    store = store.removeprefix(delay_prefix)
                    callback = callback.removesuffix(delay_suffix)
                assert store.startswith("st64(")
                pairs.append((name, store, lines[index - 1].strip(), callback, delay_slot))
    assert len(pairs) == len(SITES)
    functions, entries, edits = [], [], []
    for (unit, store, observer, callback, delay_slot), (pc, base, offset, value, sprite) in zip(pairs, SITES):
        assert delay_slot == (pc == 0x1205C0)
        address = f"(c.r[{base}].w[0] + {offset}u)"
        original = f"c.r[{value}].d[0]"
        assert f"{pc:08X}" in witnesses
        if sprite in ("bar", "number"):
            expression = f"{wide.SESSION}.party_{sprite}_xyz(c, {original})"
            expected = f"{wide.SESSION}.hud_{sprite}_store(c, {address}, {original});"
            kind, register = sprite, 0
        else:
            expression = f"{wide.SESSION}.party_panel_xyz(c, {sprite}, {original})"
            expected = f"{wide.SESSION}.hud_panel_store(c, {sprite}, {address}, {original});"
            match = re.fullmatch(r"c\.r\[(\d+)\]\.w\[0\]", sprite)
            kind, register = ("panel", int(match[1])) if match else ("frame", 0)
        assert store == f"st64({address}, {original});"
        assert observer == f"(void){expression};"
        assert callback == expected
        # Check every original byte when undoing these exact witness calls.
        src_store = f"    {store}\n"
        emitted = f"    {store}\n    {observer}\n    {callback}\n"
        if delay_slot:
            src_store = f"    {delay_prefix}{store}{delay_suffix}\n"
            emitted = f"    {delay_prefix}{store}\n    {observer}\n    {callback}{delay_suffix}\n"
        edits.append((unit, src_store, emitted))
        name = f"store_{pc:08x}"
        functions.append(f"void {name}(Cpu &c) {{\n    {store}\n    {observer}\n    {callback}\n}}\n")
        entries.append(f"Hook{{{name},Kind::{kind},{base},{offset},{value},{register},0x{pc:x}}}")
    generated = "".join(functions) + "const std::array hooks{\n" + ",\n".join(entries) + "\n};\n"
    return wide, files, output, generated, edits


def test_post_store_binding_and_inverse(transformed):
    wide, original, output, _, edits = transformed
    for name in ("unit_0003.cpp", "unit_0005.cpp", "unit_0006.cpp"):
        assert wide.composition_original(name, output[name].decode()) == original[name].decode()
    bar = output["unit_0003.cpp"].decode()
    body = bar[bar.index("L_0010F6A4:"):bar.index("L_0010F7E0:")]
    assert body.count(".hud_bar_store(") == 2
    assert body.count("st64((c.r[13].w[0] + 8u), c.r[14].d[0]);") == 3
    # The first (RGBA) store remains outside the two endpoint callbacks.
    assert body.index("st64((c.r[13].w[0] + 8u), c.r[14].d[0]);") < body.index(".party_bar_xyz(")
    # Unit 0008 has no inverse API; remove only the exact checked observations
    # and demand every original byte (stores/labels/budget/registers) back.
    restored = output["unit_0008.cpp"].decode().removeprefix(wide.INCLUDE)
    for unit, original_store, emitted in edits:
        if unit == "unit_0008.cpp":
            assert restored.count(emitted) == 1
            restored = restored.replace(emitted, original_store, 1)
    assert restored.encode() == original["unit_0008.cpp"]
    for name in ("unit_0003.cpp", "unit_0005.cpp", "unit_0006.cpp", "unit_0008.cpp"):
        changed = dict(original)
        changed[name] = original[name].replace(b"st64(", b"st32(", 1)
        with pytest.raises(ValueError, match="pinned composition unit SHA-256 drift"):
            wide.composition_transform(changed, True)


def test_actual_hud_source_and_store_callbacks(tmp_path, transformed):
    _, _, _, hooks, _ = transformed
    template = (ROOT / "tests/ui/native_hud_source_cpu.cpp").read_text()
    assert template.count("/* GENERATED_HUD_HOOKS */") == 1
    source = tmp_path / "native-hud-source.cpp"
    source.write_text(template.replace("/* GENERATED_HUD_HOOKS */", hooks))
    executable = tmp_path / "native-hud-source"
    subprocess.run([
        *shlex.split(os.environ.get("CXX", "g++")), "-std=c++20", "-O1", "-g",
        "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation",
        "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections", "-pthread",
        "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie",
        "-I" + str(ROOT / "native"), "-I" + str(ROOT / "upstream/runtime/runtime/include"),
        str(source), str(ROOT / "native/at1_widescreen.cpp"), "-o", str(executable),
    ], check=True, timeout=120)
    result = subprocess.run([str(executable)], capture_output=True, text=True, timeout=90,
                            env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0"})
    assert result.returncode == 0, result.stdout + result.stderr
    assert "16 actual instrumented store seams" in result.stdout
    assert "CPU/RAM unchanged, owned original/actual XYZ" in result.stdout
    assert "pointer source geometry PASS: real post-store -> Claims/Walker -> complete roster" in result.stdout
    assert "dialogue advance source PASS: six phases, identity XYZ at both display aspects" in result.stdout
    print(result.stdout)


def test_source_adapter_ownership():
    runtime = ROOT / "upstream/runtime"
    cmake = (runtime / "CMakeLists.txt").read_text()
    for name, folder in (("at1_widescreen.cpp", "src"), ("at1_widescreen.hpp", "include"), ("at1_hud_packets.hpp", "include")):
        assert (ROOT / "native" / name).is_file()
        assert not (runtime / "runtime" / folder / name).exists()
        assert "${AT1_NATIVE_SOURCE_DIR}/" + name in cmake
