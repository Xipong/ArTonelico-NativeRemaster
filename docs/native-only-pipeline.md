# Единый native PC pipeline

Текущий производственный профиль — `at1-native-pc-v1`. Его public entrypoint — `ArTonelico.exe`; SDL2, WGPU, complete shader ABI и встроенная проверка запуска обязательны.

## Что включается в каждую сборку

`tools/build_windows.py`, Windows CI и verifier текущего SOURCE используют общий упорядоченный `NATIVE_TRANSFORMS`:

| Стадия | Подключаемая возможность |
|---|---|
| `text` | Source-bound диалоговый текст |
| `fastboot` | Native управление поддержанным открытием титульного экрана |
| `widescreen` | Наблюдение источников кадра и UI для native-проекции без изменения камеры/XYZ |
| `dialogue_pointer` | Мышиное управление диалогами |
| `pointer` | Desktop pointer и модальные UI consumers |
| `recipe_pointer` | Мышиное управление рецептами |
| `menu_keyboard` | Клавиатурное управление меню |
| `battle_pointer` | Поддержанные указательные действия в бою |
| `ui_text` | Native UI-текст и source adapters |
| `name_text` | Native обработка имён |
| `resource` | Native resource readers и связанные игровые adapters |
| `audio` | Source-bound native audio adapters |
| `texture_label` | Native текстовые заголовки и боевые подписи |

Код возможностей всегда входит в профиль. Выбор языка, установленного художественного/музыкального контента, режима звука и пропуска вступления остаётся настройкой игрока. Например, полный текстовый producer не добавляет отсутствующий переводный пакет.

## Удалённые производственные варианты

| Область | Удалено | Поддержанный путь |
|---|---|---|
| Запуск | Win32 frontend, отдельный launcher/process spawn | Встроенный entrypoint в `ArTonelico.exe` |
| Старые приложения | Browser host/HTML player и универсальный WinForms disc builder | Один игровой entrypoint; сборка по корневому SOURCE-BUILD |
| Renderer | Внешний GS bridge/DLL/vendor, CPU rasterizer, SDL software presenter | Native WGPU и GPU presenter |
| GPU-платформа | Browser device/poll/canvas branches и browser tile-worker stubs | Native device, worker queues и идентичность реального окна |
| Экспериментальная графика | `PS2_GPU_HW`, duplicate replay/targets, hwcache, probe shader branches | Один native sampler и ownership/submission pipeline |
| Шейдер | Override/урезанный ABI и альтернативные depth-load/sampler entrypoints | Полный встроенный shader с обязательной валидацией |
| Настройки | `renderer`, integer `scale`, отдельные frontend saves | `render_percent` и общий `player-settings.ini` |
| Управление | Raw PS2/старые desktop defaults, автоматическая миграция раскладок и GoW Roll/Rage macros | Одна PC-схема; пользовательские назначения читаются буквально, включая Help/Menu |
| Звук | Late KON/reverb bypass, V1/V2 music manifest, отдельное разрешение loops | Штатный SPU2 mixer и единый V3 provider |
| VU | WebAssembly compiler, browser JIT cache и browser runtime stubs | Native AOT/live compilation с сохранёнными VU semantics |
| Файлы и сохранения | Browser no-op locks, browser-исключения backups/durable writes и scheduler/yield API | Native Windows/POSIX IO, locks, backups и guards операций состояния |
| Сборка | Opt-in наборы hooks, private альтернативные builders, browser/experimental targets | Все стадии `NATIVE_TRANSFORMS`, embedded SDL2/WGPU player |
| Упаковка | Dual-renderer/sidecar/частичные профили и patch-list source bindings | Текущий SOURCE/PLAYER с полным source inventory |

Архивные patch bundles и snapshot-привязки старых выпусков удалены из текущего дерева. Для нового изменённого runtime создаётся новый явный source-tree snapshot; для чистого Git используется его собственный inventory. Все нативные ресурсы и их producer/consumer dependencies входят в обязательный профиль; сокращённые исторические inventories не являются отдельным вариантом PLAYER/SOURCE.

## Графика и звук, которые всё ещё нужны игре

Оригинальная AOT-логика, IOP/SPU2 transport, VU и GS VRAM semantics остаются частью работающей игры. Это не переключаемые альтернативные backend. Их нельзя удалить без замены соответствующих игровых consumers.

Native PC scene target обслуживает поддержанные geometry/alpha/depth/PABE/feedback случаи; плотный UI и глифы компонуются в штатном renderer. Для ещё не перенесённых alias/mip/depth/feedback операций остаётся единственный compute GS pipeline. Полная перезапись всех эффектов и всей логики кампании этим переходом не заявляется.

Проекция 16:9 выполняется на native scene target с сохранением исходной 4:3 GS-семантики. Ранние игровые проверки видимости ещё требуют переноса; при отказе native scene исходный кадр сохраняет 4:3. Подробности и границы проверки: [native-widescreen.md](native-widescreen.md).

Музыкальный V3 provider проверяет фактические cue identity, ADX geometry, source window, loop points и порядок публикации. Оригинальные cue остаются источником музыки, когда replacement не установлен или не соответствует контракту. Это необходимое поведение необязательного музыкального пака. Qualification-only native CRI/control-plane модули не являются готовой заменой production IOP/SPU2.

## Проверка перехода

Проверки выполняются на конкретных изменённых компонентах: shader execution, GPU ownership/coherence, source/build/export integrity, embedded startup/environment, аудио и транзакции настроек. Synthetic GPU cases проверяют пиксели на настоящем WGPU backend, но не заменяют прохождение retail-сцен. CPU fixtures с mock API проверяют ownership и порядок вызовов, но не измеряют GPU performance.

Сводка фактически выполненных проверок и пропусков находится в PR перехода. Команды повторяемых проверок описаны в [portable-validation.md](portable-validation.md). Полный Windows link, запуск PLAYER с matching component data и игровые сценарии требуют отдельной платформенной приёмки той же ревизии.

[Сборка](../SOURCE-BUILD.md) · [Упаковка](portable-package.md) · [Руководство игрока](../README-launcher.md)
