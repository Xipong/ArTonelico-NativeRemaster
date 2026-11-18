# Переносимая поставка PLAYER / SOURCE

`tools/package_port.py` экспортирует **ZIP, а не второй распакованный build tree**. Он не собирает код, не запускает игру, не извлекает ISO, не устанавливает зависимости и не исправляет исторические receipts. Экспорт PLAYER нужно выполнять только после завершения владельцев runtime/launcher и, для двухрендерного пакета, GS; SOURCE — после завершения исходников. Передавайте оба согласованных архива вместе.

## Что получает игрок

Распакуйте `PLAYER.zip` целиком в новую папку, например `C:\Games\Ar tonelico`. Для переноса сохранения между сборками скопируйте `user-data/card.ps2` после закрытия обеих копий игры. В корне находятся `ArTonelicoLauncher.exe`, `ArTonelico.exe`, runtime DLL, `README-launcher.md`, `NOTICES.md`, `package-manifest.json`; рядом `config`, `assets/fonts`, `assets/cursors` и `licenses`; в двухрендерном пакете также `gs`. Для запуска нужна папка `game-data` с `boot.elf`, `disc.at1layout`, `manifest.json` и файлами компонентов. Если архив содержит только runtime, укажите импортированную папку через `--game-data`.

Для запуска не нужны Python, WSL, компиляторы или соседний проект. Нужны Windows x64 10/11, поддерживаемый GPU/драйвер и готовая папка компонентов. Приложенные шрифты не устанавливаются в систему. Профили окна/рендера и необязательный внешний HD-пак описаны в README. [Steam Deck / Proton](steam-deck.md) — отдельная необязательная ветка.

Исходный ISO, старый PAK и внешний пак, указанный через `--textures`, хранятся отдельно. Для поставки с подготовленным набором `HD-Art/` используйте `--bundled-art`. Явный `--game-data` включает индекс и отдельные импортированные файлы. Без него PLAYER содержит runtime, но не игровые данные. Карты, кэши, логи, SDK, `.pdb/.map`, `build-cache/*.a` и рабочий переводческий набор в архив не входят. **PLAYER EXE содержит перекомпилированный игровой код. SOURCE не содержит импортированных игровых данных, RU runtime-пакетов, сгенерированного игрового C++ и `libps2game.a`.**

### Проверка запуска после распаковки

Чтобы проверить именно поставку с данными, распакуйте PLAYER в новую папку и запустите `tools/probe_portable.py --root <папка>` **без** `--game-data`. Проверка сравнивает пути к `boot.elf` и `disc.at1layout`, выбранные лаунчером, с путями внутри распакованного PLAYER. По журналу дочернего процесса она также проверяет, какой индекс игра действительно открыла. Явный `--game-data` проверяет другой сценарий — запуск с указанной извне папкой компонентов.

На Windows x64 сборка `ffd23bc7b` с пустым каталогом пользовательских данных дошла до сюжетного диалога за 8 400 игровых кадров без ISO или PAK. В отдельной временной копии удаление `assets/RPK.BIN` остановило игру до первого кадра с указанием отсутствующего файла; без `disc.at1layout` сам лаунчер отклонил запуск. Не выполняйте проверку удаления на рабочей установке.

### Необязательный русский начальный блок

Только при явной паре `--ru-opening-package` / `--ru-ui-package` PLAYER получает:

```text
localization/ru-opening/opening.at1ru     # AT1RU03, сценарный начальный блок
localization/ru-opening/basic-ui.at1ui    # AT1UI01, выбранный базовый UI
# С отдельным --ru-opening-edits:
localization/ru-opening/opening.at1text   # редактируемый UTF-8 текст, привязанный к AT1RU03
# Только с отдельным --native-labels-package:
localization/ru-opening/menu.at1labels    # source-bound native menu captions
# С отдельным --ru-battle-text:
localization/ru-opening/battle.at1text    # редактируемые команды, имена и заголовки боя
```

Наличие пакетов **не включает русский автоматически**: portable INI остаётся `language=japanese` (либо без ключа с тем же default), `text_package`/`ui_text_package` пусты. Для осознанного выбора запустите `ArTonelicoLauncher.exe --language ru-opening`; лаунчер использует оба фиксированных пути выше. Без флагов экспорта пакеты не ищутся и не подхватываются из приватных папок. Отдельный `Launch-Russian.cmd` экспортёр не создаёт.

