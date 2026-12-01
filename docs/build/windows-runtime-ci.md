# Private Windows runtime build

Run **Private Windows runtime artifact** manually from Actions, with the exact
40-character commit SHA to build. That commit must contain this workflow and
`tools/ci_windows_runtime.py`. Branch names and moving tags are rejected. A new
push does not change an in-flight build. No automatic push/PR trigger is added.

The job is limited to private repositories, `contents: read`, and a 180-minute
Windows 2022 runner. It uses two compiler jobs. Standard private runners have
2 CPUs, 8 GB RAM and 14 GB SSD; the first full compilation may exceed available
disk/time. Actions quota/billing and permitted-actions settings still apply.
No larger runner, spending-limit change, release or repository write is requested.

Dependencies are fixed official GitHub releases, checked by SHA-256 before any
execution: llvm-mingw 20260616 UCRT x64, CMake 3.31.8, Ninja 1.13.2,
SDL2 2.32.10, Rust 1.93.0, and the project-owned direct wgpu-hal adapter from `native/hal/Cargo.lock`. Action implementations are commit-pinned.
Python 3.13.9 is selected with commit-pinned setup-python. Toolchain/dependency identities and
the source commit are recorded in `build-receipt.json`.
wgpu license files and a conservative full Cargo.lock dependency notice superset
are fetched from pinned upstream sources and checksum-verified registry archives.
Missing workspace notices are recovered only from the exact upstream commit bound
inside the verified crate archive, using the reviewed SHA256-pinned legal-file
inventory in `tools/ci_wgpu_legal_pins.json`. No unauthenticated GitHub tree API
or access token is needed. Unknown upstreams or missing legal texts fail closed.
Runtime/IPU and LLVM/MinGW notices are included explicitly. The artifact includes the dual-license text from the pinned `stb_truetype` header in `notices/stb_truetype-LICENSE.txt`.

CI uses the [same ordered native transformations as the local builder](native-only-pipeline.md), including FMV. It builds fresh game/runtime archives, not binaries from an old release. The retail ELF already present in this
private repository is verified by its exact hash and is used only during build.

The 7-day Actions artifact is a **runtime binary bundle**, not a full PLAYER:
`ArTonelico.exe` with its embedded entrypoint, SDL/compiler DLLs, notices and a receipt. Upload is
success-only and an explicit artifact allowlist rejects extra files. No disc,
ELF, imported resources, generated game C++, archive caches, localization or font
files/catalogs are included. Existing licensed assets/config/localization and
user-owned game data must be supplied separately in a fresh matching PLAYER copy.

For battle captions build the matching `AT1LBL3` catalog and add `menu.at1labels` locally. [Catalog build](../localization/native-texture-labels.md#compile-and-use)

```text
ArTonelico.exe --language ru-opening --native-battle-names 1 --native-battle-commands 1
```

CI checks the embedded player `--help` through an actual Windows process, compiles/runs the
caption preparation and source-function fixtures, and validates canonical
source ownership. The retail caption consumer test is explicitly skipped without its
private catalog. CI does **not** run the game, GPU rendering, sound or a complete
Windows installed-data/input test suite. A green build is not visual acceptance.

Offline workflow/packaging checks:

```text
python -m unittest discover -s tests/build_tools -p test_ci_windows_runtime.py
```

The direct CMake recipe is based on `docs/build/portable-package.md`; the workstation
`agent-storage` wrappers are intentionally not required on GitHub's runner.
