# Standalone source build

See docs/portable-package.md, section "Сборка из SOURCE".
Patched sources: upstream/runtime and upstream/gs.
The original SOURCE archive excludes game C++, ELF, ISO, libps2game.a and compiled localization. This Git repository additionally includes game-data/boot.elf, game-data/fonts.at1res and the compiled RU package under localization/ru-opening/.
Game code can be regenerated from the included exact boot.elf with the source toolchain. A runnable build requires matching component data (`disc.at1layout` and its named files), which are not tracked. See [game-data/README.md](game-data/README.md) for the one-time import.
RU authoring requires your own disc and a separately supplied translation kit; the compiled RU files are not an editable source catalog/workbook. See localization/RU_OPENING.md.

Native-only builds can enable `--texture-label-hooks`; the optional caption catalog is produced by `tools/build_native_labels.py`, and `tools/texture_label_editor.html` edits existing recipes offline. See docs/native-texture-labels.md. The external Rodin authoring font and its compiled glyph catalog are not included in SOURCE.

`config/runtime-text-binding.json` records the reviewed pre-commit development snapshot; it is not a timeless identity for every Git checkout. For a clean Git runtime, omit `--source-binding` when calling `tools/build_windows.py`. If a workflow requires an explicit binding, create a fresh one outside `upstream/runtime` with `tools/source_tree_binding.py snapshot --root upstream/runtime --output <new-binding.json>` and pass that path explicitly (`--source-binding` for the builder, `--runtime-binding` for the exporter). Never edit an old receipt to bless different sources. An extracted SOURCE archive uses its own source-manifest verification route described in docs/portable-package.md.