Подготовленный перевод охватывает 2060 сценарных text-сегментов и 263 UI-строки, **не всю игру и не все UI consumers**. Состав перевода, его runtime-достижимость и визуальная приёмка — разные проверки. В PLAYER следуйте [инструкции лаунчера](../README-launcher.md#русский-пролог-обычное-включение); редакторские границы и продолжение работы описаны в `localization/RU_OPENING.md` внутри SOURCE. SOURCE содержит открытые адаптеры/инструменты и инструкции, а не runtime-пакеты или отдельный translation kit.

Необязательный native-модуль имён — отдельный срез: обычный style 0, десять name-image IDs 1…10, **не все имена игры**. Он использует существующий body-font путь вместо исходных цветных TIM-букв с белой обводкой; точное воспроизведение этого оформления не заявляется. Наличие исходников `at1_name_text.hpp/.cpp` само по себе не доказывает включённую instrumentation или визуальную готовность PLAYER. Границы среза описаны в `docs/native-name-text.md` внутри SOURCE; финальные Windows GDI/GS/UI/input и relocation-проверки принадлежат владельцу выпуска.

### Необязательные нативные texture labels

`tools/build_windows.py --texture-label-hooks` добавляет `snapshot/apply`
`instrument_texture_label_units.py` **последним** этапом после всех включённых
стадий, включая resource/audio. Нужны `--name-text-hooks --ui-text-hooks
--text-hooks`: producer проверяет реальные полные AOT bodies, а не только
наличие заголовков. Receipt — `texture_label_hooks`, generated sidecar —
`at1-texture-label-instrumentation.json`. Пара `at1_texture_labels.hpp/.cpp`
всегда компилируется, когда staged CMake или `system.cpp` ссылаются на неё:
отключение AOT hooks не должно оставлять unresolved cold-state symbol.
Staging модуля без AOT hooks остаётся допустимым original-sprite fallback.

В PLAYER можно отдельно добавить `--native-labels-package /private/menu.at1labels`,
но только вместе с обоими RU-пакетами и проверенным texture-label producer.
Экспортёр копирует файл в фиксированный путь выше, связывает SHA/размер,
compiler/profile/module provenance; проверяет 8-byte magic `AT1LBL1\0` или
`AT1LBL2\0` и пределы 64 KiB для v1 / 16 MiB для v2, но не подменяет семантическую проверку runtime.
v2 может содержать собственный glyph atlas; исходный OTF устанавливать или
включать отдельным файлом не требуется. Выбор RU делает явный opt-in
`PS2_AT1_NATIVE_LABELS`; JP не наследует его. С hooks, но без каталога,
исходные sprites сохраняются — это валидная поставка.

SOURCE включает canonical/runtime pair, shared native-UI header, compiler,
instrumenter и source profile с хэшами; `.at1labels`, recipes, retail payload
и исходный авторский font file не включаются. Для авторинга v2 через
`build_native_labels.py --font` нужны Python, Pillow/FreeType и fontTools;
игровой runtime читает готовый поглифный каталог и этих зависимостей не требует.
Archive reader проверяет те же
обязательные исходники, mirror hashes и receipt chain, что exporter.
Эти проверки не означают визуальную приёмку гарнитуры, layout или игры.

## Реально проверенный инвентарь зависимостей

Исследованы PE import directories **и delay-import directory** готовых native `retail-2f0a3fe2-text-v2`, GS `fixer-c5a71482-portable`, launcher `portable-v2`. Эти имена — исторические входы исследования, не hardcoded выбор экспорта: `--launcher-build` принимает последующую завершённую v3 и проверяет её собственный receipt.

| Payload | Наблюдаемый контракт |
|---|---|
| `ArTonelico.exe` | SDL2 плюс Windows OS/API-set DLLs; wgpu связан статически, `wgpu_native.dll` не импортируется |
| `SDL2.dll` | Windows OS DLLs: audio/video/input через OS; дополнительные compiler runtime DLLs не импортируются |
| `libc++.dll` | `libunwind.dll` плюс Windows OS/API sets |
| `libunwind.dll`, `libwinpthread-1.dll` | Windows OS/API sets; включаются все три DLL из обязательного producer payload даже если финальный EXE их напрямую не импортирует |
| `ArTonelicoLauncher.exe` | Статический compiler runtime; только Windows OS/API sets (`bcrypt`, common dialog, shell, user32 и др.) |
| `gs/pcsx2gs.dll` | MSVC CRT статический; обычные импорты `d3d11`, `d3d12`, `dxgi`, `D3DCOMPILER_47`, OS/API sets; **delay import `dxcompiler.dll` присутствует** |
| GS delayed DXC | `dxcompiler.dll` не поставляется: source-bound Bridge явно вызывает `GSopen(... GSRendererType::DX11, ...)`. Это DX12-only отложенная зависимость, а не случайно забытая DLL |
| Динамический GS | Лаунчер передаёт абсолютный путь к приложенному `gs/pcsx2gs.dll`; шейдеры/Roboto читаются из `gs/resources` |
| Live compiler | Public launcher отключает EE/VU live compilation; включать SDK для обычного запуска не требуется |

`D3DCOMPILER_47.dll`, D3D/DXGI, UCRT/API sets — компоненты поддерживаемой Windows, не файлы, заимствуемые из sibling-проекта. Неизвестный обычный/отложенный import приводит к отказу экспорта. Для DXC есть только указанное узкое исключение с проверкой source-bound DX11 bridge. Полная фактическая closure каждой поставленной PE записывается в `package-manifest.json`; это статический инвентарь, **не тест GPU, звука, FPS, полного прохождения или Proton**. SDL/GPU/OS могут динамически использовать системные библиотеки сверх PE import tables.

При исследовании EXE имел SHA256 `1f357970ccc51eb4a713e45ce7d85a971cebfe3f50a901c553aa4258fef37b98`, GS DLL — `46c4d9bb8ec83e36f26216d66d5e007cdeeacd702c6c6409186bc71875d4a64a`. Экспортёр **не считает эти исторические хэши разрешением на дрейф**: он требует точное совпадение выбранных файлов с их receipts, текущими bindings и исходниками.

## Native-only поставка

`--native-only` применим к `--player` и `--source-only`. В этом режиме не передавайте `--gs-source`, `--gs-build`, `--gs-binding`: внешний PCSX2 GS не читается и не включается. Native PLAYER явно получает `renderer=native`, в том числе вместе с `--textures`. Противоречащий `--renderer pcsx2` отвергается. Runtime/launcher receipts, полная PE closure, исходные привязки, шрифты и notices остаются обязательными.

Native-only SOURCE содержит `upstream/runtime`, но не `upstream/gs` и не внешний GS binding. Общие инструменты и compatibility-код проекта сохраняются; для сборки native runtime внешний GS и MSVC не нужны. В прямом рецепте ниже пропустите отдельный GS-блок и копирование `player/gs`. Это **не** удаление GS-совместимой обработки внутри WGPU renderer: она остаётся эталоном и fallback для ещё не заменённых игровых consumers.

В примерах ниже добавьте `--native-only` и удалите аргументы `--gs-source`/`--gs-build`. Manifest получает булево `native_only: true`. Reader отдельно проверяет отсутствие внешнего GS payload/provenance и явный native default PLAYER; этот флаг не отменяет остальные проверки. Без флага сохраняется прежний двухрендерный контракт. `--verify` выбирает контракт из manifest, не из CLI override.

## CLI сопровождающего

`--ru-opening-edits` принимает UTF-8 `.at1text`, созданный `tools/export_native_text_edits.py` для точного файла `--ru-opening-package`. Файл реплик и инструкция по редактированию входят в PLAYER при этом флаге. `--ru-battle-text` добавляет отдельный файл боевых подписей и требует `--native-labels-package` вместе с обоими RU-пакетами.

Python 3.10+ stdlib и Git уже должны быть установлены. Все пути входов явные; SDK directories ниже используются **только для копирования лицензий**, не как runtime path. Пример из корня проекта в рабочем окружении сопровождающего:

```bash
W=/home/xipong/agent-work-main
B="$W/builds/ArTonelicoNative/private"
P="$W/projects/ArTonelicoNative"
# Создайте заранее только родительский каталог выпуска. Новый ZIP ещё не существует.
RELEASE=/absolute/new-release-directory

"$W/scripts/agent-storage" run --task at-package -- \
  "$W/scripts/agent-python" -B "$P/tools/package_port.py" --player \
  --runtime-source "$B/runtime-port" \
  --gs-source "$B/gs-source" \
  --runtime-build "$B/native-windows/retail-2f0a3fe2-text-v2" \
  --gs-build "$B/gs-windows/fixer-c5a71482-portable" \
  --launcher-build "$B/launcher-native/SETTLED-VERSION" \
  --mingw-root "$W/toolchains/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64" \
  --sdl-root "$W/toolchains/ps2-native-deps/windows-x64/sdl2" \
  --wgpu-notices /absolute/reviewed-wgpu-notices \
  --destination "$RELEASE/ArTonelico-PLAYER.zip"

"$W/scripts/agent-storage" run --task at-source -- \
  "$W/scripts/agent-python" -B "$P/tools/package_port.py" --source-only \
  --runtime-source "$B/runtime-port" --gs-source "$B/gs-source" \
  --destination "$RELEASE/ArTonelico-SOURCE.zip"

"$W/scripts/agent-python" -B "$P/tools/package_port.py" \
  --verify "$RELEASE/ArTonelico-PLAYER.zip"
```

- `--check` вместе с `--player`/`--source-only` выполняет preflight, пишет только JSON в stdout и не создаёт архив. Можно выполнять без storage wrapper; destination всё равно должен быть новым, в существующей папке вне всех input trees.
- `--project` переопределяет корень проекта; по умолчанию это родитель `tools/`.
- Необязательный `--textures 'D:\HD\SLUS-21445\replacements'` записывает путь в INI внутри PLAYER, не копируя HD-пак. Путь к текстурам не меняет рендерер: используется native WGPU. Без нативных HD-модулей экспорт откажет, а не выберет внешний GS. Без персонализации используется `renderer=native`. Сам INI в исходниках не меняется.
- `--bundled-art /path/to/HD-Art` добавляет `manifest.json` и перечисленные в нём DDS в `HD-Art/`. Архив связывает SHA-256 каждого файла и включает `textures=HD-Art` в INI. Флаг рассчитан на retail PLAYER с нативным HD и используется без `--textures`. Для запуска с обычными текстурами добавьте `--no-hd`.
- Для RU PLAYER добавьте **оба** `--ru-opening-package /private/opening.at1ru --ru-ui-package /private/basic-ui.at1ui`; оба файла читаются и копируются. Требуются обычные файлы без symlinks, точные 8-байтные magic `AT1RU03\0` / `AT1UI01\0` и размер от 8 байт до 64 / 32 MiB соответственно. Полную структуру, checksum и исходную привязку проверяют компиляторы пакетов и runtime; экспортёр проверяет форматный префикс, границы и целостность ZIP, **не заявляет проверку семантики перевода**. Отдельный флаг без пары и любые RU-входы для SOURCE отвергаются. SHA/размер обоих файлов входят в inventory и `provenance.ru_player_packages`; повторное хэширование после ZIP ловит дрейф входов.
- Для самодостаточного PLAYER передайте `--game-data /private/imported-directory`, полученный через `tools/build_component_data.py`. Экспортёр сверяет содержимое компонентов, полный логический SHA-256 и SHA-256 ELF со сборкой. В SOURCE данные не добавляются. [Формат и импорт](component-data-format.md).
- Bindings по умолчанию: `config/runtime-text-binding.json` и, только для двухрендерного пакета, `config/gs-portable-source-binding.json`; доступны `--runtime-binding` и `--gs-binding` соответственно.
- Для нового RU/name runtime явно передайте завершённый reviewed binding **в обоих вызовах** PLAYER/SOURCE: `--runtime-binding /absolute/settled-runtime-binding.json`. Binding и его patch создаёт владелец runtime после завершения интеграции; экспортёр не генерирует их и не обновляет старые receipts/релизы ради совпадения. Builder включает names только явным `--name-text-hooks` вместе с `--ui-text-hooks --text-hooks`; это флаги `tools/build_windows.py`, не экспортёра.
- Завершение: `0` — проверено/экспортировано; `2` — отказ с JSON `status: refused, error: ...`. Аргументные ошибки argparse также дают exit 2.
- ZIP с существующим именем, включая symlink, **никогда не перезаписывается**. Ошибка после начала публикации удаляет только создаваемый данным вызовом неполный ZIP. Исторические receipts не меняются.
- Финальная папка выпуска содержит архивы и, если требуется, сохранённый stdout/компактные relocation receipts, но не постоянную вторую распакованную копию.

### Лицензии: обязательный внешний вход PLAYER

Существующий SDL devel пакет содержит полный zlib notice в `include/SDL2/SDL.h`, но не отдельный LICENSE; он включается целиком под `licenses/SDL2/`. Из существующего llvm-mingw берутся `LICENSE.TXT`, `COPYING.MinGW-w64-runtime.txt`, `COPYING.winpthreads.txt`. Runtime LICENSE/IPU NOTICE берутся из проверенных исходников; GS license/copying/copyright/notice включаются при поставке внешнего GS. Шрифты сохраняют OFL/notices на своих относительных путях.

**Проверенный wgpu binary release не содержит лицензий/third-party notices.** Поэтому `--wgpu-notices` обязателен для PLAYER и должен указывать на подготовленный сопровождающим каталог для **wgpu-native v29.0.1.1**:

```text
reviewed-wgpu-notices/
  LICENSE.MIT
  LICENSE.APACHE
  NOTICE                 # атрибуция wgpu + инвентарь лицензий реально связанных Rust dependencies
  ...                    # полные dependency notices/license texts при необходимости
```

Берите тексты из соответствующих pinned upstream/dependency sources, не из фикстур теста и не из произвольной иной версии. Экспортёр требует три непустых обязательных файла, включает весь каталог и связывает SHA256 каждого; он **не проводит юридическую экспертизу полноты NOTICE**. Отсутствие notices — явный blocker, а не причина выпустить ZIP без лицензий. Для SOURCE этот внешний бинарный licensing input не нужен: wgpu binary/devel SDK не поставляется.

### Отдельные текстуры титула и боя

Для частного PLAYER можно вынести 29 оригинальных TIM2 в `game-data/assets/loose-resources`:

```sh
python tools/export_loose_resources.py --elf "$DATA/boot.elf" --rpk "$DATA/assets/RPK.BIN" --output "$STAGE/loose-resources"
```

Добавь `--loose-resources "$STAGE/loose-resources"` к вызову упаковщика с `--player --game-data "$DATA"`. `$STAGE` — существующая папка, `loose-resources` — новый каталог. Имена, размеры и байты проверяются при упаковке и при проверке ZIP. В SOURCE эти игровые данные не входят. Файлы содержат исходную графику, не увеличенные копии. Если отдельный ресурс не принят во время игры, загрузчик использует оригинал из RPK.

## Что именно связывается и проверяется

1. Git HEAD runtime/GS равен `base_revision`; точный набор dirty/untracked source paths, SHA256 каждого, `git diff --binary HEAD` и project patch files равны reviewed binding. Все относительные пути проверяются **до чтения**: запрещены traversal, drive/ADS, Windows alias names, symlinks и case collisions в архиве.
2. Runtime receipt: `status=built`, `platform=windows-x64`, точная `runtime_source`, обязательные пять payload names с SHA256/размером; source hash текущего `tools/build_windows.py` и объявленных instrumentation scripts (включая `ui_text_hooks`, если producer их записал). Четыре canonical text bootstrap/overlay файла должны совпадать с runtime-копиями. Как только runtime содержит хотя бы один новый RU-модуль либо явно запрошены RU-пакеты, обязательны **все десять** `at1_text_source.hpp`, `at1_text_heap.hpp`, `at1_font_raster.hpp/.cpp`, `at1_ui_text.hpp/.cpp`, `at1_story_controls.hpp/.cpp`, `at1_input_prompts.hpp/.cpp`: точные mirrors и наличие в reviewed runtime binding. SOURCE дополнительно проверяет их наличие/хэши в обоих деревьях архива. Старый runtime без этих модулей не получает RU по догадке. **Names не расширяют эту legacy-группу:** отдельная необязательная пара `at1_name_text.hpp/.cpp` становится обязательной при наличии любой её canonical/runtime-копии, записи runtime binding или producer `name_text_hooks`. Нужны оба файла в `native/` и `runtime/include/` / `runtime/src/`, равные SHA256 и явные runtime bindings; SOURCE требует все четыре archive members и инструменты со всей Python import-цепочкой. При `name_text_hooks` обязательны также `text_hooks` и `ui_text_hooks`, точная source binding `tools/instrument_name_text_units.py` и ровно две записи `staged_module_sources`: **runtime path → SHA256-строка**, равная canonical source и runtime identity (не `{size,sha256}`). Только явный producer record переносится в `provenance.name_text_hooks`; staging без него не объявляется включёнными name hooks. Legacy без name-модуля/record экспортируется по прежнему контракту. Runtime/GS API headers должны быть одинаковы.
3. GS receipt: точная `source_binding`, API hash, static CRT, `pcsx2gs.dll` и полный точный inventory `resources/`, включая все обязательные DX11/common shaders и Roboto copyright. Debug PDB/MAP разрешены в build receipt, но не нужны игроку и не экспортируются.
4. Launcher receipt: обязательный **корневой** EXE, SHA/размер/identity и весь `build_launcher.SOURCE_BINDINGS`, включая `native/at1_launcher_frontend.hpp/.cpp`, `port_launcher.cpp` и producer script. SOURCE требует оба frontend-файла и их source bindings. Его accepted ELF совпадает с native receipt. Runtime/GS и launcher receipts сохраняются как **точные SHA/размер исходного receipt**; нормализованные source identities не зависят от исторических абсолютных build-путей.
5. Оба подготовленных шрифта, profile SHA, OFL SHA, notices, project-relative paths; portable defaults (ключ `iso` отсутствует, `textures` пуст, `user_data=user-data`, `desktop-fhd`, японский язык без auto-enabled text/UI packages), инструкции и лицензии. Исходный японский overlay/workbook не включается. RU payload — только явная пара PLAYER; SOURCE отвергает `.at1ru/.at1ui/.at1labels`, ELF/RPK/ISO и generated game units/table даже в переписанном, заново хэшированном manifest.
6. ZIP membership, CRC и SHA256/размер **каждого** файла проверяются до публикации. После формирования ZIP повторно открываются bindings/receipts, инвентаризируются исходники и считаются входные хэши: добавление/изменение source/payload/receipt отменяет экспорт. Новый ZIP публикуется exclusive-create, затем читается его SHA256; временный ZIP удаляется. Пакетные данные не распаковываются.

`package-manifest.json` не хэширует сам себя (невозможная самоссылка); SHA целого ZIP находится в stdout export receipt. Локальные hashes/provenance не являются цифровой подписью: `--verify` проверяет целостность относительно вложенного manifest, а не доверие к неизвестному отправителю. SOURCE и PLAYER должны иметь одинаковый режим native-only/двухрендерный, runtime identity и source-binding hashes, а при включении внешнего GS — также его identity; для именования выпуска используйте один завершённый набор входов, не меняйте источник между двумя вызовами.

## Сборка из SOURCE

SOURCE содержит отобранный project code/docs/config/patches/tests/шрифты, patched runtime в `upstream/runtime`, licenses и manifest. Двухрендерный вариант дополнительно содержит **весь standalone GS subtree с его соседними vendored PCSX2/DirectX sources** в `upstream/gs/third_party/src/pcsx2gs`; native-only вариант его не включает. Исходники уже patched; не накладывайте patches второй раз. Git metadata, game-specific shader caches другого проекта, оригинальные игровые файлы, generated game C++ и SDK не нужны в публичном SOURCE. Рецепт ниже использует CMake напрямую, а не workstation defaults существующих `build_gs.py`/`build_windows.py`.

Для повторного создания RU-пакетов нужны **свой совместимый ISO** (собственные приватно извлечённые ELF/RPK и каталог) и **отдельно предоставленный translation kit** с авторскими целями, описанными в `localization/RU_OPENING.md`. `tools/compile_native_text_overlay.py` и `tools/compile_native_ui_text.py` поставляются как исходники; они заново проверяют реальный источник. Оригинальные каталоги, source-bound UI JSON с исходными байтами, XLSX/переводческий архив и `.at1ru/.at1ui` не копируются в SOURCE. Полученные пакеты и generated game code держите в приватной рабочей папке. Ни наличие инструментов, ни приведённый desktop-рецепт не означает выполненный полный rebuild RU-v10 из SOURCE: актуальные producer bindings/инструментацию и такую приёмку обеспечивает владелец финальной сборки отдельно.

Это **самодостаточная по исходникам папка**, не готовый compiler SDK. На машине разработчика нужны CMake >=3.21, Ninja, Python >=3.10, Clang/llvm-mingw для runtime и MSVC + Windows SDK для GS. Проверенная toolchain: llvm-mingw `20260616-ucrt-x86_64` (clang 22.1.8), CMake 3.31.8; GS собирался MSVC с `/MT`. Разработчик задаёт расположение инструментов сам; путь `/home/xipong/agent-work-main` не является build prerequisite.

Отдельные pinned **compile-time** dependencies (не скрытые sibling runtime paths):

- [SDL2-devel-2.32.10-mingw.zip](https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-devel-2.32.10-mingw.zip), SHA256 `f15cff5fca62ec9381a016ef1d42a95c638cd72d2f226ba5781c76fe43dbd1ac`; SDL root — подпапка `SDL2-2.32.10/x86_64-w64-mingw32`.
- [wgpu-windows-x86_64-gnu-release.zip v29.0.1.1](https://github.com/gfx-rs/wgpu-native/releases/download/v29.0.1.1/wgpu-windows-x86_64-gnu-release.zip), SHA256 `d471e3614733c1d4ddd61bfd19868356477d0d37bf531bf8c6cb64a7f579bd2a`; root содержит `include/`, `lib/libwgpu_native.a`.
- В открытых исходниках сохранены upstream notices. Базовый runtime: `https://github.com/exoteric33/ps2-native-recomp.git` @ `5d1ebbcf133cb3c31df75a294dbe38e30734c1ce`; GS: `https://github.com/w1284603830/PS2Recomp-Fixer.git` @ `c5a71482dd99f1351bd1ac9d9549098645ddf12c`. Для компиляции SOURCE не требуется повторно клонировать эти репозитории.

### Windows PowerShell: прямой рецепт

Используйте короткую папку SOURCE и свежую **приватную** рабочую папку вне SOURCE. Переменные `AT_*` задаёт разработчик; `$env:AT_ELF` — точный retail ELF: собственный извлечённый `SLPS_256.04` либо `game-data/boot.elf` из matching PLAYER, SHA256 `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`. SOURCE сам игровых данных не содержит.

```powershell
# Выполнить из корня распакованного SOURCE. Все AT_* — явные местные настройки.
# AT_WORK: новая приватная рабочая папка; AT_CXX: ...\bin\clang++.exe;
# AT_NINJA: ninja.exe; AT_SDL: SDL devel root; AT_WGPU: wgpu release root;
# AT_ELF: собственный точный retail ELF. cmake/python должны быть на PATH.
$src = (Get-Location).Path
$work = $env:AT_WORK
if (Test-Path $work) { throw 'Choose a fresh private AT_WORK folder' }
New-Item -ItemType Directory $work | Out-Null
$native = Join-Path $work 'native'
$raw = Join-Path $work 'raw'
$text = Join-Path $work 'generated-text'
$generated = Join-Path $work 'generated'
$entries = Join-Path $work 'bootstrap-entries.txt'
$hooks = Join-Path $work 'text-hooks-binding.json'
$runtime = Join-Path $src 'upstream/runtime'
$configure = @('-S', $runtime, '-B', $native, '-G', 'Ninja',
  '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_CXX_FLAGS=-ffp-contract=off',
  "-DCMAKE_CXX_COMPILER=$env:AT_CXX", "-DCMAKE_MAKE_PROGRAM=$env:AT_NINJA",
  "-DSDL2_DIR=$env:AT_SDL/lib/cmake/SDL2", "-DPS2_WGPU_DIR=$env:AT_WGPU")
cmake @configure
if ($LASTEXITCODE) { throw 'runtime configure failed' }
cmake --build $native --target eerecomp --parallel 2
if ($LASTEXITCODE) { throw 'translator build failed' }
python -c "import sys; from pathlib import Path; sys.path.insert(0, 'tools'); from build_windows import bootstrap_entries; Path(sys.argv[2]).write_text(''.join(f'{v:x}\n' for v in bootstrap_entries(Path(sys.argv[1])).values()))" $env:AT_ELF $entries
if ($LASTEXITCODE) { throw 'bootstrap entries failed' }
& "$native/eerecomp.exe" $env:AT_ELF --entries $entries --out $raw
if ($LASTEXITCODE) { throw 'translation failed' }
python tools/instrument_text_units.py snapshot --input $raw --elf $env:AT_ELF --binding $hooks
if ($LASTEXITCODE) { throw 'hook snapshot failed' }
python tools/instrument_text_units.py apply --input $raw --elf $env:AT_ELF --binding $hooks --output $text
if ($LASTEXITCODE) { throw 'hook application failed' }
# Полный desktop pipeline; все outputs новые и находятся внутри $work.
$fast = Join-Path $work 'generated-fast'
$wide = Join-Path $work 'generated-wide'
$dialogue = Join-Path $work 'generated-dialogue'
$desktop = Join-Path $work 'generated-desktop'
$recipe = Join-Path $work 'generated-recipe'
$battle = Join-Path $work 'generated-battle'
$ui = Join-Path $work 'generated-ui'
$uiHooks = Join-Path $work 'ui-hooks.json'
$nameHooks = Join-Path $work 'name-hooks.json'
$wideHooks = Join-Path $work 'wide-hooks.json'
$api = "import sys; from pathlib import Path; sys.path.insert(0,'tools'); from build_windows import apply_api_transform; a=sys.argv[1:]; apply_api_transform(*(Path(v) for v in a[:4]), **({'desktop_modal':True} if len(a)>4 else {}))"
python -c $api tools/instrument_fastboot_units.py $text $fast $env:AT_ELF
if ($LASTEXITCODE) { throw 'fastboot instrumentation failed' }
python tools/instrument_widescreen_units.py snapshot --input $fast --elf $env:AT_ELF --binding $wideHooks
if ($LASTEXITCODE) { throw 'wide snapshot failed' }
python tools/instrument_widescreen_units.py apply --input $fast --elf $env:AT_ELF --binding $wideHooks --output $wide
if ($LASTEXITCODE) { throw 'wide instrumentation failed' }
python -c $api tools/instrument_dialogue_pointer_units.py $wide $dialogue $env:AT_ELF
if ($LASTEXITCODE) { throw 'dialogue instrumentation failed' }
python -c $api tools/instrument_pointer_units.py $dialogue $desktop $env:AT_ELF desktop
if ($LASTEXITCODE) { throw 'desktop modal instrumentation failed' }
python -c $api tools/instrument_recipe_pointer_units.py $desktop $recipe $env:AT_ELF desktop
if ($LASTEXITCODE) { throw 'recipe instrumentation failed' }
if (Test-Path "$runtime/runtime/include/at1_battle_pointer.hpp") {
  python -c $api tools/instrument_battle_pointer_units.py $recipe $battle $env:AT_ELF
  if ($LASTEXITCODE) { throw 'battle instrumentation failed' }
} else { $battle = $recipe }
# UI получает полную desktop-цепочку; его output — свежая промежуточная папка.
python tools/instrument_ui_text_units.py snapshot --input $battle --elf $env:AT_ELF --binding $uiHooks
if ($LASTEXITCODE) { throw 'UI snapshot failed' }
python tools/instrument_ui_text_units.py apply --input $battle --elf $env:AT_ELF --binding $uiHooks --output $ui
if ($LASTEXITCODE) { throw 'UI instrumentation failed' }
# Names выполняются ПОСЛЕ UI, финальный output $generated ещё не существует.
python tools/instrument_name_text_units.py snapshot --input $ui --elf $env:AT_ELF --binding $nameHooks
if ($LASTEXITCODE) { throw 'name snapshot failed' }
python tools/instrument_name_text_units.py apply --input $ui --elf $env:AT_ELF --binding $nameHooks --output $generated
if ($LASTEXITCODE) { throw 'name instrumentation failed' }
# Source-owned native stages follow names; texture labels MUST remain last.
foreach ($stage in @(@('resource','at1_native_resources'), @('audio','at1_native_music'), @('texture_label','at1_texture_labels'))) {
  $mode = $stage[0]
  if (Test-Path "$runtime/runtime/include/$($stage[1]).hpp") {
    $next = Join-Path $work "generated-$mode"
    $binding = Join-Path $work "$mode-hooks.json"
    $script = "tools/instrument_$($mode)_units.py"
    python $script snapshot --input $generated --elf $env:AT_ELF --binding $binding
    if ($LASTEXITCODE) { throw "$mode snapshot failed" }
    python $script apply --input $generated --elf $env:AT_ELF --binding $binding --output $next
    if ($LASTEXITCODE) { throw "$mode instrumentation failed" }
    $generated = $next
  }
}
cmake @configure "-DPS2_GENERATED=$generated" '-DPS2_GAME_LIB=' '-DPS2_RUNTIME_LIB='
if ($LASTEXITCODE) { throw 'game configure failed' }
cmake --build $native --target ps2run --parallel 2
if ($LASTEXITCODE) { throw 'native build failed' }
if (Test-Path "$runtime/host/at1_cursor.hpp") {
  New-Item -ItemType Directory -Force "$native/assets/cursors" | Out-Null
  Copy-Item "$src/assets/cursors/*.rgba" "$native/assets/cursors/"
}
# Готовый runtime: $native/ps2run.exe -> новый player/ArTonelico.exe.
# Launcher: та же явная toolchain; никакого соседнего source tree.
& $env:AT_CXX -std=c++20 -O2 -g0 -static -municode -mwindows -Wall -Wextra -Werror `
  -DUNICODE -D_UNICODE '-Wl,--no-insert-timestamp' native/port_launcher.cpp `
  -lbcrypt -lshell32 -lcomdlg32 -luser32 -o "$work/ArTonelicoLauncher.exe"
if ($LASTEXITCODE) { throw 'launcher build failed' }
```

Цепочка текущего SOURCE: **text → fastboot → wide → dialogue → pointer → recipe → battle → UI → name → resource → audio → texture_label**. Battle-стадия нужна при наличии её runtime-модуля; builder использует `--battle-pointer-hooks` вместе с `--pointer-hooks --dialogue-pointer-hooks`. UI producer связывает `at1_ui_text.*`, `at1_input_prompts.*`, `at1_system_menu.*` и shared `at1_native_ui.hpp`. Собственные cursor assets уже включены: для готового EXE сохраняй соседнюю папку `assets/cursors`, для их пересоздания из SVG нужен Pillow. Цепочка старого SOURCE без battle-модуля пропускает battle. `snapshot`/`apply` имён используют собственный ELF и reviewed complete consumer unit; неизвестный unit нельзя «исправлять» добавлением его digest без review. `at1-name-instrumentation.json` создаётся в финальном `$generated`. Для legacy SOURCE без пары имён закончите после UI и перед CMake задайте `$generated = $ui`; не добавляйте отсутствующие modules/hooks по догадке. Ни один этап не импортирует старые writable game/runtime archives: `PS2_GAME_LIB` и `PS2_RUNTIME_LIB` явно пусты, финальные generated C++ компилируются заново.

Для двухрендерного SOURCE GS собирается в **Developer PowerShell for VS / x64 Native Tools shell**, где доступны `cl.exe` и Windows SDK. Повторно задайте `$src`/`$work`, если это другой shell:

```powershell
$gs = Join-Path $src 'upstream/gs/third_party/src/pcsx2gs/pcsx2-gs'
$gsbuild = Join-Path $work 'gs'
cmake -S $gs -B $gsbuild -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_C_COMPILER=cl.exe -DCMAKE_CXX_COMPILER=cl.exe `
  -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
if ($LASTEXITCODE) { throw 'GS configure failed' }
cmake --build $gsbuild --target pcsx2gs --parallel 2
if ($LASTEXITCODE) { throw 'GS build failed' }
# $gsbuild/pcsx2gs.dll + ВСЯ $gsbuild/resources -> новый player/gs/.
```

Соберите свежую player-папку по inventory первой секции: EXE, SDL2, compiler DLLs из соответствующей toolchain, config, fonts, инструкции и все licenses; GS resources нужны только двухрендерной поставке. Generated C++, extracted ELF/ISO, build caches и test overlay оставьте приватными. Прямой рецепт сохраняет возможность сборки из relocated SOURCE без workspace/`.git`; он **не создаёт producer receipts автоматически**, не переименовывает чужие receipts и не заявляет bit-for-bit воспроизводимость. Для нового официального экспорта сопровождающий должен получить настоящие receipts от build producers и их reviewed bindings. Приведённая Windows-компиляция из SOURCE не была выполнена экспортёром; это рецепт, выведенный из проверенных build commands, а не дополнительная native acceptance.

## Тесты и финальная приёмка

```bash
/home/xipong/agent-work-main/scripts/agent-storage run --task at-package-tests -- \
  /home/xipong/agent-work-main/scripts/agent-python -B tests/test_package_port.py
```

Suite использует маленькие вымышленные PE/files и настоящие локальные Git repositories. Через настоящий CLI проверяются PLAYER/SOURCE archive generation/readback, точные relative paths/receipts, отсутствие unpacked duplicates, missing root launcher, tampered fonts/DLLs, stale source/receipt/driver, canonical/runtime mirror, отсутствующие/unbound GS shaders, overwrite, traversal/ADS/Windows aliases, symlinks, неизвестная PE dependency, notice blocker, portable defaults, SOURCE exclusions и archive membership/CRC/hash checks. RU-кейсы покрывают opt-in пару, точные пути/хэши, magic/размеры/обычные файлы, японский default, missing/drift/tamper каждого нового модуля и отмену экспорта при изменении пакета после ZIP. Names проверяются отдельно: положительный SOURCE/PLAYER export, missing/tampered/односторонние mirrors даже после source rebinding, отсутствие canonical/runtime hash binding, точный script и SHA-string staged inventory, обязательные text/UI producer records, rewritten manifests и legacy без names. Отдельная relocation-проверка импортирует **настоящий** name instrumenter и его зависимости только из распакованного тестового SOURCE в пути с пробелами. Вымышленные пакеты не доказывают семантическую корректность перевода. Настоящий игровой код, ISO, окна и SDK не запускаются.

Перед выпуском распакуйте PLAYER и SOURCE во временный путь с пробелами, проверьте запуск из `game-data` без старых деревьев и посмотрите итоговый кадр и логи. Успешные тесты экспортёра не заменяют запуск игры.
