> Historical checkpoint: this document records its original revision. The current supported build and removed routes are described in [native-only-pipeline.md](native-only-pipeline.md). Commands for retired backends below are not current instructions.

# Ar tonelico Native Remaster — native-first iteration

## Текущая интеграция: Rodin A / dense native captions

Вариант **A** реализован в production caption consumer и плотном WGPU UI. Windows-сборка содержит 12 AOT stages; runtime EXE SHA-256 `ce8330bbbd0a701af6e3bf11ea5be27ab4da1a3db61d9dd02fdda061fc17cdb2`. [Оформление](texture-label-art-direction.md), [контракт](native-texture-labels.md).

| Проверка | Наблюдаемый результат |
|---|---|
| Холодный запуск → RU «Справка» | 11300 EE frames; 693 native caption submissions, 0 source refusals и presentation failures; заголовок просмотрен, без обрезки |
| Настройки ПК и возврат | 12500 EE frames; native PC panel читаем; host preview 60→120→60, cancel/return приняты; исходный INI сохранён |
| Японская «Справка» | 11300 EE frames; original Japanese heading и UI, captions выключены, presentation failures 0 |
| Распакованная PLAYER, путь с пробелами | 718 payload files сверены с SHA/CRC; JP/RU dry-run; настоящий public launcher → RU cold startup 1200 frames, exit 0 |
| Исправление caption admission | 42 tests / 11 subtests passed, включая production compiler/consumer с ASan/UBSan и отрицательные wrapper/owner cases |

Причиной первого отказа caption оказался пропущенный 32-byte frame `11e3d4` в проверке call chain и CPU fixture. Исправлены оба потребителя, добавлены ELF/AOT pins; original fallback не отключался. При em24 нативно помещаются пять полных заголовков, ещё шесть сохраняют прежние sprites без уменьшения и обрезки. Layout refusal не является успешной нативной заменой.

Optional `localization/ru-opening/menu.at1labels` действует только при `renderer=native` + `language=ru-opening`; JP/PCSX2/отсутствие каталога сохраняют оригинальный путь. Launcher: 6 native Windows tests; lifecycle: 80 pre-mutation checks. Для активного каталога требуется cold boot, не старый runtime checkpoint.

PLAYER и SOURCE экспортированы с проверкой membership/CRC/SHA. Предыдущая PLAYER, ISO и пользовательские сохранения не изменялись; игровые проверки использовали приватный non-input desktop и отдельную QA-карту. Проверки выполнялись с dummy audio, поэтому это не прослушивание качества звука. Полное прохождение, Steam Deck/Proton и широкая аудио/видеоматрица не выполнены. Новый runtime без игровых данных предназначен для отдельной загрузки; полный локальный PLAYER и исследовательский Rodin-каталог не входят в GitHub-публикацию.

Positioned-read эксперимент завершён и отклонён: целевой Windows full-component не ускорился. Сохранён 64-KiB buffered reader с slicing-by-8 CRC; [замеры](native-pak-startup.md).

## Продолжение: native-first-sprint

Implementation-first проход объединён в рабочем дереве:

- Native PC child-list → собственный glyph atlas/geometry/canvas → отдельный WGPU compute, с original fallback; кириллица не проходит через guest parser. [Контракт](native-ui-render-slice.md).
- Source-ID замены TIM2 CT16/CT16S/CT24 без legacy GS-key; передача владения resource blob без второй полной копии и повторное использование immutable catalog.
- CRC32/IEEE slicing-by-8: на полном RPK CRC CPU-cost 2.478 → 0.609 с; это компонентный замер, не время загрузки игры. [Измерение](native-pak-startup.md).
- Общий guarded bulk-copy в четырёх IOP read consumers, с исходными RAM mirrors, watch/MMIO fallback и job timing. [Файловый путь](native-audio-file-seam.md).
- SSE2 gain/mix в действующем ADMA PCM consumer; scalar/IRQ fallback и исходные sample/DMA clocks сохранены. Это не полная замена SPU2/ADX. [Звук](native-spu2-input-mix.md).
- Канонический exporter/reader поддерживает `--native-only` для PLAYER/SOURCE без внешней PCSX2 GS сборки; native WGPU compatibility renderer остаётся.

