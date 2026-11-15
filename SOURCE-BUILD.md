# Standalone source build

See docs/portable-package.md, section "Сборка из SOURCE".
Patched sources: upstream/runtime and upstream/gs.
The original SOURCE archive excludes game C++, ELF, ISO, libps2game.a and compiled localization. This Git repository additionally includes game-data/boot.elf, game-data/fonts.at1res and the compiled RU package under localization/ru-opening/.
Game code can be regenerated from the included exact boot.elf with the source toolchain. A runnable build still requires the full matching game data: disc.at1pak is intentionally not tracked. See game-data/README.md.
RU authoring requires your own disc and a separately supplied translation kit; the compiled RU files are not an editable source catalog/workbook. See localization/RU_OPENING.md.
