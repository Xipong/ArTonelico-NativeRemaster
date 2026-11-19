> Historical checkpoint: this document records its original revision. The current supported build and removed routes are described in [native-only-pipeline.md](native-only-pipeline.md). Commands for retired backends below are not current instructions.

# Ar tonelico: кратчайший путь к нативному static recomp

**Срез источников: 2026-11-14 (MSK); исследование исходников, не результат запуска игры.** Командные блоки проверены `bash -n`, 17 ссылок сверены с task-local citation ledger в памяти; сборка и запуск не выполнялись.

## Решение

Рекомендую **exoteric33/ps2-native-recomp**, revision **`5d1ebbcf133cb3c31df75a294dbe38e30734c1ce`** (2026-11-13). Локальный read-only checkout `/home/xipong/agent-work-main/toolchains/ps2-native-recomp` проверен: именно этот HEAD, без изменений. Это EE R5900 → C++ → отдельный native executable, не RetroArch/libretro-обёртка. Runtime содержит HLE kernel, интерпретатор IOP/IRX, SPU2/IPU и собственный GS; известные VU-программы тоже можно AOT-компилировать. Полного отказа от эмуляции остальных устройств это не означает.[1]

**Самый быстрый первый шаг сейчас — Linux headless AOT + PPM-кадр, без новых загрузок**, используя существующие Clang/CMake/Make; затем Windows windowed build с существующим llvm-mingw. На текущем PATH Linux нет Ninja, SDL2 dev и `vulkaninfo`; `pkg-config` не находит SDL2/Vulkan. Это блокирует стандартный `setup.sh`/оконный путь, но **не** прямую CMake/Make сборку software-GS/headless: SDL2 optional, wgpu включается только при наличии скачанной библиотеки.[5] Ни компиляция, ни пригодность WSL Vulkan мной не проверялись.

Upstream сообщает о полном прохождении God of War II и о запуске Persona 4 / Nocturne / Tales of the Abyss; **Ar tonelico в прочитанной таблице нет**, целевые поиски подтверждённого порта не дали. Поэтому это лучший проверяемый кандидат, а не обещание совместимости. Сам автор пока измеряет скорость ниже PCSX2: «быстрее» здесь означает быстрее получить первый native execution, не больше FPS.[1]

## Сравнение

| База / зафиксированный revision | Практическая граница | Выбор |
|---|---|---|
| **exoteric33/ps2-native-recomp `5d1ebbcf133cb3c31df75a294dbe38e30734c1ce`** | Готовая disc→EE/VU translation→native build/explore цепочка; Linux/Windows, wgpu Vulkan/DX12, SDL2, оригинальные IRX, звук/видео/карта. Есть live-native compilation пропущенного EE-кода.[1][2] | **Первая попытка**; достаточно исходного диска, без ручной карты функций Ghidra. |
| snuri00/ps2-web-recomp `d8a0a452274447b8e1da984bba1a82f7716e3e8f` | Имеет настоящий Linux native `--native-only`, а не только WASM. Но пропущенный EE-код может исполняться интерпретатором; Windows-путь менее готов, чем в exoteric fork.[16] | Сравнительная база, не первый перенос. |
| ran-j/PS2Recomp `e5636981a1c9de368f6b71e819c3dc188dfedbf4` | ELF→C++, Ghidra map/TOML, ручная интеграция generated code. Runtime прямо признаёт partial hardware/stubs и плохую GS/VU производительность.[12] | Не кратчайший путь до картинки/звука. |
| w1284603830/PS2Recomp-Fixer `c5a71482dd99f1351bd1ac9d9549098645ddf12c` | PCSX2 GS DX11/12, microVU, SPU2, IPU, threaded IOP; в основе ran-j `eb8688b`. Нужны собственная карта функций и проверенные game/revision profiles; reference Dawn of Dreams не доказывает другой game port.[13][14] | **Резерв**, если exoteric упрётся в GS/IOP/audio. Лучше готовая аппаратная база, чем писать свой runtime, но дороже в bring-up. |

## Диски: что действительно поддерживается

