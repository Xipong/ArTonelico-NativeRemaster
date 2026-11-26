# Карта Ar tonelico Native Remaster

[Направление проекта](../PROJECT_DIRECTION.md) · [Владельцы подсистем](build/native-subsystem-owners.md) · [Scope публичного релиза](RELEASE_SCOPE.md) · [Сборка](../SOURCE-BUILD.md) · [Запуск](../README-launcher.md) · [Проверки](testing/portable-validation.md)

## Что исполняется

`ArTonelico.exe` → встроенный лаунчер → SDL2/host → статически перекомпилированный EE-код и нативные игровые операции → собственный WGPU-рендерер. Лаунчер принимает установленный `game-data` и отдельный пользовательский каталог. ISO и AT1PAK нужны для офлайн-импорта, не для запуска. PLAYER читает установленный Layout, а не монтирует образ. EE/VU JIT удалён; AOT и интерпретатор для оставшихся VU-программ не являются сменными графическими режимами. Поддержанные сценовые слои рисуются на нативной цели; остальные используют оставшиеся операции GS этого же рендерера, а не внешний эмулятор. Владелец симуляции отделён от планировщика показа.

## Куда идти за изменением

Общие обязанности нативного пути закреплены за texture resource manager,
scene renderer, material pipeline, HSE recipe compiler, text renderer,
UI canvas, input dispatcher, motion presenter и simulation clock.
[Таблица владельцев](build/native-subsystem-owners.md) перечисляет реальные
потребители, границы исходных адаптеров и время жизни результатов.

| Если сломано… | Точка входа и владелец | Контракт / ближайшая проверка |
|---|---|---|
| Нужно изменить HUD 16:9, размер/отступ боевой надписи или посмотреть сетку атласа | `python tools/ui_layout.py list` → `config/ui-layout.json`; текст — `battle.at1text`; карта recipe — `tools/texture_label_editor.html` | [Редактирование UI](ui/ui-authoring.md), `tests/test_ui_layout.py`. Каталог перечисляет реальные editable consumers и единицы; `set` обновляет оба runtime-заголовка |
| Запуск, обнаружение компонентов, язык, настройки запуска | `native/port_launcher.cpp`, `config/launcher-defaults.ini`; `upstream/runtime/host/main.cpp` принимает подготовленный запуск | `tests/test_port_launcher.py`, `tools/probe_portable.py`; [лаунчер](../README-launcher.md) |
| Клавиатура, мышь, подсказки и выбор команды | `upstream/runtime/host/window.cpp`, `keymap.cpp`; `native/at1_desktop_pointer.*`, `at1_battle_pointer.*`; `tools/instrument_battle_pointer_units.py` для боевых селекторов | [События ввода](input/core/native-input-events.md), [боевой выбор](input/battle/native-battle-pointer.md), `tests/test_battle_desktop_pointer.py`. Координаты привязаны к реально показанному кадру и живому владельцу меню |
| Диалог пропадает или смещается при 16:9/DPI | `native/at1_ui_text.cpp`, общий профиль `config/ui-layout.json`, `native/at1_hud_canvas.hpp` | [Редактирование UI](ui/ui-authoring.md), `tests/test_native_dialogue_ink.py`: отказ нативного вывода сохраняет исходную реплику в том же кадре и не продвигает затухание дважды. |
| PC Settings, шрифт, диалог | `native/at1_system_menu.*`, `at1_pc_settings_model.hpp`, `at1_text_overlay.*`, `at1_font_raster.*`; транзакции в `upstream/runtime/host/` | [Модель настроек](ui/settings/native-pc-settings-model.md), [типографика](localization/native-russian-adapter.md), `tests/run_in_game_settings.py`, `tests/test_native_text_overlay.py` |
| Пол, края 16:9, декорации, HUD, VFX | `native/at1_widescreen.*` / `tools/instrument_widescreen_units.py` до отправки геометрии; `upstream/runtime/runtime/src/gs/gs.cpp` → `hwdraw.cpp::scene_picture` → `gpu.cpp::present` | [Ранний клип](rendering/widescreen/native-scene-side-clip.md), [портрет и камень](rendering/widescreen/native-portrait-panel.md), [покадровый аудит](rendering/presentation/native-target-resolution.md). Сравнивать отдельно геометрию, текстурный стык и `fitted` у финального кадра |
| Режимы HSE-эффекта, волны и их перенос | `tools/hse_effect_inventory.py` → `engine/include/at1/effect_recipe_compiler.hpp`, `effect_plain_recipe.hpp` и `runtime/include/at1_effect_recipe_binding.hpp` внутри `upstream/runtime`; `at1_effect_graph_cut.hpp` владеет границей заменённых raster kicks | [Все 38 режимов и команды](rendering/hse/effect-mode-inventory.md), [plain/layered и прямой HSE](rendering/hse/native-plain-layers.md); `tests/test_effect_recipe.py` проверяет source/continuation, `test_effect_plain_family_wgpu.py` и `test_surface_compositor_wgpu.py` — цвет, depth, материалы и отказ на Vulkan |
| Фризы, мерцание, потеря устройства, частота вывода | `upstream/runtime/runtime/src/gs/gpu/gpu.cpp` — запись, очередь и изображение; `upstream/runtime/host/presentation.hpp` / `window.cpp` — дедлайн и окно | [Тайминг](rendering/presentation/presentation-timing.md), `tests/test_gpu_upload_batch.py`, `tests/run_gpu_presentation.py`. Игровые тики, уникальные изображения, app presents и физическая развёртка — разные метрики |
| Титул/ролики, декодирование или выбор текстур | `tools/instrument_menu_keyboard_units.py` для титула; `upstream/runtime/runtime/include/at1_fmv_frame.hpp` и `upstream/runtime/runtime/src/gs/` для роликов; `native/at1_hd_textures.*` и `src/pcsx2_replacement_key.hpp` для ключей совместимости паков | [Полосовые фоны](rendering/scene/native-title-backdrop.md), [замена текстур](content/textures/hd-textures.md), `tests/test_fmv_aot_gif.py`. Ключ формата не вводит внешний GS |
| Ошибка исполнения исходной игры, события, загрузка | `upstream/runtime/recomp/`, `tools/instrument_*_units.py`; `upstream/runtime/engine/` для нативных ресурсов и событий; `upstream/runtime/runtime/src/system.cpp` для жизненного цикла | [Единый граф](build/native-only-pipeline.md), `tests/test_instrumentation_composition.py`, `tests/test_native_event_vm.py`, `tests/test_native_state_layout.py` |
| Формат игровых файлов, музыка и звук | `tools/` импортирует retail; `upstream/runtime/runtime/src/at1_native_resources.cpp` и `upstream/runtime/runtime/src/iop/` обслуживают запросы и звук | [Компоненты](content/resources/component-data-format.md), [аудиомодуль](audio/README.md); `tests/test_native_resources.py`, `tests/test_audio_cpu.py` |
| Runtime не находит EE entry / файл | `upstream/runtime/runtime/src/dispatch.cpp` (AOT), `src/disc.cpp` (установленный Layout) в том же runtime | `tests/test_static_dispatch.py`, `tests/test_component_disc_reader.py`; [граница runtime и офлайн-инструментов](build/native-only-pipeline.md). |
| Компиляция и поставка | `tools/build_local_translator.py` → `tools/build_windows.py` (`NATIVE_TRANSFORMS`) → `tools/package_port.py`; `tools/ci_windows_runtime.py` использует тот же граф | [SOURCE/PLAYER](build/portable-package.md), [Windows CI](build/windows-runtime-ci.md), `tests/run_portable.py --aot` |

