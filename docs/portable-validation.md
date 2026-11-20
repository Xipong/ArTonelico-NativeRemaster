# Portable source validation

`tests/run_portable.py` runs the repository-local CPU, format, binding, build-cache
and export checks on Linux. It compiles real native components where their
dependencies are available in this repository. It also makes the untested scopes
explicit. It does not build or launch the complete game.

## Requirements and commands

Use Python 3.12 or newer, Git, CMake, Make, and a host C++20 compiler and standard
library supporting `std::format` (GCC 14 works). The Python dependencies are
`pytest`, `Pillow`, `numpy`, `fonttools`, and `openpyxl`. Install them into your
normal development environment or a dedicated virtual environment:

```sh
python3 -m venv /tmp/at1-test-venv
/tmp/at1-test-venv/bin/python -m pip install pytest Pillow numpy fonttools openpyxl
/tmp/at1-test-venv/bin/python tests/run_portable.py --list
/tmp/at1-test-venv/bin/python tests/run_portable.py --compiler g++ --output /tmp/at1-checks
```

Run these commands from the repository root. The output directory must be new;
the runner never reuses previous objects or results. Omitting `--output` creates
a fresh temporary directory. `--suite test_host_presentation.py` selects one
portable module; repeat `--suite` to select several. A missing dependency,
compiler failure, assertion failure, collection failure, or timeout produces a
nonzero runner exit. Tests are not retried with weaker assertions.

Each module gets its own `AGENT_RUN_DIR`, `AGENT_OUT_DIR`, `AGENT_OBJ_DIR`, and
`TMPDIR`. Inherited `AGENT_*`, `AT1_*`, and `PS2_*` overrides are cleared. The
runtime include/source variables then point to `upstream/runtime` in this
checkout, and `CXX` points to the selected compiler. This avoids depending on
the original developer's private directory layout or mixing artifacts from
different suites. No game saves are read or written.

`summary.json` records the selection, excluded modules and individual tests with
reasons, exact subprocess commands, results, timing, and reported skip reasons.
Each suite also has `pytest.log` and `results.xml`. Skipped checks are counted
separately; a module with no executed checks is labeled `skipped`. New test
modules are discovered automatically. The prerequisite inventory in the runner
must be updated when a formerly external fixture becomes repository-local.

## Rebuild the EE translator from source

The standalone EE translator can be built with GCC independently of the complete
runtime's Clang requirement. Add `--aot` to compile the seven canonical EE
translator sources and regenerate raw units from the profile-verified retail
ELF using the same bootstrap entry discovery as the production Windows build:

```sh
python3 tests/run_portable.py --compiler g++ --suite test_game_source_bindings.py \
  --aot --output /tmp/at1-ee-checks
```

The default input is `game-data/boot.elf`; `--elf /absolute/path/boot.elf` selects
another copy of the same verified version. A different or damaged ELF fails
before translation. The input is read-only. Output goes to `aot/generated-raw`.
The runner calls `build_windows.bootstrap_entries` to discover the executable
`.init` and `.fini` section entries, writes `bootstrap-entries.txt`, and supplies
it through the translator's `--entries` argument. These seeds affect reachable
code and direct-entry IDs in other units; unseeded output is not equivalent to
the production build even when the translator exits successfully.

The `aot/receipt.json` binds the actual ELF, compiler executable, translator
sources/headers, binding helpers, and generated files by SHA-256. It records the
discovered bootstrap values, seed-file digest, and complete build and translation
commands. Source, ELF and seed-file hashes are checked again after generation.
`aot/build.log` and `aot/generate.log` contain the complete subprocess output.

The generated raw output must also pass the existing resource instrumenter's
source validation: the original loader and allocator bodies and their direct
entry mappings must match the reviewed resource profile. The runner preserves
these strict pins and records the resulting binding. This check prevents a
successful but differently seeded AOT translation from being accepted.

Generation finishes before the selected test suites start. Its successful
receipt and raw directory are supplied only to this run's isolated environment,
so `test_native_system_menu.py` compares the recovered function with the unchanged
actual AOT body and `test_instrumentation_composition.py` executes the complete
transform chain from `NATIVE_TRANSFORMS` using the freshly built translator. Both verify
the exact input/source bindings. Without `--aot`, unavailable generation inputs
remain explicit skips. A failed translation fails the overall run while
independent CPU checks continue.