- `port.sh`: `.iso`, `.bin`, `.cue`, `.img`, `.zip`, `.7z`; ISO9660, включая распознавание второй DVD9 ISO9660 volume. Обычный ISO на Linux symlink, на Windows hardlink либо исходный путь — без обязательной копии.[2][3]
- **2352 raw поддерживается**: `disc.py iso` вырезает 2048 data bytes с offset 16 для Mode 1, 24 для Mode 2/Form 1. В репозитории есть synthetic roundtrip cases для обоих, CUE, ZIP, 2048 `.bin`, и data+audio suffix. Я прочитал тесты, не запускал их.[3][4]
- CUE обработка **не полноценная многотрековая**: берётся первый `FILE`, `TRACK`/`INDEX`/pregap не интерпретируются; raw conversion стартует с начала файла и останавливается на первом секторе без sync. Audio tracks не сохраняются. Не обещать поддержку multi-file CUE, 2448/subchannel, Mode 2/Form 2 или сложного pregap.[3]
- **Данный BIN 3,155,197,952 bytes кратен 2048 (1,540,624 sectors), но не 2352 (остаток 1,712)**. Это сильная подсказка cooked DVD image с расширением `.bin`, **не доказательство**: родитель должен проверить PVD `01 CD001` на offset `16*2048`, SYSTEM.CNF и CUE. Если cooked подтверждён, дать этот же файл как `--disc`; не создавать ещё 3.16 GB только ради расширения `.iso`. Вызов `port.sh` с `.bin` иначе сделает полную копию через conversion.[2][3]
- Build pipeline требует `BOOT2` из SYSTEM.CNF и в этой версии **отказывает boot ELF в подкаталоге**. Новый runner ISO-boot умеет подкаталоги — это различие build/launch, не универсальная поддержка всего конвейера. При нестандартном prototype layout использовать уже извлечённый ELF напрямую.[2][6]
- `.BIN.ENC` PS2 Classic не вход этого runtime; не трогать. Идентичность prototype не выводить из имени «2006-9-20» или названия коллекции.

## Загрузки и место

| Путь | Дополнительные данные |
|---|---|
| Linux первый headless/software-GS | **0 downloads**, если существующий Clang проходит C++20/vector/`<format>` probe. Java/Ghidra, BIOS, Rust, Emscripten не нужны.[5] |
| Linux оконный upstream путь | wgpu-native **v29.0.1.1, 15,962,605 bytes ≈15.96 MB**, плюс отсутствующие Ninja/SDL2 dev и рабочий Vulkan driver. Размер distro packages отдельно не измерен.[9] |
| Windows с имеющимися shared build tools | wgpu **15,532,029**, SDL2 **2.32.10 — 14,260,563**, optional DXC **v1.9.2609 — 32,287,592 bytes**. Итого setup downloads **62,080,184 bytes ≈62.08 MB**; без DXC ≈29.79 MB. Размеры — metadata официальных release assets, архивы не скачивались.[9][10][11] |
| Windows app «с нуля» | README оценивает tools примерно **312 MB**. Здесь не нужен `bootstrap.ps1`/winget: shared llvm-mingw/CMake/Ninja уже есть.[1] |
| Fixer | Уже по lock только dependency archives с указанным size **61,264,770 bytes**, ещё **плюс** SDL2, PCSX2 git для microVU и FFmpeg; этот subtotal не полный download estimate. Нужен MSVC/Windows SDK, существующий llvm-mingw не считать проверенной заменой.[14][15] |

Для первого generated-code/build дерева зарезервировать ориентировочно **0.3–1 GB** (плановый диапазон, не замер Ar tonelico); upstream sibling даёт порядок 300 MB на game build. Конверсия raw потребует отдельный cooked image; архив + распакованный BIN + cooked ISO способны утроить носители. Использовать уже извлечённый input, не повторную распаковку 7z.[16]

## Первые команды: Linux, read-only upstream, без установки

**Параметры от родителя:** `AT_ISO` — абсолютный путь к проверенному cooked image (может оканчиваться `.bin`); `AT_ELF` — абсолютный путь к реальному boot ELF из SYSTEM.CNF. Не подставлять выдуманный serial. Ниже source-checked runbook, **не исполненная мной сборка**. Make generator выбран специально вместо отсутствующего Ninja; software GS/отсутствие окна — первый bring-up, не конечный игровой режим.[5]

