# GS backend spike: PCSX2 GS отдельно от EE-AOT

Проверено 14 ноября 2026. **Вердикт: условный GO для GS DLL из PS2Recomp-Fixer; NO-GO как немедленная замена без новой сборочной зависимости.** Это source/architecture spike, не реализованная интеграция и не результат запуска Ar tonelico через PCSX2 GS.

## Решение

- **Предпочесть `pcsx2gs.dll` из Fixer новому DDS/hash/shader path**, если разрешена установка/предоставление MSVC x64 + Windows SDK. В модуле уже существуют PCSX2 hash/CLUT/region, BC3 DDS upload, внешние replacement textures, HW texture cache и upscale. Это убирает основную новую графическую реализацию; остаётся ограниченный, но реальный перенос GS/GIF/register/readback-швов.[26][34][35]
- **Не брать `kzgs.lib` как первый вариант.** У него удобный per-path GIF и несколько GPU backend, но C++/STL API, обязательный MSVC, дополнительный dependency bundle, жёсткий Killzone serial/путь и отсутствующий публичный local→host FIFO. Fixer уже даёт C ABI, внешний pack path и настоящий FIFO — лучше соответствует существующей llvm-mingw EE-AOT сборке.[10][24][29]
- **Сегодня готового переиспользуемого GS binary не найдено.** Fixer не имеет releases и опубликованных Actions artifacts; у Killzone есть prerelease игрового приложения, но не отдельный GS SDK. Следовательно, это не fallback «скачать DLL и продолжить».[1][6][46]

**Минимальное решение пользователя:** предоставить существующие пути к MSVC/SDK либо разрешить Windows Build Tools 2022 C++ x64 + SDK 10.0.26100.0; ориентир пикового дополнительного диска **10–16 GB**, сети **3–6 GB**, см. оценку ниже. Без этого — **NO-GO для готового GS-моста в текущем окружении**: продолжать уже собираемый нативный baseline без обещания DDS либо отдельно согласовать значительно более рискованный перенос GS на llvm-mingw. Сборку baseline менять/останавливать не требуется.

Уверенность: высокая в наличии нужных исходников и несовместимости готовых build recipes; средняя в меньшем объёме интеграции, чем собственный PCSX2-совместимый HD path. Срок и качество Ar tonelico этим исследованием не измерены. Сохранение статически скомпилированного EE и собственного IOP обязательно: **ни Fixer runtime целиком, ни PCSX2 EE/IOP, ни RetroArch не нужны**.

## Зафиксированные источники и бинарные артефакты

| Кандидат | Что фактически проверено | Значение |
|---|---|---|
| Fixer | `w1284603830/PS2Recomp-Fixer@c5a71482dd99f1351bd1ac9d9549098645ddf12c`, каталог **`third_party/src/pcsx2gs/`**, не `pcsx2gs/` в корне | Текущий предпочтительный GS-only источник. Provenance README называет PCSX2 `2954ebe`, но vendored GS модифицирован; его нельзя выдавать за чистый актуальный PCSX2.[20][22][25] |
| Fixer CI | run `43133003111`, точный указанный HEAD, `windows-gs`: configure и **Compile full GS DLL** завершились `success`; compile step занял 81 s на hosted runner | Подтверждает внешнюю Windows-сборку исходника, **не GPU execution**, не экспортированный для скачивания DLL и не локальную ABI-проверку.[48][49][50] |
| Fixer binaries | releases `[]`; Actions `total_count=0`, `artifacts=[]`; в recursive tree нет `.dll`/`.lib`/`.exe` | Проверенного публичного prebuilt `pcsx2gs.dll` нет.[1][20][46] |
| Killzone | `drakolordx7/KillzoneRecomp@a81c3309c846e12e54883295a871a95fc020b6fe`, `ext/kzgs/`; README сообщает проверку с PCSX2 `646df006a4` | Standalone GS реален; no BIOS/EE/IOP/VIF/DMAC/MTGS. Это библиотека GS, не упаковка всего эмулятора.[7][10] |
| Killzone prereleases | Все 8 releases — prerelease; `v0.1.7-alpha` имеет `Killzone-PC-v0.1.7-alpha.zip`, **76 468 631 B**, API digest `sha256:4088e77d3d27f356e9e7c551886c943cf3a87554e7b2c20dde5e199ebb90bbdf`; остальные 7 без assets | `/releases/latest` не покрывает этот случай. Состав ZIP **не распаковывался**, digest не пересчитывался: это проверенные API-метаданные, не проверка байтов.[6] |
| Killzone packaging | Release recipe копирует `killzone.exe`, DLL и `resources`, но **не `kzgs.lib`/headers/test**; Actions artifacts — 0 | Нет доказанного standalone SDK, который можно подключить к Ar tonelico. Игровой ZIP не скачивался.[18][47] |

