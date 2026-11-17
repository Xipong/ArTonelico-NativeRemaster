# Steam Deck: необязательная установка через Proton

**Профиль подготовлен, но запуск этой сборки на Steam Deck/Proton не проверяли.** Это не Deck Verified и не обещание 30/60 FPS.

Используется Windows x64 portable-сборка; Proton — внешний слой совместимости. В desktop-ветке стандартный renderer — собственный WGPU/Vulkan. Для внешнего HD-пака явно задайте `renderer=pcsx2`: этот путь использует PCSX2 GS/D3D11 и DXVK из Proton. Valve рекомендует Proton из Steam, а не самостоятельную сборку. `PROTON_USE_WINED3D=1` выбирает OpenGL/wined3d вместо DXVK и для базового профиля не нужен. Ни один из этих графических путей на аппаратном Deck здесь не проверен. [Источники: Valve Proton README и Steamworks Proton, ниже.]

## 1. Подготовьте папку

В Desktop Mode скопируйте на Deck **готовую portable-папку** со всей структурой из [README-launcher.md](../README-launcher.md), например `/home/deck/Games/ArTonelico`. Не копируйте только EXE: нужны runtime DLL, `gs/pcsx2gs.dll`, вся `gs/resources/`, INI и **`assets/fonts/`** с профилями/лицензиями финального экспорта. Не переименовывайте её в `fonts/`: метаданные используют пути от корня проекта. Текущий согласованный GS payload — `private/gs-windows/fixer-c5a71482-portable`, не старая gif-reset-сборка. В папке должна быть возможность создать `user-data`.

Если готового `game-data` нет, [импортируйте](component-data-format.md) собственный ISO или `disc.at1pak` в папку `game-data` с `boot.elf`, `disc.at1layout` и папками компонентов. Для каталога рядом с EXE указывать путь в UTF-8 INI необязательно:

```ini
[launcher]
game_data=game-data
textures=
renderer=native
profile=desktop-fhd
user_data=user-data
```

Лаунчер не открывает образы и PAK. Сохрани структуру `game-data` целиком; одного `disc.at1layout` или `boot.elf` недостаточно.

Только `SLPS_256.04` с ELF SHA256
`2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`
проходит проверку. Prototype с тем же serial, американский образ, зашифрованный PS2 Classic container и другие/изменённые ELF не поддерживаются. ELF извлекается при импорте; вручную подменять его не нужно.

### Необязательные HD-текстуры

По своему выбору перенесите **свой исходный** пак в `textures/SLUS-21445/replacements` и задайте:

```ini
renderer=pcsx2
textures=textures/SLUS-21445
```

Можно также указать непосредственно `.../replacements`. Сохраняйте исходный региональный каталог; не переименовывайте его в `SLPS-25604`. Пак не включён в portable-поставку и не копируется лаунчером. Отсутствие полной проверки совпадений на японском диске не означает повреждение пакета. Если места мало, оставьте `textures=` пустым. Уже существующий Windows-путь `C:\...` с другого ПК на Deck не станет доступным автоматически: используйте относительные пути. В INI нет shell-раскрытия `~`, `$HOME` и переменных окружения.

### Необязательный native text V2

Японский режим остаётся стандартным: оставьте `text_package=` пустым, без остальных текстовых ключей. Лаунчер очищает унаследованные `PS2_AT1_TEXT_*`; наличие шрифтов/пакета на диске ничего не включает.

Для **явного** подключения своего source-bound пакета задайте в `[launcher]`:

```ini
text_package=text/your-source-bound.at1ru
text_source=source
text_mode=present
text_font_profile=mplus-rounded-medium
text_proportional=1
```

