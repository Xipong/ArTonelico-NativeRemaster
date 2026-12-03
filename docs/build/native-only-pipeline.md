# Сборка и исполнение native PLAYER

## Текущий контракт

`at1-native-pc-v1` — один `ArTonelico.exe` со встроенным лаунчером, SDL2 и
Vulkan. Язык, управление, музыка и ресурсы задаются настройками или данными,
а не отдельными профилями сборки. В поставке нет GS command processor,
software presenter, отдельного frontend или browser runtime.

### От исходников до исполняемого файла

1. `tools/build_local_translator.py` готовит отдельные build-time инструменты
   `eerecomp`/`vurecomp` из `upstream/runtime/recomp`.
2. `tools/build_windows.py::NATIVE_TRANSFORMS` определяет единственный полный
   порядок обработки точного retail ELF/AOT. Тот же список используют Windows
   CI и проверка SOURCE. Каждый этап аутентифицирует исходники и публикует
   собственную квитанцию; generated units не редактируются вручную.
3. `upstream/runtime/CMakeLists.txt` собирает `ps2game`, `ps2runtime` и host
   со штатным native engine и Vulkan. Канонические исходники определяет
   общий `tools/native_sources.py`; подробные входы и варианты сборки находятся
   только в [SOURCE-BUILD.md](../../SOURCE-BUILD.md).
4. `tools/package_port.py` проверяет связанный снимок исходников, runtime и
   установленные компоненты перед [поставкой PLAYER/SOURCE](portable-package.md).
   Для изменённого runtime нужен новый [source snapshot](../../SOURCE-BUILD.md#привязка-исходников-и-кэш).
   Нельзя использовать старую квитанцию для другого дерева.

### Изменение source-bound hook

Закрепи исходное тело AOT, точку входа и соответствующие инструкции ELF.
Согласуй hook с реальным потребителем и порядком `NATIVE_TRANSFORMS`.
Сценовые transform и inverse находятся в `tools/instrument_scene_units.py`.
Ресурсный этап связывает исходники через `tools/resource_profile.py`.
При изменении адаптера обнови его source binding и проверку отказа или
продолжения, если hook может оставить исходный автор активным.
Контракты lifetime находятся у владельцев: [графические ресурсы](../rendering/scene/native-resource-lifetimes.md),
[текст](../ui/typography/native-ui-text-consumer.md), [ввод](../input/core/native-input-events.md)
и [показ](../rendering/presentation/presentation-timing.md).

### Что исполняется во время игры

Embedded launcher → SDL2 host и simulation clock → EE AOT / нативные игровые
операции → source adapters → Vulkan renderer → presentation. Ресурсы, UI,
ввод и звук публикуются через их собственные границы. Конкретные владельцы
и целевые suites перечислены в [общей карте](../PROJECT_MAP.md).

В PLAYER нет JIT-компилятора EE/VU и загрузки скомпилированных во время игры
библиотек. EE исполняет подготовленные AOT-модули с проверкой исходных
инструкций; неизвестный entry не запускает новую компиляцию. VU0 сохраняет AOT и точный интерпретатор для вычислений игровой логики.
VU1 удалён: его двенадцать семейств HiP исполняются через
`hip_scene`, постоянные `WorldDraw` и нативные vertex shaders.
Исполнителя микрокода, регистров, code/data RAM, XGKICK и записи программ VU1 нет.
Старые авторы MPG/MSCAL/MSCNT/UNPACK удалены из игрового AOT.
VIF1 сохраняет EE controls, MMIO и interrupt stalls. Материалы, изображения,
геометрия и capture передаются собственными типизированными source adapters.
`graphics_sync` хранит только наблюдаемые игрой control bits; маска пути не
влияет на native renderer. Неожиданные DMA2, VIF DIRECT и graphics FIFO данные
отклоняются до чтения payload. GIF parser, raw packet queue и исполнитель
регистров отсутствуют. EE публикует типизированные jobs в одной очереди,
которую render owner читает в порядке записи. Команды Present, reset и state
публикуют себя вместе с предшествующей работой.

Все draw используют нативный Vulkan renderer с явными владельцами color/depth
attachments. Неизменяемые images и palettes имеют собственные lifetime и
версии; capture читает native surface. Результат переносится вместе с реальными
потребителями и побочными эффектами. Правила color, depth и смешивания описаны
в [графическом контракте](../rendering/native-render-ownership.md).

IOP/SPU2 продолжают обслуживать исходную логику, микшер, голоса и эффекты.
Нативная музыка проверяет cue, ADX window/loop и порядок публикации;
без подходящей замены звучит оригинал. Изолированная CRI session не является
заменой всего игрового транспорта. См. [аудиоконтракт](../audio/README.md).

### Установленные данные и совместимость

Runtime монтирует только `disc.at1layout`. Именованные и оставшиеся секторные
запросы читают один Layout; CDVD/FILEIO сохраняют порядок событий и записей в
память. Закрытый mount не подставляет нули. Обычная и наблюдаемая память
получают одну проверенную порцию данных разными способами записи.
ISO/AT1PAK читаются только offline-импортёрами; PLAYER не разбирает ISO9660 и
не загружает ELF повторно из ISO. Русификация связывается с уже загруженным
ELF и установленным RPK. [Формат компонентов](../content/resources/component-data-format.md).

Темп симуляции принадлежит host clock, независимо от FPS cap и частоты
промежуточных изображений. Счётчик DISPFB — диагностика. PLAYER и переводчик
не принимают PNACH/`--toggles`; source-bound адаптеры сохраняют исходные
continuation, бюджет и watch/MMIO-порядок.

PLAYER принимает только текущий формат контрольного состояния. Его версию
и reader определяет `kStateVersion` в [system.cpp](../../upstream/runtime/runtime/src/system.cpp);
не поддерживайте отдельную таблицу версий в документации. Параметры HiP
восстанавливает нативный владелец.
Для продолжения из старого состояния загрузите обычное игровое сохранение
с карты и создайте новый быстрый снимок F5. Формат сохранений на карте памяти
прежний. Запись ввода v1 с `pace 1` или без этого поля читается,
другой темп отвергается.

## Как проверить

- `test_instrumentation_composition.py` — полный порядок transform и точные
  границы source/AOT; частичный профиль не считается готовым PLAYER.
- `tests/rendering/presentation/test_native_clock.py`, `tests/rendering/presentation/test_simulation_clock.py` — serializer/replay
  и независимость симуляции от presentation.
- `ps2savetest` — реальные команды карты, отложенная/атомарная запись,
  резервная копия и восстановление после прерывания. Аварийная остановка
  публикации доступна только тестовому executable; используются отдельные файлы.
- Component/source, retail AOT и GPU readback идут по
  [маршрутам проверки](../testing/portable-validation.md). После изменения
  production-кода требуется обычный Windows PLAYER и игровой участок;
  успешная сборка библиотек не заменяет эту приёмку.

## Открытая граница

EE/VU0/IOP, оставшиеся source writers и SPU2 удаляются только после переноса
конкретной живой операции с порядком и lifetime. Наличие SDL2, Vulkan, PCM или
отдельных ресурсных файлов не доказывает завершения такой миграции.
