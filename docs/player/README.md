# Ar tonelico: руководство игрока

Распакуйте PLAYER целиком. Подготовьте полный [game-data](../content/resources/component-data-format.md) из японского диска SLPS-25604 и запустите **ArTonelico.exe**. Настройки открываются через **Options → PC Settings** на титуле и **System → PC Settings** в игре.

## Состав установки

| Путь | Назначение |
|---|---|
| ArTonelico.exe и комплектные DLL | Windows x64 PLAYER, SDL2 и библиотеки runtime |
| config/launcher-defaults.ini | Настройки комплекта |
| game-data/ | boot.elf, disc.at1layout, файлы игры, звук, ролики и системные компоненты |
| assets/fonts/, licenses/ | Шрифты и лицензии. Курсоры встроены в EXE |
| localization/ | Строки PC Settings и языковые пакеты |
| user-data/ | Настройки, сохранения и журналы |
| music-pack/ | Дополнительный саундтрек |

При обновлении распакуйте всю новую сборку. Относительные пути в CLI и INI отсчитываются от папки EXE.

## Управление

| Действие | Ввод |
|---|---|
| Движение | WASD, стрелки или ЛКМ по земле. При столкновении герой останавливается. ПКМ или ручное движение отменяют маршрут |
| Прыжок и карта | Ctrl или Backspace. Карту переключает M (Ь на русской раскладке) |
| Разговор, осмотр, подтверждение | Enter, Пробел, E или средняя кнопка мыши |
| Меню и возврат | Tab или T открывает меню. Esc возвращает назад или завершает редактирование в PC Settings |
| Выход на рабочий стол | Откройте **Система → Выйти на рабочий стол** и подтвердите ещё раз. Esc отменяет выход. Игра не создаёт новое сохранение автоматически. |
| Бой | ЛКМ выбирает команду и цель, колёсико меняет команду, ПКМ возвращает с выбора цели |

В **PC Settings → Controls** выберите действие, отпустите кнопку подтверждения и нажмите новое назначение. Esc отменяет назначение. Изменения сохраняются сразу. **Save bindings** повторяет запись после ошибки.

## Настройки изображения

Нужны Vulkan 1.3 и поддерживаемый драйвер. PLAYER сообщает, какой обязательной возможности не хватает. Vulkan 1.4 и swapchain maintenance включают дополнительные возможности при наличии.

| Настройка | Значения |
|---|---|
| profile | auto, desktop-fhd (1920×1080), desktop-qhd (2560×1440), desktop-4k (3840×2160), steam-deck (1280×800 borderless), custom (width и height) |
| render_percent | 50, 75, 100, 125, 150 или 200%. По умолчанию 100%. QHD 16:9 при 125% даёт 3200×1800 |
| fps_limit | Частота вывода, по умолчанию 60. 0 снимает лимит вывода. Симуляция сохраняет свой темп |
| widescreen | По умолчанию камера следует области вывода. 0 закрепляет 4:3. Узкие окна и исходные ролики вписываются в область |

```powershell
.\ArTonelico.exe --profile desktop-qhd --render-percent 100
.\ArTonelico.exe --profile custom --width 1600 --height 900 --fullscreen 0
```

Диагностический **--no-limit** может ускорить симуляцию и звук. **Keep** подтверждает предпросмотр, таймер возвращает предыдущую конфигурацию. **Save for restart** применяет отмеченные параметры после перезапуска.

## Язык и подписи

По умолчанию включён японский. **--language ru-opening** выбирает частичный русский перевод, если пакеты установлены. opening.at1text содержит реплики, menu.at1labels — нативные подписи меню, battle.at1text — боевые подписи.

Для режима `ru-opening` можно указать свои файлы. Боевые подписи требуют установленного нативного каталога.

| Вид | Флаги |
|---|---|
| Реплики | --text-edits FILE, значение off возвращает базовый пакет |
| Меню | --native-labels-package FILE |
| Бой | --battle-text FILE, значение off оставляет исходные подписи. --native-battle-names 0\|1 и --native-battle-commands 0\|1 управляют группами подписей |

