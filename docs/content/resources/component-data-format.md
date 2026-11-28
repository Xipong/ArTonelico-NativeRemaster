# Установка игровых данных SLPS-25604

PLAYER запускается с каталогом компонентов, а не с ISO, `disc.at1pak` или извлечённой папкой `RPK.BIN`. Из собственного поддержанного retail ISO (либо прежнего `AT1PAK01`) один раз создайте **новый** каталог. Linux/WSL, Python 3.11+, существующая родительская папка и свободное место примерно на логический диск плюс индексы:

```sh
python3 tools/build_component_data.py --source /path/to/retail.iso --destination /path/to/game-data
python3 tools/build_component_data.py --validate /path/to/game-data
```

Положите результат рядом с `ArTonelico.exe` или укажите `--game-data /path/to/game-data`. Не изменяйте входы во время импорта, проверки и игры. Раскладка не является каталогом модов; для изменений см. [пакет ресурсов](native-resource-manifests.md) и [HD-графику](../textures/hd-textures.md).

## Логические байты и файлы PLAYER

[`build_component_data.py`](../../../tools/build_component_data.py) раскладывает исходный диск на `boot.elf`, `system/` (SYSTEM.CNF и MODULES), `movies/`, `assets/`, `audio/` (в том числе `voice/`) и `_disc/gap-*.bin` для всех промежутков. `disc.at1layout` (`AT1LAY01`) перечисляет подряд все непустые диапазоны: смещение, длина, SHA-256 и относительное имя. `manifest.json` фиксирует состав импорта. Проверка `--validate` пересчитывает хеши, включая логический образ и ELF, без второго ISO. При запуске не выполняется полное повторное хеширование.

Обычный [экспорт PLAYER](../../build/portable-package.md) с `--player --native-only --game-data DIR` сохраняет тот же layout, но делит **два** логических файла на именованные части. Он не требует ручной предварительной конверсии и не меняет исходники.

| Логический файл | Физическое хранение в `game-data` | Источник истины |
|---|---|---|
| `assets/RPK.BIN` | `assets/rpk/` — 2805 файлов под исходными именами из ELF + `rpk.layout.bin` (таблица и байты промежутков). Вложенный FP остаётся FP. | [Разделение и офлайн-проверка](../../../tools/install_rpk_assets.py), [нативный Bank](../../../native/at1_installed_rpk.hpp) |
| `audio/STREAM/STREAM.AFS` | Одноимённый каталог со 121 исходным ADX + `stream.layout.bin` (заголовок, таблица имён, промежутки и padding). Без WAV, перекодирования и дублирования архива. | [Разделение AFS](../../../tools/install_stream_audio.py), [нативный Bank](../../../native/at1_installed_stream.hpp), [музыкальный пак](../../audio/authoring/music-pack-source-authoring.md) |

И файл-relative, и секторные чтения используют одни и те же данные: гостевые имена, LBA, границы, EOF и привязка дескрипторов сохранения не меняются. В RPK проверяется sidecar; файлы открываются под закреплённым каталогом, с проверкой идентичности и размера, а не с тысячами открытых дескрипторов. Это не снимок изменяемого дерева и не полная проверка payload. Полный архив PLAYER проверяет `python tools/package_port.py --verify PLAYER.zip`; распакованную установку — `--validate` выше.

Для проверки отдельных backing-файлов, **не для обычной установки**:

```sh
python3 tools/install_rpk_assets.py --source /input/RPK.BIN --elf /input/boot.elf --output /stage/rpk
python3 tools/install_rpk_assets.py --validate /stage/rpk
python3 tools/install_stream_audio.py --source /input/STREAM.AFS --output /stage/STREAM.AFS
python3 tools/install_stream_audio.py --validate /stage/STREAM.AFS
```

Сначала нужны оригинальные файлы и свободные имена под `/stage`. Публичные фикстуры: [импорт](../../../tests/resources/test_component_data_import.py), [упаковка и перемещение](../../../tests/resources/test_component_data_package.py), [файловые чтения](../../../tests/resources/test_installed_file_io.py). Побайтовая проверка на retail требует частных `AT1_RPK_SOURCE` + `AT1_RPK_ELF` для [RPK](../../../tests/resources/test_installed_rpk_assets.py), `AT1_STREAM_AFS` для [ADX](../../../tests/audio/test_installed_stream_audio.py). Чтение архива не проверяет живое воспроизведение.

## Атрибуция задержки на границе EE / mounted I/O / IPU

На том же DX12 QHD/125% маршруте задайте в окружении **Windows-процесса** `AT1_SOURCE_ACK_ROUTE=1` и `AT1_NATIVE_IO_TRACE=172:187,5469:5484,6512:6527,24073:24088`. В приватном запуске это поля `environment` конфигурации `windows_private_launch.ps1`; настройки PLAYER и установленные ресурсы не меняются. `AT1_NATIVE_IO_TRACE` принимает до четырёх возрастающих непересекающихся включительных окон, каждое до 16 EE-кадров. Пропуск окна, переполнение (`read_overflow=1`) или отсутствие терминальной строки означает неполное измерение.

- `[at1-native-io]` выгружается после остановки EE: максимум 256 интервалов чтения и 64 сводки IPU. `disc_byte` — логический байтовый адрес в `disc.at1layout`, `member` — имя для `rpk-named` вместо адреса. `disc-*` измеряет синхронную границу чтения, включая ожидания внутри `Layout`; `movie-packet` включает сборку и публикацию пакета и может содержать вложенные `disc-*`. Вложенные интервалы не суммировать.
- `ipu-command` измеряет `run_command`, не весь интервал между вызовами и не внешний DMA/GPU. `total_ns` — сумма длительностей, `longest_begin/end` — самый длинный вызов, `starved` — число возвратов из-за нехватки входа. `begin/end` только огибает вызовы; это не непрерывная работа декодера.
- Для каждой пары ACK сравните пересечение `[ackₙ, ackₙ₊₁]` с абсолютными `begin/end` на той же монотонной шкале. Номер `ee` — счётчик на входе в операцию, а не идентификатор ACK. Если пик повторился, но чтение/декодирование малы, проверяйте задержку после публикации источника отдельно; если сопоставимый интервал совпал, проверьте зависимость следующего источника от этого результата. Длительность чтения сама по себе не разделяет блокировку mutex, файловую систему и вытеснение потока.