Полная Windows-сборка со всеми 11 AOT стадиями завершилась успешно:
`builds/ArTonelicoNative/private/native-windows/native-first-sprint`.
Композиция новой UI-вставки с widescreen и name stage исправлена через exact inverse/replay и прежние complete-unit pins, без whitelist новых произвольных hashes.

Создана отдельная candidate-папка `builds/ArTonelicoNative/releases/native-first-sprint/PLAYER`; прежняя `native-first-engine/PLAYER` сохранена. Source binding и payload hashes проверены при staging, public launcher dry-run прошёл.

**Native PC UI подтверждён в linked-game diagnostic runtime:** после исправления RAM-only отказа для штатных scratchpad packet buffers и добавления format-aware CT24 target shader выполнил **200 native_ui dispatches**. На фактическом framebuffer читаются полные русские PC-подписи. Также исправлено восстановление `a0` при возврате к original list после настоящего DMA flush. Прогон: 601 EE frames / 2431 presents / 0 present failures.
Evidence: `logs/agent-runs/at-ui-live-native-positive-7beee4b37c1f4024ab5697c8ebf70286/kept/out/`.
Диагностическая сборка: `builds/ArTonelicoNative/private/native-windows/native-ui-admission-fix-diag2`, с отдельным `diagnostic-build.json`, не canonical build receipt. Candidate PLAYER пока не обновлена; объединённая каноническая сборка и edit/apply/return остаются после текущего swarm по текстурным надписям. Runtime binding перед ней нужно пересоздать по завершённым исходникам.

Первый прогон до этого исправления остаётся историческим отказом: `native_ui=0`, латинский fallback, 601 EE / 2403 presents / 0 failures. Его evidence сохранён: `logs/agent-runs/at2-native-ui-scene-96caa815177c4ab882bd0e97464af8f3/kept/out/`.

Ниже — результаты **предыдущей принятой итерации**, не повторная приёмка sprint-изменений.

## Цель и база

Развивать AOT-порт в сторону нативного PC runtime без изменения оригинальных данных и сохранений.
Рабочая ветка `native-first-engine`, база свежего GitHub main при начале работы:
`0f24fe247908f85e4a16e4069b5f35c900f747fa`. Коммитов и push этой итерации нет.

## Что реализовано

- **Оригинальная System → PC settings.** Седьмая строка и дочерняя страница используют штатные selector, widget traversal и text widgets. Это не overlay. Resolution, fullscreen, present FPS, cursor, scale/restart, apply/keep и back/cancel связаны с существующим backend. Старый F1 оставлен для отладки, launcher перестал открывать его автоматически.
- **Единый settings consumer.** Host-thread обслуживает одноразовые команды EE; исходная транзакция отвечает за preview, keep, INI, timeout/focus rollback. Quickload сначала отменяет preview и инвалидирует старые запросы. Исходные шесть игровых настроек остаются на прежнем пути.
- **Независимый SDL/WGPU presenter.** Source frame, поля/deinterlace, DAR и pointer token имеют явного владельца. Повторный present не продвигает EE/SPU, source history и ACK. Ошибки native present отделены от cap/supersession. Capture, external GS и one-thread сохраняют прежний контракт.
- **AssetId → upload/CLUT → renderer.** Generated manifest сохраняет FP ancestry; проверенные TIM2 сравниваются с фактическими битами загрузки и историческим CLUT. Реальный HD planner принимает `asset-<digest>.dds`. Приоритет RU → fixes → HD, внутри слоя точный GS-key выше source-key. Неоднозначность, неизвестные записи, feedback и испорченная выбранная DDS возвращают GS fallback.
- **Native file publication.** Реальный `ioman #6 read` публикует обычную mirrored RAM одним/двумя memcpy вместо побайтового dispatch. Watch, MMIO, scratchpad и пересечение окна остаются на старом пути; staging, лимит 2 MiB, fd/state/error contracts сохранены.
- **Сборочная интеграция.** Новый header включён в build/export inventory. UI stage аутентифицирует исходный selector через точные inverse/replay существующих desktop/battle transforms, не удаляя их. Кэш AOT научен читать исторические headers из Git subtree по `root_prefix`, без замены исторических байтов текущими.

