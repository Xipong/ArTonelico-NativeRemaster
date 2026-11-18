# Подготовка русской локализации Ar tonelico I

Рабочий инструмент: [`../tools/artonelico_resources.py`](../tools/artonelico_resources.py). Форматы и ограничения: [`../docs/localization-research.md`](../docs/localization-research.md).

**Основной источник — японский retail, не английский prototype.** Обе сборки называются `SLPS_256.04`; они различаются SHA-256 и содержимым. `RPK.ID` имеется только у prototype. Retail автоматически использует индекс в ELF.

## Редактирование интерфейса

Сохраните файлы в UTF-8 и перезапустите приложение после правок.

- **Настройки ПК.** Скопируйте [образец](pc-settings.lang) в `user-data/pc-settings.lang` или в текущую папку пользовательских данных. Меняйте текст справа от `=`. Для строк с числами оставьте все подстановки в фигурных скобках и разделитель `: ` между подписью и значением. Например, `{width} × {height}` выводит текущее разрешение. [Ключи и ограничения](../docs/native-pc-settings-model.md)
- **Боевые подписи и числа.** В режиме «Русский пролог» поддерживаемые подписи читаются из `localization/ru-opening/battle.at1text`. В `format.stats` можно менять порядок `{current}` и `{max}`, пробелы и положение знака `/`. В `format.burst` используется `{value}`. Если числовой шаблон содержит неподдерживаемый глиф или не помещается, игра выводит число в стандартном формате. [Формат таблицы](../docs/native-battle-captions.md)

## Уже подготовлено

Все исходные тексты и распакованные игровые ресурсы находятся **вне Git**, в:

```text
/home/xipong/agent-work-main/builds/ArTonelicoNative/private/localization/
  retail-index.json
  retail-catalog.json                  # 25 346 записей: 20 304 реплики + 5 042 варианта выбора
  retail-roundtrip.json                # 976/976 EVD побайтно идентичны после no-op rebuild
  retail-overlay-template.json         # пустой source-bound шаблон
  retail-fonts/res/TIM/font/*.tm2       # 9 распакованных TIM2
  retail-extracted-event/Event/377.evd
  prototype-index.json
  prototype-catalog.json               # 25 341 запись
  prototype-roundtrip.json
  prototype-fonts/res/TIM/font/*.tm2
  prototype-to-retail-correspondence.json
  retail-ru-smoke-not-translation.overlay.json
  retail-ru-smoke-not-translation.compiled.json
```

`*smoke-not-translation*` — техническая проба Unicode/сохранения `CR`, **не перевод и не утверждённый текст**. Она прошла структурную проверку, но не была отрисована игрой. Каталог не охватывает встроенные в ELF тексты, надписи на изображениях и видео.

Корреспонденция между сборками содержит 25 341 структурную пару и 5 дополнительных retail-реплик. Это кандидаты соответствия, не автоматическое разрешение переносить перевод. Подробнее — исследование.

## Запуск

Ничего устанавливать не требуется: стандартная библиотека Python.

```bash
PY=/home/xipong/agent-work-main/scripts/agent-python
STORE=/home/xipong/agent-work-main/scripts/agent-storage
P=/home/xipong/agent-work-main/projects/ArTonelicoNative
D=/home/xipong/agent-work-main/builds/ArTonelicoNative/private

"$PY" -B "$P/tools/artonelico_resources.py" --help

"$STORE" run --task at1-loc -- "$PY" -B "$P/tools/artonelico_resources.py" \
  index --root "$D/retail-files" --out "$D/localization/my-retail-index.json"

"$STORE" run --task at1-loc -- "$PY" -B "$P/tools/artonelico_resources.py" \
  catalog --root "$D/retail-files" --out "$D/localization/my-retail-catalog.json"

"$STORE" run --task at1-loc -- "$PY" -B "$P/tools/artonelico_resources.py" \
  roundtrip --root "$D/retail-files" --out "$D/localization/my-retail-roundtrip.json"

"$STORE" run --task at1-loc -- "$PY" -B "$P/tools/artonelico_resources.py" \
  extract --root "$D/retail-files" --name Event/377.evd \
  --out "$D/localization/my-extracted-event"
```

Все выходные пути должны быть новыми. Инструмент отказывается перезаписывать существующий результат и создавать игровые данные внутри проекта или исходного каталога диска. `extract` без `--name` извлекает `.evd`; `--suffix .lzr` выбирает LZR-ресурсы, `--all` — весь RPK. Входной ELF/RPK не изменяется.

### Шрифтовой FP

**Только для проверенного retail ELF** `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`:

```bash
"$STORE" run --task at1-font -- "$PY" -B "$P/tools/artonelico_resources.py" \
  extract-fp --root "$D/retail-files" --name fpack/font.fp \
  --table-offset 0x2ff920 --count 9 --decompress \
  --out "$D/localization/my-retail-fonts"
```

Для исследованного prototype таблица находится в ELF по `0x36c1d8`, также 9 записей. Не применять эти адреса к другой ревизии. `extract-fp` требует явно найденные границы таблицы; автоматический разбор всех 671 FP не заявлен. LZR-декомпрессор проверяет длины, back-reference и предел размера; LZR-компрессора и FP/RPK-repacker здесь нет.

## Каталог → overlay

Каталог содержит реальные ключи вида `Event/377.evd:dialogue/0` и `Event/906.evd:choice/0/1`, исходные байты, все пять слов заголовка, byte offsets, SHA-256 и сегменты текста. NFKC-поле `display_nfkc` служит только для чтения человеком; исходный текст и исходные байты не нормализуются.

```bash
"$PY" -B "$P/tools/artonelico_resources.py" overlay-template \
  --catalog "$D/localization/retail-catalog.json" \
  --out "$D/localization/my-ru.overlay.json"
```

В `targets` добавить только нужные записи. Для каждой скопировать `source_sha256` и `segments` из выбранной строки каталога. Изменять `text` в сегментах `kind: text`. Сегменты `kind: opaque_ascii` с их `hex` сохранять побайтно, в том же порядке и количестве. Это консервативно защищает не только известные команды, но и пока не разобранные ASCII/Hymmnos-фрагменты; полного парсера языка управления здесь нет.

```bash
"$STORE" run --task at1-overlay -- "$PY" -B "$P/tools/artonelico_resources.py" \
  validate-overlay --root "$D/retail-files" \
  --overlay "$D/localization/my-ru.overlay.json" \
  --out "$D/localization/my-ru.compiled.json"
```

Проверка заново читает реальный источник, проверяет весь build binding и хеш каждой изменяемой строки. Неизвестные ID, изменения источника, повреждённые/переставленные защищённые сегменты и повторяющиеся JSON-ключи отвергаются. Выход `compiled` предназначен будущему native consumer, это не входной переводческий overlay.

`rebuild-evd` использует тот же исходный overlay и создаёт отдельные EVD, не образ ISO/RPK. Эта ветка допускает только уже наблюдавшийся в исходном каталоге набор текстовых символов; она **не является проверкой покрытия шрифта**. Русский smoke намеренно отклоняется при бинарной сборке. No-op сохраняет исходные байты, неизвестные поля, нетекстовые команды и ненулевой padding.

## Сопоставление сборок

```bash
"$PY" -B "$P/tools/artonelico_resources.py" compare \
  --left "$D/localization/prototype-catalog.json" \
  --right "$D/localization/retail-catalog.json" \
  --out "$D/localization/my-correspondence.json"
```

Сначала должны совпасть оба командных потока EVD. Полностью совпадающая последовательность заголовков позволяет предложить ordinal-пары. При изменённой последовательности используются лишь заголовки, уникальные с обеих сторон. Неоднозначности остаются unresolved. Ни один перевод автоматически не копируется.

## Тесты и граница результата

```bash
"$STORE" run --task at1-loc-test -- env AT1_SOURCE_ROOT="$D/retail-files" \
  "$PY" -B "$P/tests/test_artonelico_resources.py"
```

Финальный focused-запуск: **33 теста и 23 subtests прошли**, включая весь настоящий retail corpus; отдельно повторно прошёл prototype corpus. Проверены все остатки длины для next-word padding в обеих частях, длина выбора 4 перед следующей опцией и после перевода, сохранение VM-потоков/заголовков, индекс без RPK.ID, CP932-boundary, Unicode overlay, source/token drift, cross-build insertions/ambiguity, четыре LZR-режима и отказ опасных путей.

В основном bank-0 FontList японского retail подтверждено **0 из 66 русских букв**, хотя все они кодируются CP932. Поэтому одной перекодировки недостаточно. Точные точки подключения загрузчика EVD, потребителя диалога и заполнения glyph cache описаны в [native-text-hooks.md](../docs/native-text-hooks.md); это адресная/форматная подготовка, не готовый русификатор.

**Пока не сделано:** native renderer/VM hookup для overlay; кириллическая гарнитура и метрики; разбор неизвестных управляющих команд; ELF/UI/video text extraction; проверка локализации в игровом кадре. Не включать smoke в релиз и не называть эту подготовку готовым русификатором.