## Точный API предпочтительного моста

`pcsx2gs_get_api(uint32_t version)` возвращает таблицу только при **`PCSX2GS_API_VERSION=4`**. В публичном header нет C++/STL объектов; буферы принадлежат вызывающему коду. Поэтому MSVC DLL + llvm-mingw EXE через `LoadLibraryW`/`GetProcAddress` — обоснованный ABI-маршрут без перелинковки EE с MSVC C++ runtime; **в этом spike он не запускался**.[24][25]

| Операция | Реальный контракт |
|---|---|
| Открытие | `int open(const Pcsx2GsOpenParams*)`: обязательный Win32 `hwnd`, width/height, float `scale`, UTF-8 `resources`, writable `cache`, explicit vsync/stretch/options. Bridge открывает **DX11**, хотя DX12 исходники тоже компилируются. `hwnd=nullptr` отвергается; surfaceless режима, как у kzgs, нет.[24][25] |
| Основной GIF | В таблице `gif(data,qwc)` — один merged stream → `GSgifTransfer` → `Transfer<3>`. **Не использовать его для произвольного смешивания частичных native PATH1/2/3.**[24][25][52] |
| Нужный per-path GIF | Уже есть отдельный экспорт **`void pcsx2gs_gif_path(uint32_t path,const uint8_t* data,uint32_t qwc)`**, хотя его нет в API header. PATH1/2/3 → `Transfer<0/1/2>`, независимое продолжение GIFtag между вызовами. Его надо получать отдельно и требовать наличие, а не писать новый normalizer.[25] |
| Привилегированные регистры | `vsync(const Pcsx2GsPrivRegs*)`: `uint64_t regset1[15]` для `0x12000000 + 0x10*i`, затем CSR/IMR/BUSDIR/SIGLBLID. Bridge копирует их в GS block; field = `CSR & 0x2000 ? 0 : 1`.[24][25] |
| Запросы игры к VRAM | `read_fifo(dst,qwc)` → **`GSInitAndReadFIFO`**, после уже переданного TRXDIR=1; также `read_local(dst,size,bitbltbuf,trxpos,trxreg)` для отдельного чтения области. Это не screenshot/readback кадра.[24][25] |
| Диагностика кадра | `snapshot(path)` сохраняет internal-resolution BMP/PNG; не возвращает RGBA buffer. Для первого slice этого достаточно, но существующий native screenshot/copy-frame API сам по себе не сохранится.[24][25] |
| Reset/scale/window | `reset()`, `resize(w,h)`, `set_scale(float)`, `close()`. Отдельный **GIF soft reset публично не экспортирован**. `load_vram`/`save_vram` работают с 4 MiB, но `load_vram` сбрасывает GS registers — это **не** полноценный перенос native savestate.[24][25] |
| Поток/память | Вызовы GS идут с одного выбранного render thread; DLL не создаёт очередь за host. GIF и FIFO pointers должны быть **16-byte aligned**: существующий Fixer consumer делает aligned copy при необходимости. Нельзя передать указатель на временный DMA buffer в другую очередь без копии.[24][27] |

В `options` существуют `texture_dir`, `texture_dump`, `texture_precache`, `texture_cache_mb`, `texture_upload_mb`, `texture_keep_mb`, `texture_threads`, `texture_prefetch`, upscale fixes и filtering. Для первого среза: on-demand, без precache/DoD-prefetch; `particle_edges_profile=off`, не выбирать DoD static-page/CG profiles. Static-page path активируется только явным `static_page_format`, после session reset.[25][54][56]

Внешний путь можно указать **прямо на существующий `.../SLUS-21445` или его `replacements`**: `SetTextureFolder` сам снимает последний `replacements`, сохраняет parent как `EmuFolders::Textures`, basename как pack namespace. Это позволяет не копировать 4.4 GB и не переименовывать файлы. Namespace **не становится доказательством американского региона запущенного JP ELF**.[25][29]

## Совместимость с текущим `ps2-native-recomp`