Для замены подписей полевого меню, имён на карточках и значений System положите [native-labels.at1text](../ui/typography/native-ui-text-consumer.md#editing-field-labels-party-card-names-and-stock-system-values) рядом с user-data/player-settings.ini и перезапустите игру. [Авторинг реплик](../../localization/EDITABLE_DIALOGUE.md) · [Боевые подписи](../localization/native-battle-captions.md)

## Выбор пакетов в игре

Откройте **PC Settings → Content packs** (страница доступна, когда выбором не владеет активный манифест ресурсов). **Choose textures** принимает корень DDS-пака или replacements. **Choose soundtrack** принимает манифест. **Use original textures** и **Use original soundtrack** возвращают оригиналы. Выберите **Save for restart** и перезапустите игру.

## HD-арты

Для своего DDS-пака задайте **--textures PATH** или textures в [манифесте ресурсов](native-resource-selection.md). Сторонние паки могут использовать поддержанный формат ключей и каталог `SLUS-21445/replacements`; совпадение имён отдельных текстур не гарантирует совместимость всего пака. Q38-Wall-Textures требует три исходных имени DDS и manifest.json. Проверяется формат и размер DDS. Загрузка паков идёт в фоне, до готовности DDS отображается исходный арт.

Для одного запуска с исходным артом используйте **--no-hd**. Этот флаг требует запуска без манифеста и исключает **--textures**. В манифесте выберите **textures original**. Русские bitmap-подписи устанавливаются отдельно.

## Звук и музыкальный пак

В **PC Settings → Audio settings** выберите устройство, фоновый звук и доступный саундтрек. Размер буфера (`--audio-buffer`) и режим (`--audio-mode`) задаются через CLI или конфиг, не через меню. **--list-audio-devices** выводит имена. `adaptive` выравнивает host audio; `direct` отключает time-stretch и служебные тоны. При потере устройства симуляция идёт с исходным темпом, звук возвращается после подключения устройства.

Установите music-pack/manifest.txt и его WAV/FLAC в формате **AT1_LOSSLESS_MUSIC_V3**. Пак заменяет прошедшие проверку cue, остальные воспроизводятся из игры. В Audio settings выберите **Soundtrack → Installed** и перезапустите игру. [Авторинг пака](../audio/authoring/music-pack-source-authoring.md)

```powershell
.\ArTonelico.exe --check-music-pack-deep "music-pack\manifest.txt"
.\ArTonelico.exe --music-pack "music-pack\manifest.txt"
```

## Проверка запуска

```powershell
.\ArTonelico.exe --help
.\ArTonelico.exe --validate
.\ArTonelico.exe --dry-run
```

--validate проверяет SHA-256 boot.elf, сигнатуру disc.at1layout и параметры запуска. --dry-run дополнительно печатает план. Обе команды завершаются до старта игры и записи пользовательских данных. [Полная проверка установки](../content/resources/component-data-format.md). При ошибке приложите user-data/logs/launcher-*.log. Модальное сообщение показывает код завершения и путь к этому журналу при запуске двойным кликом.

Для ограниченного прогона используйте --frames, `--press frame:button[+button][:frames]`, --snapshot или --present-frame с --present-dir. Снимки PPM пишутся в разрешённую папку user-data и защищены от перезаписи. --scene-audit FIRST,LAST добавляет в журнал выбор источника для 4096 последовательных кадров или меньше. [Разбор](../rendering/presentation/native-target-resolution.md)

## Настройки и сохранения

Приоритет: config/launcher-defaults.ini → user-data/player-settings.ini → CLI. Неизвестные ключи, неверные значения и дубли останавливают запуск. **Keep** записывает настройки. Если INI изменён другим процессом, снова откройте меню.

Обычные сохранения лежат на карте памяти в `user-data`. Копируйте карту только после выхода из игры. Диагностический save state привязан к текущей схеме runtime; после обновления используйте обычное сохранение и создайте новый снимок. [Steam Deck и Proton](steam-deck.md)