## Реальные частоты после исправления GPU batch lifetime

Один QA state, те же 501 EE frames и controller timeline, native Windows/WGPU, FHD window, internal 4×.
Средняя частота — завершённые native present calls; median/p95 — последние 240 интервалов.
Это **не scanout измерение и не новые фазы анимации**.

| Лимит | Native presents/s | EE refresh/s | Median, ms | p95, ms |
|---:|---:|---:|---:|---:|
| 60 | 60.14 | 60.09 | 16.662 | 17.159 |
| 120 | 120.00 | 60.08 | 8.302 | 9.465 |
| 165 | 164.91 | 60.14 | 6.196 | 7.280 |
| 200 | 199.94 | 59.98 | 5.079 | 6.241 |
| 240 | 239.83 | 59.87 | 4.138 | 5.344 |

Все семь финальных captures (включая три отдельных прогона 200 Hz) побайтно совпали:
`be1673f484f06e9decd2fe6dd45fe4d7c0e6393e2a89e66fd0e8af6b19a45247` (PNG).
Во всех прогонах `failed=0`. EE остался около 60 Hz. Повторы последнего изображения не являются интерполяцией.
Receipt: `/home/xipong/agent-work-main/logs/agent-runs/at1-fixed-hz-matrix-6fca0cfba0b7413a959b77428ec50eb2/kept/out/matrix.json`.

### Найденные и устранённые реальные дефекты

1. Новый page producer первоначально передавал ASCII, для которого original font lookup возвращал −1. Исправлено lowering в 95 проверенных fullwidth/CP932 pairs bank-0, размер 14 px, предел 30 glyphs, neutral RGB128. Настоящий classify/lookup/bitmap-copy покрыт 10 312 операциями; новый экран проверен визуально.
2. Первый high-refresh sweep выявил повреждение исходных UI-текстур при 200 Hz. Timer redraw вызывал submit, который освобождал arena/CLUT/decode storage при ещё не emitted GS batch. Перед timer-submit теперь выполняется `flush_all()`; source/deinterlace history при этом не двигается. Есть RED/GREEN ownership check и семь одинаковых финальных игровых кадров.
3. Windows libc++ не поддерживал `atomic<shared_ptr>` specialization. Использованы стандартные shared_ptr atomic load/store без смены toolchain.

## Проверки и их границы

- Полная Windows-сборка со всеми 11 AOT stages: `built`. Финальный runtime SHA-256: `2ff5159747b9e99ef0a14542ae8b9a143239b82f29aca7a7df6b5a0437f6561b`.
- Последний build переиспользовал 178 source-bound AOT units, rebuilt 0; runtime пересобран. Это проверенный cache reuse, не подмена сборки старым EXE.
- Общий build/export/composition/host-bridge прогон: **243 passed, 2 historical skips**. Дополнительный subtree-header regression: **1 passed**.
- GPU ownership: **42 checks Linux + 42 native Windows**, полный gpu.cpp Windows syntax; старый async ACK suite: **4 passed, 3 subtests**. SDL private-desktop consumer: **61 checks**.
- Native System page: fresh portable AOT **2 passed, 0 skipped**, исторический AOT **2 passed**, строгие ASan/UBSan passed. Оригинальный six-row differential: 1 468 949 состояний, сохранены charge/preemption/refusal boundaries.
- Resource provenance: **469 C++ checks**, реальный read-only PAK audit; manifest **10 passed**; overrides **11 passed**. В живой игре распознаны A6_FONT и AT_FONT: доказательство `unique_package_content`, не EE pointer lineage и не глобальная уникальность во всей игре.
- Audio/file: **512 C++ checks**, обычный и строгий ASan/UBSan; старый filesystem suite **18 passed**. Audio CPU/UBSan выполнены GCC: **5 passed**, отдельные Windows/device случаи пропущены; battle regression Clang: **2 passed, 1 historical skip**.
- Launcher: **36 passed, 1 optional real-ISO skip**; environment override и public/synthetic child contracts сохранены.
- Первый полный portable проход дал **788 passed, 14 skipped** среди завершённых модулей, но не был GREEN: отсутствовали Clang sanitizer libraries, были stale historical/raw fixtures и 600s suite timeout. Ошибки разобраны и закрывались соответствующими отдельными прогонами выше; количества не складываются и не выдаются за повторный полный GREEN.