В `source/` должны быть **реальные извлечённые `SLPS_256.04` и `RPK.BIN`** поддерживаемого ISO; лаунчер не извлекает их и не распространяет вместе с игрой. `text_mode` обязателен: `present` запрашивает подстановки, `observe` только наблюдает. Alternative profile: `pt-serif-caption`. Оба TTF берутся из bundled `assets/fonts/`; пути пакета/source преобразуются в абсолютные Windows/Proton-пути. `text_proportional=1` (true) — default при включённом пакете; `0` — явное отключение. Эти ключи также доступны как `--text-package`, `--text-source`, `--text-mode`, `--text-font-profile`, `--text-proportional`. [Точный environment-контракт](../README-launcher.md#необязательный-native-text-v2).

Это публичная настройка bootstrap, **не готовый полный русский перевод и не включение тестового диалога**. Нужен финальный runtime с V2; launcher dry-run проверяет наличие файлов и настройки, но содержимое/привязку ELF/RPK/пакета и реальную отрисовку проверяет runtime. Шрифты GDI/пропорциональные метрики на Proton и Deck ещё не приняты.

## 2. Добавьте Windows-лаунчер в Steam

В Desktop Mode откройте Steam:

1. **Games → Add a Non-Steam Game to My Library… → Browse**.
2. Если EXE не виден, выберите фильтр **All Files** и укажите `ArTonelicoLauncher.exe`, **не** внутренний `ArTonelico.exe`.
3. **Add Selected Programs**. Это ярлык, не Steam-релиз с обновлениями/облачными сохранениями.
4. В свойствах ярлыка проверьте **Target** и **Start In**, особенно если путь содержит пробелы. Например:
   - Target: `"/home/deck/Games/ArTonelico/ArTonelicoLauncher.exe"`
   - Start In: `"/home/deck/Games/ArTonelico"`
5. **Properties → Compatibility → Force the use of a specific Steam Play compatibility tool**. Выберите доступную официальную стабильную версию Proton из Steam. Универсально «правильной» или проверенной этой сборкой версии пока нет. Если стабильная версия не запускается, можно отдельно попробовать официальный Proton Experimental и зафиксировать точную версию/результат. Это ручной выбор только для этого ярлыка, не изменение глобальной совместимости.
6. В **Launch Options** укажите ровно:

   ```text
   --profile steam-deck
   ```

   Это аргументы EXE; `%command%` и переменные PS2 не требуются. Если сами переопределяете переменные Proton, синтаксис другой: `NAME=value %command% --profile steam-deck`; не смешивайте его с обычным списком аргументов.
7. Вернитесь в Gaming Mode и найдите ярлык среди **Non-Steam**.

Названия пунктов могут отличаться с языком/версией клиента. Инструкция по non-Steam ярлыкам и объяснение совместимости — Valve [1–3]. Лаунчер не устанавливает Proton, Winetricks, .NET, Python, MSVC SDK или отдельный эмулятор; не нужно вручную класть чужие `d3d11.dll`/`dxgi.dll` рядом с игрой.

## 3. Разрешение и геймпад

`--profile steam-deck` явно задаёт:

```text
PS2_WINDOW_WIDTH=1280
PS2_WINDOW_HEIGHT=800
PS2_SCALE=2
PS2_FULLSCREEN=1
PS2_EE_LIVE=0
PS2_VU_LIVE=0
```

Это 1280×800 для клиентского окна и внутренний рендер 2×, **не принудительное переключение физического дисплея**. Borderless использует текущий режим дисплея. На внешнем мониторе размер может отличаться. Нативное соотношение игры **4:3**, с боковыми полосами на 16:10 экране Deck; widescreen-патч не включён. Профиль — стартовые настройки, не доказательство производительности.

В настройках управления **этого ярлыка** включите Steam Input и выберите обычный шаблон **Gamepad / Геймпад**, не клавиатуру+мышь. Нативный runtime уже использует SDL2 GameController. Глобальные раскладки/настройки остальных игр менять не нужно. Сначала проверьте D-pad, подтверждение/отмену, Start, плечи и стики в меню и игре; конкретное совпадение glyphs/PS2-кнопок на Deck ещё не принято. Steam Input является транспортом геймпада, а не готовой проверкой всех игровых действий. Рекомендации Valve по контроллерам — [4].

Лаунчер не показывает меню перед каждым запуском, когда ISO корректно задан. Диалог ошибки/выбора файла не гарантированно удобен с одним геймпадом: настройку ISO делайте в Desktop Mode. Без явного text V2 пакета сохраняется японская игра; наличие кириллических шрифтов не означает готовую локализацию.

## 4. Сохранения и диагностика

- `user-data/card.ps2` — карта памяти. Скопируйте её для резервного сохранения **после полного выхода**; не удаляйте вместе с кэшем. Лаунчер возвращает exit code игры и ждёт её завершения, а не запускает оторванный процесс.
- `user-data/cache/gs`, `user-data/logs`, `user-data/tmp` — прикладные кэш/логи/временные файлы. Существующие логи автоматически не чистятся. Для двух копий или независимых прохождений задавайте разные `--user-data`.
- Steam/Proton отдельно управляют prefix/драйверными кэшами вне этой папки. Добавление non-Steam ярлыка не настраивает Steam Cloud; переносите карту памяти самостоятельно.
- Для безопасной подготовки временно замените Launch Options на `--profile steam-deck --validate` или `--profile steam-deck --dry-run`: **игра и окна не создаются**. JSON идёт в stdout, который Steam UI обычно не показывает; для чтения используйте терминал/захват stdout вашего уже настроенного Proton-окружения либо исходную Windows-проверку. Не принимайте исчезновение ярлыка после проверки за ошибку: режим штатно завершает процесс.
- Для отдельной ограниченной диагностики portable-v3 поддерживает явные `--frames N`, повторяемые `--press frame:button[+button][:frames]`, `--snapshot PATH` и `--silent` (только с `--frames`). [Точный контракт и примеры](../README-launcher.md#явная-необязательная-диагностика). Snapshot — новый `.ppm` для native или `.bmp` для PCSX2 внутри user-data с уже существующим родителем; путь Windows/Proton, как и ISO, не произвольный недоступный Linux-путь. Это не постоянные Launch Options; no-limit и скрытое наследование dummy-backend не включены. Наличие CLI не доказывает работу GS snapshot или pacing под Proton.
- `user-data may not traverse symlinks/junctions` — проверьте компоненты пути ниже корня диска/UNC share. В v3 законные Wine/Proton mapping корней (`C:`, `Z:`) больше не считаются запрещённым вложенным junction; защиту остальных компонентов не отключали.
- `source-mismatch` — неверная версия ELF: используйте поддерживаемый собственный ISO, не выключайте guard. Ошибка payload — проверьте portable-структуру. `path overflow` — сократите путь к папке (лимит 240 UTF-16), не обрезайте названия.
- Если игра вообще не создаётся/графика не инициализируется, сохраните `user-data/logs/launcher-*.log`, если он появился, и версию Proton. Для отдельной короткой диагностики допустим официальный `PROTON_LOG=1` с заданным Linux `PROTON_LOG_DIR` внутри выбранной папки логов [2]. Заранее создайте папку в Desktop Mode, укажите абсолютный Linux-путь, после пробы уберите этот override. Не включайте постоянные debug/no-limit/dummy-audio флаги. Не обещайте, что смена Proton исправит конкретную проблему без повторной проверки.

**Остаётся приёмка на реальном Deck/его Proton:** ISO guard в конкретном prefix (локальный Wine 9.0 guard уже проверен, но не заменяет Deck), загрузка всех DLL, D3D11→DXVK/картинка, звук/ролики, совпадения HD-пака, Steam Input, сохранение/загрузка карты, выход/возврат из сна, длительная игра и измерение FPS/температур. Ни одна из этих позиций здесь не помечена пройденной.

## Официальные бесплатные источники

Проверены при подготовке инструкции; выбор «самой новой» версии намеренно не зафиксирован без аппаратной приёмки.

1. Valve Support: [Add Non-Steam Games to a Library](https://help.steampowered.com/en/faqs/view/4B8B-9697-2338-40EC) — non-Steam ярлык. Сайт может требовать JavaScript для тела статьи.
2. Valve: [Proton README](https://github.com/ValveSoftware/Proton#readme), разделы Introduction / Runtime Config Options — Proton из Steam, DXVK vs `PROTON_USE_WINED3D`, синтаксис per-game Launch Options и `PROTON_LOG_DIR`.
3. Valve Steamworks: [Steam Hardware and Proton](https://partner.steamgames.com/doc/steamhardware/proton) и [Compatibility Review](https://partner.steamgames.com/doc/steamhardware/compat) — Windows-совместимость не гарантирована; Verified требует отдельной проверки.
4. Valve Steamworks: [Getting your game ready](https://partner.steamgames.com/doc/steamhardware/recommendations), раздел Input — полноценное управление геймпадом и подходящая конфигурация, не подтверждение совместимости этой сборки.