```bash
# Задать AT_ISO и AT_ELF фактическими путями после extraction/identity check.
: "${AT_ISO:?absolute cooked image path}" "${AT_ELF:?absolute extracted boot ELF path}"
env AT_ISO="$AT_ISO" AT_ELF="$AT_ELF" \
/home/xipong/agent-work-main/scripts/agent-storage run --task at-first \
  --keep out/native.log --keep out/misses.txt \
  --keep out/shots/frame_00300.ppm --keep out/shots/frame_00600.ppm \
  -- bash -c '
set -euo pipefail
SRC=/home/xipong/agent-work-main/toolchains/ps2-native-recomp
ROOT="$AGENT_RUN_DIR"; cxx_tools=1
. "$SRC/scripts/cxx.sh" # compiler probe/cache идут в private run, не в toolchain
cmake -S "$SRC" -B "$AGENT_OBJ_DIR/tools" -G "Unix Makefiles" \
  -DCMAKE_BUILD_TYPE=Release "${cxx_flags[@]}"
cmake --build "$AGENT_OBJ_DIR/tools" --target eerecomp vurecomp -j2
mkdir -p "$AGENT_RUN_DIR/generated" "$AGENT_OUT_DIR/shots" \
  "$AGENT_RUN_DIR/vu1" "$AGENT_RUN_DIR/vu0"
: > "$AGENT_RUN_DIR/entries.txt"
"$AGENT_OBJ_DIR/tools/eerecomp" "$AT_ELF" \
  --entries "$AGENT_RUN_DIR/entries.txt" --out "$AGENT_RUN_DIR/generated"
cmake -S "$SRC" -B "$AGENT_OBJ_DIR/native" -G "Unix Makefiles" \
  -DCMAKE_BUILD_TYPE=Release "${cxx_flags[@]}" \
  -DPS2_GENERATED="$AGENT_RUN_DIR/generated" -DCMAKE_DISABLE_FIND_PACKAGE_SDL2=ON
cmake --build "$AGENT_OBJ_DIR/native" --target ps2run -j2
PS2_EE_LIVE=0 PS2_VU_LIVE=0 \
PS2_VU_RECORD="$AGENT_RUN_DIR/vu1" PS2_VU0_RECORD="$AGENT_RUN_DIR/vu0" \
timeout -k 5s 120s "$AGENT_OBJ_DIR/native/ps2run" "$AT_ELF" --disc "$AT_ISO" \
  --memcard "$AGENT_RUN_DIR/test.ps2" --no-record \
  --frames 1200 --press 300:start --press 600:cross --press 900:cross \
  --misses "$AGENT_OUT_DIR/misses.txt" --trace-io --trace-iop \
  --frames-dir "$AGENT_OUT_DIR/shots" --frame-every 0 --frame-at 300 --frame-at 600 \
  > "$AGENT_OUT_DIR/native.log" 2>&1
'
```

Только существующий upstream producer/runtime: никаких заглушек игры или новой framework. Без VU AOT таблиц работает встроенный VU interpreter. Отсутствие кадра до выбранного guest frame или `missing code` — **FAIL/BLOCKED**, не «native gameplay». Эта disposable команда сохраняет лишь лог/misses/полученные кадры; для iterative VU/overlay исследования родитель должен удержать нужные inputs в private project storage, а не ожидать сохранения всего временного дерева.

При `missing code` перенести фактические targets в `entries.txt`, повторить eerecomp/build. Более полный существующий автоматический цикл после подготовки зависимостей — в **writable private checkout**, не в shared toolchain:

```bash
bash scripts/setup.sh --native-only
bash scripts/port.sh at-proto "$AT_ISO" --native-only --frames 1200 --rounds 3
# --no-explore заменяет exploration на translate+build, вообще не запускает игру.
# at-proto и будущий at-retail-<ELF hash> должны быть разными game dirs.
```

По умолчанию upstream использует до 8 rounds × 3600 guest frames. `--frames 1200 --rounds 3` ограничивает discovery, **не доказывает полноту AOT**; shell `timeout` отдельно ограничивает реальное время.[2]

## Windows: тот же native runtime с окном

Открыть существующий **Git Bash** (`C:\Program Files\Git\bin\bash.exe`); не запускать Windows setup из Linux bash — `uname` иначе выберет Linux wgpu. Путь `TC` ниже получен текущим `wslpath`, а Python 3.13 — Windows `Get-Command`. Checkout приватный, toolchains только читаются.