## Проверка готовой PLAYER-папки

Публичный `ArTonelicoLauncher.exe`, отдельный private non-input desktop и новые QA user-data:

| Сценарий | EE frames | Exit | Native present failures | Наблюдение |
|---|---:|---:|---:|---|
| RU-normal | 1200 | 0 | 0 | На экране читается «Карта памяти (PS2) не отформатирована.»; 35 native glyphs, bundled fonts/RU и game-data |
| JP-HD-route | 5600 | 0 | 0 | 9 DDS loads, 39 658 replacement draws, bad_dds=0; конечный кадр тёмного перехода, не доказательство боя/полного маршрута |
| PC return/reopen | 1201 после QA state | 0 | 0 | Begin → FPS edits → live 120 preview → focus rollback 60 → cancel → повторный begin; страница читаема, Cursor: Auto |

Общее время с запуском/инициализацией: RU-normal — 67.96 с (вне измеренного окна present-интервалов 48.11 с), JP-HD-route — 134.23 с (вне измеренного окна present-интервалов 33.19 с). Это включает launcher/private-desktop overhead и загрузку, не является чистым GPU startup. Этот остаток не устранён; общего ускорения игры по нему не заявляется.

Внешний ISO не использовался. Папка содержит собственную копию game-data; исходный PAK не изменялся.
Keep/save проверен production backend fixtures; private desktop закономерно вызывает focus rollback,
поэтому его результат не выдается за физическое подтверждение Keep на видимом пользовательском окне.

Receipts:
- `logs/agent-runs/at1-public-verified-9a4ff44a558f466d94c76958eabc2203/kept/out/public-player.json`
- `logs/agent-runs/at1-pc-final-return-3d3702dd493a435e97e05b49a871ff6c/kept/out/scene.json`

## Что остаётся compatibility / не реализовано

- Прямой native 2D/3D scene renderer не установлен: реальный source-ID consumer пока встроен в существующий WGPU GS renderer.
- GS, VU, IOP, SPU2, IPU и AOT-события остаются там, где ещё нет доказанной замены. Активный ADX/SPU/FMВ playback не подменялся; audible fidelity/AV-sync campaign не выполнялся.
- Новые PC-подписи пока **латинские**, в том числе в RU session. Кириллица «Настройки ПК» потребует собственного проверенного translated-font lifetime; её отсутствие не скрывается переименованием overlay.
- Internal scale по-прежнему применяется при следующем cold start. Высокий presentation cap не повышает частоту симуляции и не добавляет animation poses.
- Реальный private desktop подтверждает apply/rollback/cancel/reopen; focus-loss правильно отменяет preview. Keep/INI persistence также покрыт production Session/host tests, но физический пользовательский ввод на видимом desktop здесь не выполнялся.

## Локальная сборка для запуска

`/home/xipong/agent-work-main/builds/ArTonelicoNative/releases/native-first-engine/PLAYER`

Запуск — `ArTonelicoLauncher.exe`. В папке есть собственные game-data, runtime DLLs, fonts и RU packages.
Это local native-only development player, не dual-renderer export старого `package_port`.
Внешний PCSX2 GS и пользовательский HD pack не включены. Новая собственная папка user-data не заменяет старые saves.
`native-player-manifest.json` содержит фактические hashes; producer receipts находятся в diagnostics.

Исходники: `/home/xipong/agent-work-main/projects/ArTonelico-NativeRemaster`.
Оригинальные игровые данные, ISO, пользовательские конфиги/saves и HD pack не изменялись.