Проверен чистый checkout **`5d1ebbcf133cb3c31df75a294dbe38e30734c1ce`**. Автоматического `HostGs` callback/совместимого Fixer frontend в нём нет: исходники из ran-j/PS2Recomp не накладываются как готовый patch. Есть следующие конкретные швы:

| Текущий native шов | Что требуется для GS-only переноса |
|---|---|
| `runtime/src/gs/gif.cpp:256–264,333–341`; `gs.cpp:1438` | Перехватывать **после** PATH3 masking/release и в порядке native render queue, до `GsSink`/собственного rasterizer. Передавать raw per-path bytes через `pcsx2gs_gif_path`, с сохранением продолжений. Существующий native `walk` хранит отдельные `Path`; режим kzgs `selfContainedGifPackets=true` сюда без проверки переносить нельзя.[37][38][12] |
| `gif.cpp:179–235,262`; `gs.cpp:923–960,1200–1221` | Сохранить EE-side SIGNAL/FINISH/LABEL, CSR/IMR и scheduler/INTC. Это не обязанность renderer. Native scan уже обрабатывает side effects при queued path; не дублировать их вторым полным software GS. Для nonqueued режима тоже нужен side-effect scan.[37][38][12] |
| `gs.cpp:1159–1223,1269,1409–1413`; `gs.hpp:85–88` | Native хранит все privileged values, но `DisplayRegs` snapshot содержит **только PMODE/SMODE2/DISPFB/DISPLAY**; обычные `read_privileged` возвращают CSR/IMR/BUSDIR/SIGLBLID, а display-регистры — 0. Нужен **полный snapshot на момент enqueue** для DLL, не чтение изменившихся глобальных значений позже.[38][39] |
| `gs.cpp:1070–1147,1457–1472`; `hw.cpp:370`; `dmac.cpp:222` | Настоящий synchronous DLL FIFO на существующий download barrier, в том же порядке после GIF/TRXDIR. Первый срез должен обходить native stale download-cache/async-refresh путь для внешнего GS; нельзя читать software VRAM, которую PCSX2 HW уже изменил на GPU.[38][42][43] |
| `gif.cpp:318–355`, CSR reset в `gs.cpp:1208–1213` и `kEndPacket=0x100` | GS reset и **path-parser reset — разные операции**. Для надёжного игрового slice понадобится маленький C-export `GSgifSoftReset(mask)`; также обработка native runaway-kick marker без передачи его как PATH/qwc. Подмена любого GIF reset полным GS reset ошибочно уничтожает VRAM.[37][38][52] |
| `host/window.cpp:192–234`; `system.cpp:934–1039` | SDL уже получает Win32 HWND. Отдать его/дочернее окно DX11; в этом режиме не создавать второй wgpu/SDL presenter на том же HWND. Сохранить input/audio/EE/IOP; native overlays/copy_frame и savestates не объявлять совместимыми до отдельного переноса.[41][57] |

**Сборочная граница существенна:** native root CMake разрешает только Clang из-за VU builtins, а kzgs требует MSVC и C++ ABI. Простое `add_subdirectory(kzgs)` или линковка `kzgs.lib` в llvm-mingw не являются готовым решением. Изолированная Fixer DLL с C ABI обходит эту границу, не меняя компилятор gameEE.[45][11][24]

## Зависимости и полная цена установки

**Fixer GS-only:** MSVC 2022 x64, C++20, Windows SDK, CMake ≥3.21 standalone. Зафиксированная автором среда: Build Tools `17.14.37806.7`, MSVC `14.44.35207`, SDK **`10.0.26100.0`**; это сведения о машине автора, **не об этой машине**. Существующие CMake 3.31.8/Ninja/llvm-mingw сохраняются.[21][23][33]

GS subtree содержит **378 файлов / 13 898 204 B (~13.25 MiB)**, включая resources и shadercache; это сумма `size` blob-записей полного API tree, не размер Git clone/сборки. Внутри vendored fmt/imgui/cpuinfo/xbyak/fast_float/WIL/DirectX-Headers/D3D12MA/xxhash. PNG — Windows WIC; DDS BC3 обрабатывается встроенным loader. Обязательные link libs: D3D11/D3D12/DXGI/D3DCompiler/DXGUID, winmm, windowscodecs, ole32, onecore, pathcch, **dxcompiler** и delayimp. DX11 не загружает отложенный `dxcompiler.dll`, но build всё равно требует соответствующую import lib.[20][23][26]