## Как найти актуальный код

- `native/` — исходный владелец большинства адаптеров. Их зеркала в `upstream/runtime/runtime/` собираются в PLAYER. Точные соответствия перечисляют сборщик и экспортёр; зеркала должны совпадать. `upstream/runtime/host/` и runtime-only код рендера/аудио редактируются на месте. [Примеры владельцев и зеркал](build/native-extension-map.md).
- Для текущих проверок бери исходники и заголовки runtime из `upstream/runtime`. Приватный `runtime-desktop-v2` — вход только для воспроизведения исторических проверок, привязанных к старой сборке; не копируй туда текущие исправления. Приватные retail ELF, AOT и записи игры — отдельные входы стендов, а не второе дерево исходников.
- `tools/` генерирует AOT из закреплённого ELF и применяет изменения в порядке `NATIVE_TRANSFORMS`. Сгенерированный C++ — артефакт, а не исходник для ручной правки. Смена порядка или добавление зависимости проверяется на полном графе трансформаций.
- `game-data/`, `localization/`, `assets/`, `config/` описывают разные входы пакета. Полный retail-импорт, сохранения, снимки GPU и сборки находятся вне Git. Абсолютные пути и хеши конкретных прогонов относятся к их квитанциям, не задают интерфейс проекта.

## История

Карта выше ведёт в действующий код. Исторические отчёты и результаты предыдущих выпусков — в Git: `git ls-tree -r --name-only 981e2b3 docs`, затем `git show 981e2b3:docs/<файл>`. Для перевода начни с [маршрута русификации](localization-workflow/ar-tonelico.md), а не с истории прототипа.

## Как проверить готовность

1. Проверить один реальный producer → consumer: кто владеет результатом, как он доходит до экрана/действия и что происходит при отказе. При переносе на нативный путь сохранить порядок, игровые побочные эффекты, отмену и сохранения.
2. После крупных изменений запустить штатные профильные модули и [общую проверку с AOT](testing/portable-validation.md). Пропуски недоступных retail/SDK fixtures не считать успешными проверками.
3. Пройти проблемные действия в обычном Windows PLAYER на изолированной карте: титул и настройки, выход из диалога, бой до атаки и выхода из него, продолжение из сохранения, обычное поле и переход. [Маршрут Виолы/Немо](testing/qa-ru-nemo-route.md) возвращает проверяемый поздний старт. Проверка включает фактический результат действия и новые кадры, а не одно достижение лимита EE. Ручной плейтест и прохождение всей кампании — отдельная работа.
4. Для визуальной правки сохранить японский контроль и совпадающие кадры кандидата. Композицию оценивать по целому кадру, швы/резкость — по 1:1 PNG. Для скорости нужен отдельный прогон без readback, для VRR — физический наблюдатель. Финальную выдачу привязывать к точному EXE.