```bash
TC='//wsl.localhost/Ubuntu-24.04/home/xipong/agent-work-main/toolchains'
PRIVATE='//wsl.localhost/Ubuntu-24.04/home/xipong/agent-work-main/builds/ArTonelicoNative/private'
export PATH="$TC/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin:$TC/cmake-windows/cmake-3.31.8-windows-x86_64/bin:$TC/ninja-windows:/c/Users/Cosmi/AppData/Local/Programs/Python/Python313:$PATH"
export CXX=clang++
git clone --no-hardlinks "$TC/ps2-native-recomp" "$PRIVATE/win-runtime"
cd "$PRIVATE/win-runtime"
git checkout --detach 5d1ebbcf133cb3c31df75a294dbe38e30734c1ce
bash scripts/setup.sh --native-only
# AT_WIN_ISO: тот же cooked образ, путь доступный Git Bash/Windows, не /mnt/c/...
bash scripts/port.sh at-proto "$AT_WIN_ISO" --native-only --frames 1200 --rounds 3
PS2_EE_LIVE=0 PS2_VU_LIVE=0 PS2_SCALE=1 \
  build/native-at-proto/ps2run.exe --disc "$AT_WIN_ISO" --game-dir games/at-proto \
  --window --memcard games/at-proto/test.ps2 --frames 1200 \
  --frames-dir games/at-proto/shots --frame-every 0 --frame-at 600 --no-record
```

Непатченный root BOOT2 допускает ISO-boot без positional ELF. При build-time patches/special ELF использовать **именно строку Play**, выданную `port.sh`: загрузка оригинального ELF с ISO не заменяет patched input.[2][6] На старте штатный DX12, fallback Vulkan; точный override `PS2_GPU_BACKEND=dx12` / `vulkan`. UNC-интеграция shared SDK в этой сессии не компилировалась; если конкретный tool отвергнет UNC, перенести **только собственное временное source/build дерево** в короткий NTFS scratch, не переустанавливать SDK. Показанный Windows checkout — planned working tree; generated outputs подчиняются lifecycle родителя.

## Точные флаги: AOT, trace, captures

- **Доказательство EE-AOT на проверенном отрезке:** `PS2_EE_LIVE=0 PS2_VU_LIVE=0`. В этом revision неизвестный EE target **останавливает** выполнение с `[ee] no translated code ...`; interpreter fallback для EE в этом dispatch нет. Unknown VU всё ещё может интерпретироваться — не называть это all-processors-AOT.[6][7]
- Обычный `--window` **включает live EE/VU compilation**: native library собирается во время игры, кешируется, entries/overlays сохраняются для следующего offline rebuild. Для discovery допустимо `PS2_EE_LIVE=1 PS2_VU_LIVE=1`, но это **не финальное свидетельство строго предварительной компиляции**. `port.sh --no-explore` затем пересобирает накопленные inputs; после этого повторить cold boot с live=0.[1][2][6]
- Trace: `--trace-io --trace-iop` сначала; при конкретном зависании отдельный короткий run с `--trace-syscalls`, `--trace-threads`, `--trace-iop-hle`. Все флаги bool; `--frames N` — guest-frame limit, не wall-time timeout. Не включать все шумные traces на длительное прохождение.[6]
- Скриншот: `--frames-dir DIR --frame-every 0 --frame-at 300 --frame-at 600`; формат **P6 PPM**, имя `frame_00300.ppm`. Отсутствующая/выключенная GS picture может не дать файл — screenshot request не гарантирует картинку.[6]
- VU capture: `PS2_VU_RECORD=DIR`, `PS2_VU0_RECORD=DIR`; offline `vurecomp VU1_DIR GENERATED_DIR --vu0-dir VU0_DIR`, затем rebuild.[2]
- EE RAM AOT window capture (опционально, адрес только из **этого** ELF/state): `PS2_CAPTURE_AOT_DIR=DIR PS2_CAPTURE_AOT_FRAMES=300,600 PS2_CAPTURE_AOT_BASES=0x<confirmed-base>`. Нужны все три; base nonzero, 16 KiB aligned, внутри 32 MiB EE RAM; до 4 MiB на окно, только непустой prefix. Это **данные**, а не готовая AOT library.[8]
- Offline raw-window producer: `eerecomp --live-image CAPTURE.bin --base HEX --stamp NONZERO_HEX --entry ACTUAL_GUEST_PC --out DIR --dense-checks`. Дополнительно `--expect-name BASE_CRC` связывает образ с live-cache name. Полученный C++ ещё требуется compiled/registered/loaded; произвольный stamp не делает библиотеку совместимой с runner.[8]

## Вероятные препятствия именно здесь