**Не запускать `fetch_deps.ps1`/`build_all.ps1` ради одного GS:** даже `-Part gs` делает общий preflight raylib/SDL/ELFIO/etc. и полного PCSX2 для kzvu. Прямой standalone CMake GS этого не требует; ни FFmpeg, ни microVU, ни второй IOP устанавливать не нужно.[23][31][32]

**kzgs дороже:** MSVC x64, README указывает VS2026/14.51; CMake ≥3.24 + `ASM_MASM`, отдельный PCSX2 source и dependency bundle. Последний release API показывает **173 018 796 B (165.00 MiB)**, digest `sha256:e1ec4fb9f201d22a64f3da3390a39e65089df7030c2c5951fe735180823667c5`; это только архив зависимостей, не компилятор/SDK/извлечение/build. Runtime DLL: zstd, libpng16/z, libwebp/libsharpyuv, jpeg62, dxcompiler, shaderc_shared. Публичный API имеет Killzone defaults HPO=4/nativeScaling=2, scale clamp 1…8, фиксированный texture namespace — всё это для Ar tonelico придётся исправлять явно.[10][11][30]

**Оценка для решения, не измеренный installer manifest:** MSVC C++ x64 + один SDK ~6–10 GB установленного места, GS исходники/build ~0.5–2 GB, installer/download/cache запас ~2–4 GB: суммарно **8.5–16 GB**, практически резервировать **10–16 GB** пикового свободного места и **3–6 GB сети**. При найденном совместимом MSVC/SDK основной расход исчезает. Microsoft даёт для Build Tools широкий диапазон **2.3–60 GB**, поэтому точная цена выбранных компонентов требует отдельного installer plan; «нужно только 170 MB» неверно.[51] Время установки и локальной сборки не измерялось; hosted 81 s не является локальным прогнозом.[50]

По read-only проверке основной ветки default `vswhere.exe` и Windows Kits/10/Include отсутствуют; известного MSVC/SDK нет. **Не доказано отсутствие любой custom-инсталляции.** В этом spike ничего не устанавливалось и глобальная конфигурация не менялась.

## Наименьший запускаемый срез после разрешения зависимости

1. **Сначала собрать только GS и существующий synthetic device test** из закреплённого Fixer, в отдельном временном build tree. В MSVC x64 developer shell, где `FIXER` — source, `OUT` — owned disposable output:

   ```powershell
   cmake -S "$FIXER/third_party/src/pcsx2gs/pcsx2-gs" -B "$OUT" -G Ninja -DCMAKE_BUILD_TYPE=Release
   cmake --build "$OUT" --target pcsx2gs pcsx2_gs_test --parallel 2
   & "$OUT/pcsx2_gs_test.exe" 1 3
   & "$OUT/pcsx2_gs_test.exe" 2 3
   ```

   Это существующий тест синего фона и sprites, не игра и не DDS acceptance. Тест должен показать отличающиеся internal dimensions и ненулевой кадр; успешная компиляция отдельно этого не доказывает.[23][36]

2. **Один игровой кадр, без HD:** в project-owned adapter загрузить DLL v4 + `pcsx2gs_gif_path`, открыть Win32 window на существующем render thread; переслать уже упорядоченные PATH1/2/3, полный privileged snapshot, reset и synchronous FIFO. Добавить только недостающий GIF-soft-reset export. Wgpu presenter в этой конфигурации выключить. EE-AOT, VIF/VU, scheduler и IOP не заменять. Сначала cold boot; native savestate migration исключён из этого среза. Проверить partial PATH2, межпутевое продолжение и реальный local→host roundtrip, а не только экран.

3. **Одна настоящая DDS-подмена:** явно направить `texture_dir` на исходный SLUS-21445 pack, включить ограниченный dump в приватный disposable output и сопоставить полученный **PCSX2 key** с проверенным индексом. На одном реальном match сравнить один и тот же кадр replacement off/on, через `snapshot`, с различимой мелкой HD-деталью. Логи «найдено 4807 файлов» не являются match. Нужен on-demand cache, не загрузка всего пакета в RAM/VRAM.[25][34][35]

4. **Только после этого** проверить 1080p/QHD/4K и ≥4K: отдельно размер окна, внутренний scale и разрешение replacement. Для начала хватит 1×/2×/4×/6× с измеренными internal dimensions; фильтры/границы атласов/alpha/feedback/readback проверять на той же сцене. Fixer принимает float scale без верхнего clamp в `Bridge::SetScale`, но реальный renderer/GPU всё равно имеет пределы; это не обещание неограниченного разрешения.[25]

