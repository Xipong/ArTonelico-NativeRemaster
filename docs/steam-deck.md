# Steam Deck: необязательная установка через Proton

**Профиль подготовлен, но запуск этой сборки на Steam Deck/Proton не проверяли.** Это не Deck Verified и не обещание 30/60 FPS.

Этот раздел относится к **Windows PLAYER под Proton**, а не к нативному исполняемому файлу SteamOS. Сборка использует свой WGPU-рендерер и читает DDS сама. Для HD-пака не нужны PCSX2, отдельный GS или настройка DXVK.

## 1. Подготовьте папку

Перейдите в Desktop Mode. Откройте `PLAYER.zip` в Ark (из Dolphin) и распакуйте весь архив в новую папку, например `/home/deck/Games/ArTonelico`. В этой папке должны находиться `ArTonelico.exe`, поставляемые DLL, `assets/`, `config/` и `game-data/`. Можно скопировать уже распакованную папку с Windows. Для игрового ярлыка Steam укажите `ArTonelico.exe` в выбранной папке. У пользователя должны быть права записи в `user-data/`.

Если готового `game-data` нет, [импортируйте](component-data-format.md) собственный ISO или `disc.at1pak` в папку `game-data` с `boot.elf`, `disc.at1layout` и папками компонентов. Для каталога рядом с EXE указывать путь в UTF-8 INI необязательно:

```ini
[launcher]
; game-data рядом с EXE находится автоматически
textures=
renderer=native
profile=steam-deck
user_data=user-data
```

Сохраните всю структуру `game-data`. `ArTonelico.exe` открывает индекс и отдельные файлы компонентов.

Только `SLPS_256.04` с ELF SHA256
`2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`
проходит проверку. Prototype с тем же serial, американский образ, зашифрованный PS2 Classic container и другие/изменённые ELF не поддерживаются. ELF извлекается при импорте; вручную подменять его не нужно.

### HD-текстуры

В PLAYER с комплектом `HD-Art/` текстуры подключаются по относительному пути из INI. Чтобы временно отключить комплект, добавьте `--no-hd` в параметры запуска Steam.

По своему выбору перенесите **свой исходный** пак в `textures/SLUS-21445/replacements` и задайте:

```ini
renderer=native
textures=textures/SLUS-21445
```

Можно также указать непосредственно `.../replacements`. Сохраняйте исходный региональный каталог; не переименовывайте его в `SLPS-25604`. Этот внешний пак указывается отдельно и хранится в выбранной вами папке. Отсутствие полной проверки совпадений на японском диске не означает повреждение пакета. Если места мало, оставьте `textures=` пустым. Уже существующий Windows-путь `C:\...` с другого ПК на Deck не станет доступным автоматически: используйте относительные пути. В INI нет shell-раскрытия `~`, `$HOME` и переменных окружения.

### Необязательный native text V2

Японский режим остаётся стандартным: оставьте `text_package=` пустым, без остальных текстовых ключей. Игра очищает унаследованные `PS2_AT1_TEXT_*`; наличие шрифтов/пакета на диске ничего не включает.

Для **явного** подключения своего source-bound пакета задайте в `[launcher]`:

```ini
text_package=text/your-source-bound.at1ru
text_source=source
text_mode=present
text_font_profile=mplus-rounded-medium
text_proportional=1
```