`test_native_slice_pipeline.py` is also included. Its current-source checks use
the checkout's runtime/native ADX sources, the fresh composed AOT tree and the
checked `game-data/fonts.at1res`. They execute the actual build driver and
source transforms, reject modified receipts/generated payloads, and verify
SOURCE/PLAYER export failures. Windows compilation and linking are explicitly
modeled at the fixture boundary; these tests do not produce a working PLAYER.
The genuine historical retained-cache assertion remains a separate test that
requires its original archive, runtime, ELF and compiler. Their absence is a
reported skip rather than substitution with a fresh or fabricated cache.

```sh
python3 tests/run_portable.py --compiler g++ --aot \
  --suite test_native_slice_pipeline.py --output /tmp/at1-native-slice-checks
```

The supplemental current-source run passed **9 tests**; the historical-cache
test was the only skip. It used the same validated translator receipt as the
broader portable run, but executed separately because that run's selection had
already been captured before this module was enabled.

This checks real instruction analysis, source generation and the resource hook's
source prerequisites. Compiling the full
generated program, linking the runtime, executing the game, and comparing its
output are separate requirements.

## Remaining platform and retail checks

The full discovery command remains `python -m pytest tests`. Some historical
suites require external SDKs, fixed private paths, frozen AOT outputs, source
translation packages, full RPK data, or prior retail captures. The portable runner
lists these exclusions rather than converting their failures into passes.
Other modules retain their existing explicit opt-in skips, which appear in the
report with their original reasons.

The complete runtime still requires Clang for its VU implementation; its CMake
guard must remain enabled. A native build additionally needs the actual selected
graphics/audio/window SDKs. Windows packaging requires the supported Windows
toolchain and interop environment described in [portable-package.md](portable-package.md).
Supplying a host GCC compiler to this runner does not make those paths portable.

Before accepting a renderer, text, input, audio or timing replacement, run the
corresponding retail scenarios with matched assets, settings, save state and
capture ranges. Check Japanese/Russian text, HD textures and CLUT behavior, menus,
dialogues, battles, FMV, sound, saves and live settings. Record median/p95/p99
frame times and separate original simulation cadence from host presentation.
Synthetic CPU checks and successful AOT generation provide no game FPS,
GPU-performance or visual-regression result.

## Audio and state compatibility checks

The portable selection includes `test_audio_cpu.py` and
`test_native_state_layout.py`. They use this checkout's production SPU2,
SoundPipe, `machine_state` body and resource session, with the selected host
compiler. Audio tests check PCM saturation, stereo polarity, callback partitioning,
the original IOP-to-PCM cadence and state round trips; the SPU2 and stereo cases
also run under UBSan. The state suite compares native writer/reader layouts with
the existing diagnostic readers, including v11/v12 and malformed pending resource
prefixes, using the unchanged repository `fonts.at1res` package.

These are CPU component checks: scheduler/device boundaries in the fixtures are
explicit, and they do not load user saves or certify live game audio. Windows
audio checks remain separately opt-in through `WINDOWS_CXX` and `WINDOWS_PYTHON`
(or `python.exe` on PATH) in a WSL environment; missing Windows interop is reported
as a skip by the portable run.

## Production GPU-owner checks without a GPU

The portable selection also includes the existing page-cache, pipeline/upload,
presentation acknowledgement, upload-batch, native HD, readback-profile and
shader-startup suites. Their fake C API fixtures compile the production owners
against the unmodified official WebGPU declarations in
`tests/vendor/wgpu-native/include`. These headers match the runtime's existing
wgpu-native `v29.0.1.1` pin and its exact webgpu-headers submodule. The vendor
manifest records upstream commits, Git blob IDs, SHA-256, byte counts and licenses.
No separately installed SDK is needed for these CPU fixtures. A caller can still
select another explicit header tree through `AT1_WGPU_ROOT` when running a suite
directly; the portable runner intentionally clears inherited overrides.

These checks cover production upload/cache ownership, invalidation and bitplanes,
submission order, present acknowledgement, device loss and the CPU-side shader
startup contract. The fixtures implement WGPU calls explicitly; they do not link
a WGPU library, run a graphics driver, execute WGSL on a GPU, render a game frame
or measure GPU time. The actual game build still needs its configured graphics
SDK and libraries. Existing source-capture/platform opt-ins remain explicit skips.