### Условие остановки

Существующий [HD intake](hd-textures.md) установил: **4807 BC3 DDS, 4×, pack SLUS-21445, retail ELF SLPS-25604; ни одного измеренного native→pack match**. Fixer повторно использует PCSX2 ключевой pipeline и тем самым устраняет необходимость писать его с нуля; он **не устраняет различия JP/USA**. Его vendored hash/filename code поддерживает XXH3/CLUT/region/legacy TCC, но полная побитовая эквивалентность неизвестной версии, создавшей pack, здесь не проверялась.[26][34][35]

Если первые выбранные игровые сцены не дают match, не переименовывать DDS и не объявлять HD по upscale. Следующее решение — другой законно имеющийся регион игры/совместимый pack либо отдельно согласованный mapping; не скачивание игровых файлов. Один match также не доказывает покрытие игры.

GS-only перенос технически сохраняет нативный AOT EE; GPL-компонент меняет условия распространения. Fixer и PCSX2 GS — GPL, kzgs README прямо требует соответствующий исходный код при распространении связанного бинарника. Локальный spike не решает юридическую совместимость будущей поставки с проприетарным переведённым game code; DLL не следует объявлять автоматическим обходом GPL.[4][10]

## Что сделано и что не выполнено

Проверены pinned source/API/build seams, полные release/prerelease списки, отсутствие публичных artifacts и конкретные успешные compile steps внешнего CI. Локальная GS сборка, Windows DLL ABI-load, GPU execution, игровые hash matches и 1080p/QHD/4K acceptance — **NOT_RUN**. Runtime/buildfiles не менялись; создан только этот документ. Исходный HD pack не копировался, игровые файлы/релиз игрового приложения не скачивались. Приватные fetched text/ledger находятся в Hermes scratch, вне исходного проекта, с обычным scratch lifecycle.

## Sources