1. **Prototype identity/layout, не recompiler.** Проверить фактические SYSTEM.CNF/ELF hash, PT_LOAD flags, real boot program; demo/debug/packed ELF или overlays могут изменить producer path. Прототип и будущий retail не должны разделять entries, cache, addresses или localization offsets. Наличие конкретного packer/overlay у Ar tonelico пока неизвестно.
2. **Известный GS риск:** PCSX2 GameIndex для **SLUS-21445, SLES-54586, SLPS-25604** задаёт `roundSprite: 1`, комментарий: исправляет вертикальные линии в FMV, portraits и sprites. Это конкретная цель визуального A/B после запуска. exoteric GS не PCSX2 GS, поэтому нельзя просто скопировать этот option/PNACH и считать проблему решённой. Не переносить EE rounding/music fixes от **Ar tonelico II** в первую игру.[17]
3. **IOP/SIF/SPU2/IPU и timing.** Проверять FMV → title → New Game → dialogue/music → battle → save/load, а не только логотип. Неизвестные IRX imports, unhandled syscalls/RPC, streaming или thread waits — механизмы риска, **не обнаруженные баги Ar tonelico**. У exoteric приблизительная EE timing, нет console memory-fault semantics; fixes из PCSX2/Fixer должны соответствовать первой реально наблюдаемой divergence.[1]
4. **Недостаточная discovery.** Автонажатия Start/Cross не охватывают длинную RPG; выход без новых misses за 1200 frames не доказывает отсутствие поздних overlays. При чёрном экране сначала log + PPM + EE PC/miss, затем адресная RAM/VU capture, не `ret0`-заглушки критических сервисов.[2][7]
5. **Русская локализация — следующий отдельный слой.** Generated C++ сохраняет машинные операции, но не восстанавливает формат сценариев, шрифтов и UI. Сначала no-op overlay/roundtrip, script/control tokens + glyph coverage/width, ревизионная привязка к source hashes. `--language` выбирает существующий язык PS2, не добавляет русский.[6] Ни текстовые форматы, ни наличие кириллических glyphs здесь не исследованы.

**Граница завершения исследования:** выбран runtime, source pin, форматы, команды и диагностические gates; никакая игра/бинарник не анализировалась и не запускалась, toolchains/настройки не изменялись. Единственный созданный deliverable — этот отчёт. Успех следующего этапа: настоящий native process с выключенным live EE переводом достигает наблюдаемого игрового состояния; сохранены source/input/executable identities, лог и ненулевой осмысленный кадр. Оконный звук, combat и save/load требуют своих последующих проверок.

## Sources

[1] https://raw.githubusercontent.com/exoteric33/ps2-native-recomp/5d1ebbcf133cb3c31df75a294dbe38e30734c1ce/README.md
[2] https://raw.githubusercontent.com/exoteric33/ps2-native-recomp/5d1ebbcf133cb3c31df75a294dbe38e30734c1ce/scripts/port.sh
[3] https://raw.githubusercontent.com/exoteric33/ps2-native-recomp/5d1ebbcf133cb3c31df75a294dbe38e30734c1ce/scripts/disc.py
[4] https://raw.githubusercontent.com/exoteric33/ps2-native-recomp/5d1ebbcf133cb3c31df75a294dbe38e30734c1ce/tests/disc_bincue.py
[5] https://raw.githubusercontent.com/exoteric33/ps2-native-recomp/5d1ebbcf133cb3c31df75a294dbe38e30734c1ce/CMakeLists.txt
[6] https://raw.githubusercontent.com/exoteric33/ps2-native-recomp/5d1ebbcf133cb3c31df75a294dbe38e30734c1ce/host/main.cpp
[7] https://raw.githubusercontent.com/exoteric33/ps2-native-recomp/5d1ebbcf133cb3c31df75a294dbe38e30734c1ce/runtime/src/dispatch.cpp
[8] https://raw.githubusercontent.com/exoteric33/ps2-native-recomp/5d1ebbcf133cb3c31df75a294dbe38e30734c1ce/docs/aot-window-capture.md
[9] https://api.github.com/repos/gfx-rs/wgpu-native/releases/tags/v29.0.1.1
[10] https://api.github.com/repos/libsdl-org/SDL/releases/tags/release-2.32.10
[11] https://api.github.com/repos/microsoft/DirectXShaderCompiler/releases/tags/v1.9.2609
[12] https://raw.githubusercontent.com/ran-j/PS2Recomp/e5636981a1c9de368f6b71e819c3dc188dfedbf4/README.md
[13] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/README.md
[14] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/docs/GAME_PORTING.md
[15] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/third_party/sources.lock.json
[16] https://raw.githubusercontent.com/snuri00/ps2-web-recomp/d8a0a452274447b8e1da984bba1a82f7716e3e8f/README.md
[17] https://raw.githubusercontent.com/PCSX2/pcsx2/8d08f5337c87f187115e9d39391637d0761d6166/bin/resources/GameIndex.yaml