В `source/` должны быть **реальные извлечённые `SLPS_256.04` и `RPK.BIN`** поддерживаемого ISO; игра не извлекает их и не распространяет вместе с игрой. `text_mode` обязателен: `present` запрашивает подстановки, `observe` только наблюдает. Alternative profile: `pt-serif-caption`. Оба TTF берутся из bundled `assets/fonts/`; пути пакета/source преобразуются в абсолютные Windows/Proton-пути. `text_proportional=1` (true) — default при включённом пакете; `0` — явное отключение. Эти ключи также доступны как `--text-package`, `--text-source`, `--text-mode`, `--text-font-profile`, `--text-proportional`. [Точный environment-контракт](../README-launcher.md#необязательный-native-text-v2).

Это публичная настройка bootstrap, **не готовый полный русский перевод и не включение тестового диалога**. Нужен финальный runtime с V2; launcher dry-run проверяет наличие файлов и настройки, но содержимое/привязку ELF/RPK/пакета и реальную отрисовку проверяет runtime. Шрифты GDI/пропорциональные метрики на Proton и Deck ещё не приняты.

## 2. Добавьте игру в Steam

В Desktop Mode откройте Steam:

1. **Games → Add a Non-Steam Game to My Library… → Browse**.
2. Если EXE не виден, выберите фильтр **All Files** и укажите `ArTonelico.exe`.
3. **Add Selected Programs**. Это ярлык, не Steam-релиз с обновлениями/облачными сохранениями.
4. В свойствах ярлыка проверьте **Target** и **Start In**, особенно если путь содержит пробелы. Например:
   - Target: `"/home/deck/Games/ArTonelico/ArTonelico.exe"`
   - Start In: `"/home/deck/Games/ArTonelico"`
5. **Properties → Compatibility → Force the use of a specific Steam Play compatibility tool**. Выберите доступную официальную стабильную версию Proton из Steam. Универсально «правильной» или проверенной этой сборкой версии пока нет. Если стабильная версия не запускается, можно отдельно попробовать официальный Proton Experimental и зафиксировать точную версию/результат. Это ручной выбор только для этого ярлыка, не изменение глобальной совместимости.
6. При стандартном `profile=auto` параметры запуска не нужны: если Steam передал `SteamDeck=1`, игра выбирает 1280×800 и полноэкранный режим. Сохранённый выбор игрока имеет приоритет. Если среда не передала признак Deck и нужен явный профиль, укажи в **Launch Options**:

   ```text
   --profile steam-deck
   ```

   Это аргументы EXE; `%command%` и переменные PS2 не требуются. Если сами переопределяете переменные Proton, синтаксис другой: `NAME=value %command% --profile steam-deck`; не смешивайте его с обычным списком аргументов.
7. Вернитесь в Gaming Mode и найдите ярлык среди **Non-Steam**.

Названия пунктов могут отличаться с языком/версией клиента. Инструкция по non-Steam ярлыкам и объяснение совместимости — Valve [1–3]. Игра не устанавливает Proton, Winetricks, .NET, Python, MSVC SDK или отдельный эмулятор; не нужно вручную класть чужие `d3d11.dll`/`dxgi.dll` рядом с игрой.

## 3. Разрешение и геймпад

`--profile steam-deck` явно задаёт:

```text
PS2_WINDOW_WIDTH=1280
PS2_WINDOW_HEIGHT=800
PS2_RENDER_PERCENT=100
PS2_FULLSCREEN=1
PS2_EE_LIVE=0
PS2_VU_LIVE=0
```

1280×800 — запрошенный размер окна, не переключение режима панели. Полноэкранный режим использует текущее разрешение дисплея. Рендер на 100% ориентируется на область игры без полос. Формат кадра и масштаб выбираются отдельно в самой игре; ни один профиль не гарантирует конкретную частоту кадров.

В настройках управления **этого ярлыка** включите Steam Input и выберите обычный шаблон **Gamepad / Геймпад**, не клавиатуру+мышь. Нативный runtime уже использует SDL2 GameController. Глобальные раскладки/настройки остальных игр менять не нужно. Сначала проверьте D-pad, подтверждение/отмену, Start, плечи и стики в меню и игре; конкретное совпадение glyphs/PS2-кнопок на Deck ещё не принято. Steam Input является транспортом геймпада, а не готовой проверкой всех игровых действий. Рекомендации Valve по контроллерам — [4].

Настройки открываются через **Options → PC Settings** на титульном экране или **System → PC Settings** в игре. Размер окна задаёт **Resolution**. **Game & display settings** содержит **Render** и **Language**. Для **Render** выберите **Preview**, затем **Keep**. Язык по-прежнему меняется только после **Save for restart** и нового запуска игры.

## 4. Сохранения и диагностика

- `user-data/card.ps2` — карта памяти. Скопируйте её для резервного сохранения **после полного выхода**; не удаляйте вместе с кэшем. Карта освобождается при завершении игры.
- `user-data/cache/gs`, `user-data/logs`, `user-data/tmp` — прикладные кэш/логи/временные файлы. Существующие логи автоматически не чистятся. Для двух копий или независимых прохождений задавайте разные `--user-data`.
- Steam/Proton отдельно управляют prefix/драйверными кэшами вне этой папки. Добавление non-Steam ярлыка не настраивает Steam Cloud; переносите карту памяти самостоятельно.
- Для безопасной подготовки временно замените Launch Options на `--profile steam-deck --validate` или `--profile steam-deck --dry-run`: **игра и окна не создаются**. JSON идёт в stdout, который Steam UI обычно не показывает; для чтения используйте терминал/захват stdout вашего уже настроенного Proton-окружения либо исходную Windows-проверку. Не принимайте исчезновение ярлыка после проверки за ошибку: режим штатно завершает процесс.
- Для отдельной ограниченной диагностики portable-v3 поддерживает явные `--frames N`, повторяемые `--press frame:button[+button][:frames]`, `--snapshot PATH` и `--silent` (только с `--frames`). [Точный контракт и примеры](../README-launcher.md#явная-необязательная-диагностика). Snapshot — новый `.ppm` для native или `.bmp` для PCSX2 внутри user-data с уже существующим родителем; путь Windows/Proton, как и ISO, не произвольный недоступный Linux-путь. Это не постоянные Launch Options; no-limit и скрытое наследование dummy-backend не включены. Наличие CLI не доказывает работу GS snapshot или pacing под Proton.
- `user-data may not traverse symlinks/junctions` — проверьте компоненты пути ниже корня диска/UNC share. В v3 законные Wine/Proton mapping корней (`C:`, `Z:`) больше не считаются запрещённым вложенным junction; защиту остальных компонентов не отключали.
- `source-mismatch` — неверная версия ELF: используйте поддерживаемый собственный ISO, не выключайте guard. Ошибка payload — проверьте portable-структуру. `path overflow` — сократите путь к папке (лимит 240 UTF-16), не обрезайте названия.
- Если игра вообще не создаётся/графика не инициализируется, сохраните `user-data/logs/launcher-*.log`, если он появился, и версию Proton. Для отдельной короткой диагностики допустим официальный `PROTON_LOG=1` с заданным Linux `PROTON_LOG_DIR` внутри выбранной папки логов [2]. Заранее создайте папку в Desktop Mode, укажите абсолютный Linux-путь, после пробы уберите этот override. Не включайте постоянные debug/no-limit/dummy-audio флаги. Не обещайте, что смена Proton исправит конкретную проблему без повторной проверки.

**На физическом Deck ещё нужно проверить:** запуск, картинку и звук, Steam Input, сохранение и загрузку, возобновление после сна и частоту кадров в игре. Проверки Windows или Linux на другом компьютере этого не заменяют.

## Официальные бесплатные источники

Проверены при подготовке инструкции; выбор «самой новой» версии намеренно не зафиксирован без аппаратной приёмки.

1. Valve Support: [Add Non-Steam Games to a Library](https://help.steampowered.com/en/faqs/view/4B8B-9697-2338-40EC) — non-Steam ярлык. Сайт может требовать JavaScript для тела статьи.
2. Valve: [Proton README](https://github.com/ValveSoftware/Proton#readme), разделы Introduction / Runtime Config Options — Proton из Steam, DXVK vs `PROTON_USE_WINED3D`, синтаксис per-game Launch Options и `PROTON_LOG_DIR`.
3. Valve Steamworks: [Steam Hardware and Proton](https://partner.steamgames.com/doc/steamhardware/proton) и [Compatibility Review](https://partner.steamgames.com/doc/steamhardware/compat) — Windows-совместимость не гарантирована; Verified требует отдельной проверки.
4. Valve Steamworks: [Getting your game ready](https://partner.steamgames.com/doc/steamhardware/recommendations), раздел Input — полноценное управление геймпадом и подходящая конфигурация, не подтверждение совместимости этой сборки.