[1] https://api.github.com/repos/w1284603830/PS2Recomp-Fixer/releases?per_page=100 — PS2Recomp-Fixer-_releases.json
[4] https://api.github.com/repos/w1284603830/PS2Recomp-Fixer — PS2Recomp-Fixer-info.json
[6] https://api.github.com/repos/drakolordx7/KillzoneRecomp/releases?per_page=100 — KillzoneRecomp-_releases.json
[7] https://api.github.com/repos/drakolordx7/KillzoneRecomp/git/trees/master?recursive=1 — KillzoneRecomp-_git_trees_master.json
[10] https://raw.githubusercontent.com/drakolordx7/KillzoneRecomp/a81c3309c846e12e54883295a871a95fc020b6fe/ext/kzgs/README.md — kz-ext_kzgs_README.md
[11] https://raw.githubusercontent.com/drakolordx7/KillzoneRecomp/a81c3309c846e12e54883295a871a95fc020b6fe/ext/kzgs/CMakeLists.txt — kz-ext_kzgs_CMakeLists.txt
[12] https://raw.githubusercontent.com/drakolordx7/KillzoneRecomp/a81c3309c846e12e54883295a871a95fc020b6fe/ext/kzgs/include/kzgs.h — kz-ext_kzgs_include_kzgs.h
[15] https://raw.githubusercontent.com/drakolordx7/KillzoneRecomp/a81c3309c846e12e54883295a871a95fc020b6fe/ext/kzgs/shim/EmuShims.cpp — kz-ext_kzgs_shim_EmuShims.cpp
[18] https://raw.githubusercontent.com/drakolordx7/KillzoneRecomp/a81c3309c846e12e54883295a871a95fc020b6fe/tools/scripts/make_release.ps1 — kz-tools_scripts_make_release.ps1
[20] https://api.github.com/repos/w1284603830/PS2Recomp-Fixer/git/trees/main?recursive=1 — fixer-tree.json
[21] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/README.md — fx-README.md
[22] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/third_party/src/pcsx2gs/README.md — fx-README.md
[23] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/third_party/src/pcsx2gs/pcsx2-gs/CMakeLists.txt — fx-CMakeLists.txt
[24] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/third_party/src/pcsx2gs/pcsx2-gs/include/pcsx2gs_api.h — fx-pcsx2gs_api.h
[25] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/third_party/src/pcsx2gs/pcsx2-gs/compat/Bridge.cpp — fx-Bridge.cpp
[26] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/third_party/src/pcsx2gs/pcsx2-gs/compat/GSTextureReplacementLoaders.cpp — fx-GSTextureReplacementLoaders.cpp
[27] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/third_party/src/PS2Recomp/ps2xRuntime/src/lib/gs/dod_pcsx2_gs.cpp — fx-dod_pcsx2_gs.cpp
[29] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/third_party/src/pcsx2gs/pcsx2-gs/compat/HostStubs.cpp — fx-HostStubs.cpp
[30] https://api.github.com/repos/PCSX2/pcsx2-windows-dependencies/releases/tags/latest-windows-dependencies — pcsx2-deps-release.json
[31] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/build_all.ps1 — fx-build_all.ps1
[32] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/fetch_deps.ps1 — fx-fetch_deps.ps1
[33] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/third_party/sources.lock.json — fx-sources.lock.json
[34] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/third_party/src/pcsx2gs/pcsx2/pcsx2/GS/Renderers/HW/GSTextureReplacements.cpp — fx-GSTextureReplacements.cpp
[35] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/third_party/src/pcsx2gs/pcsx2/pcsx2/GS/Renderers/HW/GSTextureCache.cpp — fx-GSTextureCache.cpp
[36] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/third_party/src/pcsx2gs/pcsx2-gs/test/GSTest.cpp — fx-GSTest.cpp
[37] https://github.com/exoteric33/ps2-native-recomp/blob/5d1ebbcf133cb3c31df75a294dbe38e30734c1ce/runtime/src/gs/gif.cpp — runtime/src/gs/gif.cpp
[38] https://github.com/exoteric33/ps2-native-recomp/blob/5d1ebbcf133cb3c31df75a294dbe38e30734c1ce/runtime/src/gs/gs.cpp — runtime/src/gs/gs.cpp
[39] https://github.com/exoteric33/ps2-native-recomp/blob/5d1ebbcf133cb3c31df75a294dbe38e30734c1ce/runtime/src/gs/gs.hpp — runtime/src/gs/gs.hpp
[41] https://github.com/exoteric33/ps2-native-recomp/blob/5d1ebbcf133cb3c31df75a294dbe38e30734c1ce/runtime/src/system.cpp — runtime/src/system.cpp
[42] https://github.com/exoteric33/ps2-native-recomp/blob/5d1ebbcf133cb3c31df75a294dbe38e30734c1ce/runtime/src/hw.cpp — runtime/src/hw.cpp
[43] https://github.com/exoteric33/ps2-native-recomp/blob/5d1ebbcf133cb3c31df75a294dbe38e30734c1ce/runtime/src/dmac.cpp — runtime/src/dmac.cpp
[45] https://github.com/exoteric33/ps2-native-recomp/blob/5d1ebbcf133cb3c31df75a294dbe38e30734c1ce/CMakeLists.txt — CMakeLists.txt
[46] https://api.github.com/repos/w1284603830/PS2Recomp-Fixer/actions/artifacts?per_page=100 — fx-artifacts.json
[47] https://api.github.com/repos/drakolordx7/KillzoneRecomp/actions/artifacts?per_page=100 — kz-artifacts.json
[48] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/.github/workflows/neutral-base.yml — fx-workflow.yml
[49] https://api.github.com/repos/w1284603830/PS2Recomp-Fixer/actions/runs?head_sha=c5a71482dd99f1351bd1ac9d9549098645ddf12c&per_page=10 — fx-actions-runs.json
[50] https://api.github.com/repos/w1284603830/PS2Recomp-Fixer/actions/runs/43133003111/jobs — fx-jobs.json
[51] https://learn.microsoft.com/en-us/visualstudio/releases/2022/system-requirements — msvc-system.html
[52] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/third_party/src/pcsx2gs/pcsx2/pcsx2/GS/GS.cpp — fx-GS.cpp
[54] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/third_party/src/pcsx2gs/pcsx2/pcsx2/GS/DoDHdStatic.h — fx-DoDHdStatic.h
[56] https://raw.githubusercontent.com/w1284603830/PS2Recomp-Fixer/c5a71482dd99f1351bd1ac9d9549098645ddf12c/third_party/src/pcsx2gs/pcsx2/pcsx2/GS/HostTuning.h — fx-HostTuning.h
[57] https://github.com/exoteric33/ps2-native-recomp/blob/5d1ebbcf133cb3c31df75a294dbe38e30734c1ce/host/window.cpp — host/window.cpp
