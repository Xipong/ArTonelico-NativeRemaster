# Ar tonelico I: проверенные форматы и подготовка русской локализации

## Вывод

**Использовать японский retail как основной текстовый источник; английский prototype — только как сопоставленную справку.** Реализован собственный source-bound reader/catalog/overlay по фактическим данным обеих сборок, а не универсальная таблица вымышленных строк. Faura полезна как исследовательский материал, но её текущая ветка **не поддерживает рабочую компиляцию AT1**.

Полученный результат: retail **2 805 ресурсов, 976 EVD, 20 304 реплики и 5 042 варианта выбора — всего 25 346 записей**. Для всех 976 EVD обеих сборок выполнен побайтно идентичный no-op rebuild. Подготовлены Unicode overlay, контроль source/token drift, извлечение шрифтового FP и LZR-декомпрессор. Это **не готовый перевод**, не внедрённый native renderer и не подтверждение кириллического покрытия шрифта.

## 1. Источники и фактические сборки

Данные этого раздела измерены локально; игровые файлы не скачивались из открытых источников. Исходные образы, ELF, RPK и чужой HD-пак не изменялись.

| Свойство | Prototype | Японский retail |
|---|---|---|
| Read-only root | `private/prototype-files` | `private/retail-files` |
| Boot ELF | `SLPS_256.04` | `SLPS_256.04` |
| ELF, байт | 10 876 132 | 9 974 324 |
| ELF SHA-256 | `0385bdccb2c7f9aaac00c8748e18aee6a4ba456aed1e2618b565eb85a03234a1` | `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15` |
| RPK.BIN, байт | 203 792 384 | 1 366 632 448 |
| RPK SHA-256 | `486f44d5a09dd9b55c4186f43091ba840943011594bac14f5f2571eda2bff9b1` | `d8de9ee3f846e7e5db2561a25f355742c118916fe08815731a21be607e3c7784` |
| Отдельный RPK.ID | Есть, 115 579 байт | **Отсутствует** |
| Таблица RPK в ELF: file offset | `0x354b08` | `0x2e7d88` |
| Ресурсов в таблице | 2 703 | 2 805 |
| EVD | 976 | 976 |
| Реплик / choices | 20 299 / 5 042 | 20 304 / 5 042 |

`private/` в таблице означает `/home/xipong/agent-work-main/builds/ArTonelicoNative/private/`. Общих имён ресурсов 2 703; все 102 retail-only ресурса имеют расширение `.sfd`. В каждой сборке обнаружены также 671 `.fp`, 688 `.lzr`, 365 `.ipu`; это инвентаризация, **не заявление о полном разборе этих форматов**.

Совпадение serial не определяет ревизию. Каталог связывается с SHA-256 ELF, SHA-256 всего RPK и хешем канонического индекса `(name, sector, size)`. Prototype RPK.ID дополнительно сверяется со всей ELF-таблицей, а не используется вместо её проверки. Отдельные исходные тексты/переводы для двух binding не смешиваются.

## 2. Архивы: RPK → FP → LZR → TIM2

### RPK

В проверенном prototype `RPK.ID` — ASCII-последовательность C-подобных записей:

```text
{ "Event/906.evd", 0, 128, },
{ "Event/646.evd", 1, 772, },
```

Второе число — **сектор относительно начала RPK.BIN**, не ordinal/ID; размер сектора 2 048 байт. Третье число — точная длина ресурса в байтах. Ресурс читается из `sector * 2048`, ровно `size` байт. Padding между ресурсами не входит в `size`.

У retail отдельного RPK.ID нет. В обеих ELF найдена непрерывная таблица little-endian записей по 12 байт:

```text
u32 filename_pointer;  // VMA строки ASCII с NUL
u32 relative_sector;  // относительно начала соответствующего архива
u32 byte_size;
```

Pointer преобразуется через реальные ELF32 `PT_LOAD`: `file_offset = p_offset + pointer - p_vaddr`. Нельзя переносить формулу с фиксированным смещением из одного релиза в другой. Сходный reader таблицы ELF опубликован в PT-BR-инструментах.[6]

В реализации проверяются имена, отсутствие traversal/дубликатов, границы RPK и пересечения. При наличии ID требуется ровно одна полная совпадающая таблица. Без ID выбирается уникальная самая длинная допустимая последовательность ELF triples; **это проверенный для данных двух ELF способ обнаружения, не универсальная спецификация всех Gust-игр**. На prototype обе ветки дают одинаковые 2 703 записи; на настоящем retail извлечены 2 805 записей.

### FP и точный font.fp

FP также использует таблицу имён/секторов/размеров **в ELF**, а не обязательный индекс внутри самого `.fp`. Для `fpack/font.fp` проверено:

| Свойство | Prototype | Retail |
|---|---|---|
| Сектор font.fp внутри RPK | 14 939 | 633 430 |
| Размер font.fp | 43 008 | 43 008 |
| File offset его дочерней таблицы в ELF | `0x36c1d8` | `0x2ff920` |
| Число дочерних записей | 9 | 9 |

Содержимое обоих font.fp **побайтно одинаково**, SHA-256 `7f3c4a8d316ee10c0524a220a26594274c54286eb8ae95bf1b37f67d77630017`. Это не означает, что все шрифтовые процедуры/встроенные glyph banks совпадают.

Внешний `tools/extract_font.py` PT-BR тоже читает девять triples, но использует **американский** file offset `0x301058`; переносить его на эти ELF нельзя.[12] Китайский проект перечисляет RPKExtractor/FPExtractor и параметры `30C4E0`, `29F` для `AT1_en`; это ещё одна version-specific пара, не замена обнаружению таблицы.[17]

Команда `extract-fp` требует явные проверенные `--table-offset` и `--count`. Полная автоматическая привязка всех 671 FP к их ELF-таблицам пока не реализована.

### LZR

Проверенный контейнер:

```text
+0x00  "LZR\0"
+0x04  u32 flag_bit_count
+0x08  u32 payload_byte_count
+0x0c  u32 uncompressed_byte_count
+0x10  flags[ceil(flag_bit_count / 8)]
        payload[payload_byte_count]
```

Каждый токен имеет 2 flag bits, внутри байта flags — от старших бит к младшим. Режим `00`: один literal; `01`: `u8 count`, затем `count` literal bytes; `10`: `u8 count, u8 value`, повтор value; `11`: два байта `a,b`, distance=`(a<<4)|(b>>4)`, count=`b&15`, копирование из уже восстановленного output, с допустимым перекрытием. Это конкретная грамматика Gust LZR, **не zlib и не автоматически LZSS**.[7][22]

Локальный decoder проверяет длины, distance, output overrun и лимит размера. Через публичную команду распакованы все девять font members обеих сборок. Компрессор LZR, FP/RPK-repacker и изменение образа не реализованы.

## 3. EVD: полный структурный разбор без выдуманной VM

Для **всех 976 EVD каждой сборки** подтверждено:

```text
u32 dialogue_count
repeat dialogue_count:
    u32 header_word0
    u32 header_word1
    u32 header_word2
    u32 header_word3
    u32 header_word4
    u32 byte_length_including_NUL
    u8  text[byte_length_including_NUL]
    u8  padding[4 - (byte_length_including_NUL % 4)]
u32 stream1_word_count
u32 stream1[stream1_word_count]
u32 stream2_word_count
u32 stream2[stream2_word_count]
u32 choice_group_count
repeat choice_group_count:
    u32 choice_count
    repeat choice_count:
        u32 byte_length_including_NUL
        u8  text[byte_length_including_NUL]
        u8  padding[4 - (byte_length_including_NUL % 4)]
```

Все числовые поля little-endian. **И диалог, и строка выбора** переходят на следующую границу слова: `text_start + floor(length/4)*4 + 4`. При NUL-inclusive length, кратном четырём, сохраняются дополнительные **четыре** байта; length=4 занимает 8 байт payload в обеих частях. Диалоговый случай также разобран PT-BR-проектом по MIPS loader.[5][11] Для choices правило дополнительно подтверждено непосредственно инструкциями японского retail ELF `0x00195fc0–0x00195fd8` — см. [native hooks](native-text-hooks.md#9-newly-exposed-rebuild-boundary-and-remaining-proof). Прежнее предположение об обычном `ceil4` для choices исправлено вместе с parser/rebuilder и тестовыми fixtures. Все 5042 исходные choice lengths не кратны четырём, поэтому один no-op corpus не мог обнаружить эту ошибку.

В prototype девять диалоговых строк имеют length кратно четырём. No-op сохраняет их исходные, в том числе ненулевые, padding bytes. Изменённая строка получает корректно пересчитанный length/padding, остальные bytes сохраняются.

**Первые пять слов не переименованы в доказанную семантику.** PT-BR называет их `position, name_id, portrait_id, text_id, portrait_type`; Faura иначе делит пятое слово на `i16 portraitPosition + i16 unknown`.[3][5] Наша реализация хранит их целиком как `header_words`. В настоящем retail у `Event/57.evd` четвёртое слово принимает 9453/9454, а в других местах — `0xffffffff` и повторяющиеся значения. **Это не обязательно ordinal строки; нельзя заново записывать туда её индекс.** Полное назначение этого поля здесь не установлено.

Оба массива команд сохранены как opaque u32 streams. Opcode operands, ветвления и смысл неизвестных тегов не компилируются заново. Сигнатуры stream SHA-256 используются для сопоставления сборок, но это не полноценный disassembler/interpreter AT1.

## 4. Кодировка и управляющие последовательности

### Что подтверждено

Все извлечённые EVD-строки обеих сборок декодируются строгим `cp932`. Английский prototype хранит преимущественно **full-width Latin**; retail — японский текст, full-width Latin и ASCII-вставки. Длина — число байт, включает конечный `00`. Это не UTF-8 и не фиксированная двухбайтовая Unicode-строка.

Исходные bytes, пробелы, пунктуация и compatibility characters сохраняются. `display_nfkc` — только вспомогательное представление для человека, **не источник для rebuild**. Faura и PT-BR-декодеры нормализуют текст; для побайтного source-bound экспорта это надо обходить, сохраняя raw отдельно.[4][5]

Ниже **лексически наблюдавшиеся byte sequences**, а не обещание полной грамматики renderer:

| ASCII sequence | Prototype: вхождений | Retail: вхождений | Установлено / граница |
|---|---:|---:|---|
| `CR` | 48 | 11 820 | Перенос/разделение строк в отображаемом тексте; точная pagination policy требует renderer |
| `#0` | 53 | 64 | Hymmnos/font-switch family; встречается без закрывающего `##` до конца строки |
| `##` | 5 | 6 | Обратный переключатель по описанию Faura; не требовать XML-парность |
| `#1` | 4 | 4 | Перед Hymn Code; режим зависит от renderer, не считать глобальным span-mode |
| `IM03` | 8 | 8 | Вставка кнопки/картинки в tutorial |
| `IM00` | 5 | 2 | То же семейство |
| `IM02`, `IM22`, `IM23` | По 1 | По 1 | Значения нужны как есть; Faura знает не все из них |
| `SC15`, `SC25`, `SC30`, `SC50` | 3 / 1 / 1 / 2 | 3 / 1 / 2 / 2 | Смысл/диапазон аргумента здесь не доказаны |
| `1X` | 4 | 5 | Сохранить как неизвестный command token |
| `VB15CS30` | 1 | 1 | Слитный ASCII-run; не разрезать догадкой |

Цветовые `CLYL/CLEG/CLRE/CLR1/CLBR/CLBL/CLNR`, теги `<BR>/<HYM>/<FT2>/<NRM>` и ряд `IMxx/B…` присутствуют в преобразованиях **Faura**.[4] Теги в угловых скобках — её текстовый export syntax, **не доказанные literal bytes EVD**. Полного AT1 tag parser этот источник не даёт.

В retail ASCII содержит также обычные `DP`, цифры и Hymmnos-слова. Поэтому `opaque_ascii` в инструменте означает **«защищённый непрозрачный исходный фрагмент»**, не «любая ASCII-буква является командой». Такой консервативный контракт намеренно не разрешает редактировать пока не классифицированные фрагменты.

### Реализованная защита

Сначала CP932 decoding, затем разделение по **Unicode code points**, до NFKC. Иначе младший байт японского/full-width символа, случайно попавший в ASCII-диапазон, превратится в ложный control token. Например, `Ａ　Ｂ` целиком остаётся text, несмотря на ASCII-valued trail bytes в CP932.

Overlay — список typed segments: `text` с Unicode и `opaque_ascii` с исходным hex. Вторые должны сохранять bytes, порядок и multiplicity; неизвестные runs и Hymmnos не выбрасываются. Это доказуемый контракт на сохранение, а **не имитация полной control-code grammar**. Нельзя принимать нормализованную строку и заново искать в ней literal `CR`: обычный full-width английский текст после NFKC стал бы ASCII.

## 5. Шрифты: реальные ресурсы и граница кириллицы

Распакованы девять members из `fpack/font.fp`. В таблице имена имеют префикс `res/TIM/font/` и суффикс `.tm2.lzr`; ниже результат LZR decode:

| Ресурс | Сектор внутри FP | LZR, байт | TIM2, байт | Размер | CLUT entries |
|---|---:|---:|---:|---|---:|
| `A6_FONT.tm2` | 0 | 5 491 | 16 512 | 256×128 | 16 |
| `AT_FONT.tm2` | 3 | 3 197 | 8 320 | 128×128 | 16 |
| `AT_FONT2.tm2` | 5 | 2 178 | 8 320 | 128×128 | 16 |
| `AT_FONT3.tm2` | 7 | 2 909 | 16 576 | 256×128 | 32 |
| `AT_FONT4.tm2` | 9 | 4 025 | 16 512 | 256×128 | 16 |
| `AT_FONT5.tm2` | 11 | 1 505 | 8 320 | 128×128 | 16 |
| `FO_HGGBP.tm2` | 12 | 6 028 | 16 512 | 256×128 | 16 |
| `HYM_L.tm2` | 15 | 4 230 | 32 896 | 256×256 | 16 |
| `HYM_U.tm2` | 18 | 5 435 | 32 896 | 256×256 | 16 |

Все эти TIM2 имеют image type 4, 4-bit indexed pixels. **32 entries у AT_FONT3 — не повод менять его на 8-bit texture:** это несколько CLUT для 4-bit индексов. В проверенном `FO_HGGBP` пиксели последовательно упакованы low nibble, затем high nibble; RGBA CLUT использует PS2 opacity convention, где 128 соответствует полной непрозрачности. Для preview alpha обычно удваивается с ограничением 255, не записывается обратно без обратного преобразования.[8][17]

Найдена одинаковая последовательность **85 TIMCut-записей по 20 байт**, затем marker `tim_no=0xffff`: file offset `0x37c578` prototype, `0x30fb78` retail. Поля соответствуют `u16 tim_no,u0,v0,u1,v1,w,h,palette; i16 x,y`; endpoints inclusive. Wiki указывает debug-область `0x47b570`, но фактическое начало records в этом prototype на восемь байт дальше, VMA `0x47b578`.[18] Конкретные совпадающие rects для заглавных Latin:

- A: `(u0,v0,u1,v1)=(0,44,16,65)`, advance/width field 17;
- I: `(128,44,133,65)`, width 6;
- Q: `(0,66,17,87)`, width 18;
- Z: `(144,66,157,87)`, width 14.

Эти значения совпадают с фактическими bounds в PT-BR font patcher; ширину нельзя заменить равномерной сеткой.[8]

**Есть и другой, основной bitmap-font path.** Китайское исследование описывает 24×24, 4 bpp grayscale glyph bank с поиском индекса по двухбайтовому FontList и промежуточным cache; оно явно не покрывает все battle fonts.[14] PT-BR-код для американского ELF хранит 405 двухбайтовых map entries по `0x547cf0`, glyph bank по `0x548020`, 288 байт на glyph, отдельные metrics по `0x490a0e`.[9] **Это не подтверждённые адреса данного японского retail/prototype.** В prototype по американскому map offset лежат другие данные.

PT-BR использует ASCII aliases через `#1` и меняет FO_HGGBP. Его комментарий различает single-glyph reset диалогового renderer и menu path, где требуется явное восстановление.[8][5] Это решение для ограниченного набора португальских букв, не готовая схема русского алфавита. У main-font selector в wiki отдельно описано `F` + десятичная цифра и необходимость отдельного canvas/cache; смешивать это с `#0/#1` TIM-font path нельзя без trace соответствующего consumer.[14]

**Кириллица:** CP932 действительно умеет кодировать некоторые кириллические буквы; это не доказательство существования glyphs в FontList/atlas, верных metrics или маршрута отрисовки. Native overlay принимает русский Unicode и прошёл smoke с `Ё/ё`; `font_verified=false`. Бинарная ветка отклоняет новый, не наблюдавшийся в source text glyph repertoire. Ни кириллический atlas, ни UI/battle font routing, ни переносы в реальном кадре пока не проверены.

## 6. Сопоставление prototype ↔ retail: не по смещению строки

В действительных данных:

- Общих EVD paths — **976**.
- Оба command streams **побайтно одинаковы у всех 976 пар EVD**.
- Полная последовательность пятисловных dialogue headers одинакова у **972** файлов.
- Choice grouping/index shape одинаков у **976** файлов; всего 5 042 варианта на каждой стороне.
- Если брать только уникальный header tuple без контекста, у prototype 19 863 однозначных кандидата и **436 неоднозначных реплик**. Повторяющиеся/`0xffffffff` поля нельзя использовать как глобальный уникальный ID.

Различия длины dialogue sequence:

| EVD | Prototype | Retail |
|---|---:|---:|
| `Event/450.evd` | 12 | 13 |
| `Event/454.evd` | 21 | 22 |
| `Event/455.evd` | 21 | 22 |
| `Event/483.evd` | 18 | 20 |

`compare` сначала требует совпадение обоих command-stream hashes. В 972 файлах он использует полную совпадающую последовательность headers, сохраняя ordinal даже при повторяющихся tuples. В четырёх остальных — только tuple, уникальный с обеих сторон. Результат: **20 299 dialogue + 5 042 choice candidates, 0 unresolved prototype rows, 5 unpaired retail rows**.

Непарные retail ID:

```text
Event/450.evd:dialogue/7
Event/454.evd:dialogue/8
Event/455.evd:dialogue/8
Event/483.evd:dialogue/7
Event/483.evd:dialogue/19
```

Например, после вставки в Event/450 prototype `dialogue/7` соответствует retail `dialogue/8`; blanket join по `(event_file, entry_index)` сдвинул бы дальнейшие реплики. Такой прямой join использует опубликованный Japanese extraction script PT-BR; его фиксированные ELF VA/file ranges и ручные таблицы адресов также привязаны к конкретным US/JP executable.[10]

Сохранённый `prototype-to-retail-correspondence.json` содержит обе build bindings, исходные record hashes и метод пары. Статус намеренно `candidates-not-semantic-approval`: совпадение структуры не доказывает буквальную смысловую эквивалентность локализации или качество английской версии. Переводы автоматически не переносятся. Список prototype/JP VMA в китайском исследовании тоже различается по функциям; там рекомендовано сопоставление процедур, а не постоянный общий delta.[15][16]

Примеры настоящего декодирования, для чтения English нормализован только здесь:

- Prototype `Event/646.evd:dialogue/0`: “Did you see her on the way here?”
- Prototype `Event/906.evd:choice/0/0`: “Yes”; `choice/0/1`: “No”.
- Retail `Event/377.evd:dialogue/0`: `だめだ、開かない。CR完全に封鎖されてる。`
- Retail `Event/99.evd:dialogue/0`: `やった、壊れた！`

## 7. Проверка существующих инструментов

### Sage-of-Mirrors/Faura — не брать как готовый AT1 writer

Проверен commit `ceaa3cf865df23db3e92ed5cea3b19f606cae6a8`.

- `LoadVersionTemplates` обрабатывает только `metafalica`, остальные значения, включая рекламируемый CLI `elemia`, завершаются `Unknown version`. `elemia.json` содержит лишь `End` с ID `2147479615`, без AT1 opcode grammar.[1][2]
- Message class использует enums из `Metafalica`; reader делает recovery scanning/Trim, writer заменяет четвёртое слово на ordinal и unknown short на 1. Для сохранения фактических AT1 headers это неприемлемо.[3]
- Decoder нормализует FormKC и Trim NUL, заменяет apostrophe и управляющие фрагменты. Encoder обычного текста индексирует 95-элементный ASCII→full-width массив, то есть не является общим CP932 writer для Japanese/Russian. Часть image tags распознаётся decoder, но отсутствует в encoder switch и теряется через default branch.[4]
- Command text export — UTF-8, message JSON export — CP932, тогда как import читает `File.ReadAllText` без явного CP932. `outPath` конструктора не используется при выборе имён SaveTxt/SaveEvd: работа идёт рядом с input. Нет оснований запускать его над единственной копией ресурса.[1]

Публичные исходники доступны, но GitHub API не сообщает лицензию, а LICENSE в просмотренном дереве не найден; это **не подтверждённая permissive open-source зависимость**.[19] У просмотренного форка FioraAeterna AT1 template switch также не появился; форк не решает эту границу.

### Daniel-Leite-hub/ArTonelico_PTBR — наиболее полезный AT1 source reference

Pin `d47f0c305ebabdcbff953c81333829210e0a44ca`. Полезны `evd.py`, `rpk.py`, `lzr.py`, font modules и отдельный аудит ошибки padding; их ключевые структурные правила подтверждены на наших настоящих данных.[5][6][7] Но публичный repo появился 2026-11-12; его заявления beta/coverage нельзя считать независимой полной gameplay-проверкой. Явной лицензии GitHub API не сообщает.[20]

Собственный технический отчёт автора прямо ограничивает вывод: после коррекции padding новая ISO не была запущена в PCSX2, структурная проверка не эмулирует всю event VM.[11] Фиксированные адреса SLUS/SLPS, CP932/full-width typography, font aliases и эвристическая ELF text extraction требуют отдельной адаптации. Наш код написан отдельно по проверенным контрактам и не импортирует upstream package.

### Sage-of-Mirrors/Hymma

Pin `67e63768123adee341f97a704d7b9b6d3074627f`, **MIT**. Полезный LZR decoder и TIM reader/writer. Но `LZR.Compress` незавершён и возвращает пустой массив байт; это не готовый compressor/rebuild pipeline. TIM class не заменяет проверку TIM2/нескольких CLUT у AT1.[21][22][23]

### Прочие подтверждения и ограничения

Корейский AT1-проект для SLPS-25604 v1.03 публикует patch-scope, в том числе ровно **25 346 EVD text rows**, bitmap font, ELF text и image/FP/RPK аудит; EVD total совпал с нашим независимым retail extract. Однако открытый repo содержит release/docs, **не исходники полного extractor/rebuilder**, и сам автор не заявляет законченный end-to-end playthrough.[13] Поэтому это подтверждение существования рабочей практики, не доступная библиотека для прямого подключения.

Китайская wiki перечисляет RPKExtractor/FPExtractor, LZR C++20 source, TIM/TIM2 и video workflows; программы с фиксированными региональными offsets и старые AT2-oriented extractors нельзя считать универсальными AT1 tools.[17] Exa extraction части старых страниц упёрлся в free-tier 429/crawl error; эти недоступные страницы не использованы как источник точной бинарной спецификации. MediaWiki API и GitHub raw/API дали необходимые проверяемые материалы без установки зависимостей.

## 8. Конкретная интеграция и доставленная реализация

### Рекомендуемая граница native runtime

1. Загрузить **retail** index/catalog. Использовать исходные архивные имена и все пять header words, а не только serial или byte offset. До применения overlay сверять полный source binding.
2. В text dispatch native-порта связать реальную запись EVD с ключом `resource:dialogue/ordinal` либо `resource:choice/group/ordinal` **внутри текущего binding**. Не заменять неизвестное четвёртое слово собственным индексом и не переписывать VM streams.
3. Подменять только typed `text` segments на Unicode; исходные opaque segments передавать в уже установленный consumer управляющих кодов. Пока его поведение не восстановлено, не эмулировать tags догадкой.
4. Для Russian сделать отдельный native font/render path с проверкой `Ёё`, ширины, baseline, нескольких строк, кнопочных glyphs и Hymmnos. Это предпочтительнее копирования ограниченных Portuguese `#1` aliases. Оригинальные TIM2/FontList оставлять fallback/reference, пока не доказано обратное.
5. JA retail — смысловой оригинал. Prototype English подключать через сохранённые correspondence candidates; пять дополнительных японских строк не терять. UI/ELF, texture text и video — отдельные ещё не покрытые источники. Американский DDS HD-пак не считать японским шрифтовым архивом или переводом.

### Файлы исходников

- `tools/artonelico_resources.py`: RPK.ID parser, ELF-only index discovery, extractor, explicit FP-table extractor, strict LZR decoder, dialogue+choice EVD parser/rebuilder, catalog, source/token validation, native overlay compile, restricted EVD output и cross-build structural comparison.
- `tests/test_artonelico_resources.py`: synthetic contracts плюс опциональный настоящий corpus через `AT1_SOURCE_ROOT`.
- `localization/README.md`: реальные команды и формат подготовки overlay.
- Этот отчёт: `docs/localization-research.md`.

Все игровые тексты, font textures и каталоги сохранены только в `builds/ArTonelicoNative/private/localization/`; туда же помещены `retail-roundtrip.json`, `prototype-roundtrip.json`, `prototype-to-retail-correspondence.json` и явные `*smoke-not-translation*` overlay. Исходники и изображения игры не добавлялись в проект Git. Каталоги воспроизводимы; их назначение — текущая подготовка локализации, не отдельные бесконечные копии каждого запуска.

### Проверено

- Финальный тестовый запуск через shared `agent-python` + `agent-storage`: **31 тест прошёл**, включая настоящий retail без RPK.ID. Ранее отдельно выполнен настоящий prototype no-op/ID↔ELF gate.
- CLI `roundtrip`: prototype 976/976 EVD, 25 341 records; retail 976/976 EVD, 25 346 records; **all_byte_identical=true**.
- Retail EVD corpus digest: `8977f4e88bd1d96e3c3850b6bfc09f52314747930b997e8a92c0b17b423b1ed2`; prototype: `4f1836d5bbfb1baf9f1da2b9a1df536eb809f95781f0c87fdb957cbeb0fd2dfc`. Алгоритм receipt: в index order имя ресурса + NUL + raw SHA-256 bytes восстановленного EVD.
- CLI извлёк настоящий Japanese EVD и девять retail font TIM2; prototype font FP/TIM2 проверены отдельно.
- Retail Russian smoke с неизменным `CR` прошёл native overlay validation. Попытка binary EVD export этого smoke **правильно отклонена**, output не создан.
- Тесты ловят source-build/text drift, удаление/перестановку/добавление protected runs, CP932 trail-byte false tags, ошибочный padding, сдвиг ordinal между сборками, неоднозначный header, смену VM streams и опасные пути.

**Остаётся:** интегрировать overlay consumer в native runtime; доказать semantics управляющих команд и всех font paths; извлечь встроенные в ELF/UI/image/video тексты; отрисовать кириллицу и проверить реальные сцены. Здесь нет обещания полного покрытия текста, готовой игры или законченного русификатора.

## Sources

[1] https://raw.githubusercontent.com/Sage-of-Mirrors/Faura/ceaa3cf865df23db3e92ed5cea3b19f606cae6a8/Faura/src/Event.cs
[2] https://raw.githubusercontent.com/Sage-of-Mirrors/Faura/ceaa3cf865df23db3e92ed5cea3b19f606cae6a8/Faura/src/Resources/CommandTemplates/elemia.json
[3] https://raw.githubusercontent.com/Sage-of-Mirrors/Faura/ceaa3cf865df23db3e92ed5cea3b19f606cae6a8/Faura/src/Messages/Message.cs
[4] https://raw.githubusercontent.com/Sage-of-Mirrors/Faura/ceaa3cf865df23db3e92ed5cea3b19f606cae6a8/Faura/src/Messages/MessageDataProcessor.cs
[5] https://raw.githubusercontent.com/Daniel-Leite-hub/ArTonelico_PTBR/d47f0c305ebabdcbff953c81333829210e0a44ca/artonelico_tool/evd.py
[6] https://raw.githubusercontent.com/Daniel-Leite-hub/ArTonelico_PTBR/d47f0c305ebabdcbff953c81333829210e0a44ca/artonelico_tool/rpk.py
[7] https://raw.githubusercontent.com/Daniel-Leite-hub/ArTonelico_PTBR/d47f0c305ebabdcbff953c81333829210e0a44ca/artonelico_tool/lzr.py
[8] https://raw.githubusercontent.com/Daniel-Leite-hub/ArTonelico_PTBR/d47f0c305ebabdcbff953c81333829210e0a44ca/artonelico_tool/portuguese_font.py
[9] https://raw.githubusercontent.com/Daniel-Leite-hub/ArTonelico_PTBR/d47f0c305ebabdcbff953c81333829210e0a44ca/artonelico_tool/native_bitmap_font.py
[10] https://raw.githubusercontent.com/Daniel-Leite-hub/ArTonelico_PTBR/d47f0c305ebabdcbff953c81333829210e0a44ca/tools/extract_japanese_dialogues.py
[11] https://raw.githubusercontent.com/Daniel-Leite-hub/ArTonelico_PTBR/d47f0c305ebabdcbff953c81333829210e0a44ca/docs/tecnica/CORRECAO_PADDING_EVD_20261008.md
[12] https://raw.githubusercontent.com/Daniel-Leite-hub/ArTonelico_PTBR/d47f0c305ebabdcbff953c81333829210e0a44ca/tools/extract_font.py
[13] https://raw.githubusercontent.com/jjpatch12/ar-tonelico-korean-patch/4c66e3b0678043c5832503fbf317eb096f9991e6/PATCH_SCOPE.md
[14] https://wiki.singinghill.top/api.php?action=parse&page=%E9%80%86%E5%90%91%3A%E7%A8%8B%E5%BA%8F%E7%A0%94%E7%A9%B6/AT1/%E5%AD%97%E4%BD%93%E4%BE%8B%E7%A8%8B&prop=wikitext&format=json
[15] https://wiki.singinghill.top/api.php?action=parse&page=%E9%80%86%E5%90%91%3A%E7%A8%8B%E5%BA%8F%E7%A0%94%E7%A9%B6/AT1/%E8%B7%A8%E7%89%88%E6%9C%AC%E5%87%BD%E6%95%B0%E5%AF%B9%E6%AF%94%E8%A1%A8&prop=wikitext&format=json
[16] https://wiki.singinghill.top/api.php?action=parse&page=%E9%80%86%E5%90%91%3A%E7%A8%8B%E5%BA%8F%E7%A0%94%E7%A9%B6/AT1/%E8%B5%84%E6%BA%90%E6%96%87%E4%BB%B6IO%E5%8F%8A%E8%99%9A%E6%8B%9F%E6%96%87%E4%BB%B6%E7%B3%BB%E7%BB%9F&prop=wikitext&format=json
[17] https://wiki.singinghill.top/api.php?action=parse&page=%E9%80%86%E5%90%91%3A%E5%B7%A5%E5%85%B7&prop=wikitext&format=json
[18] https://wiki.singinghill.top/api.php?action=parse&page=%E9%80%86%E5%90%91%3A%E7%A8%8B%E5%BA%8F%E7%A0%94%E7%A9%B6/AT1/%E6%95%B0%E6%8D%AE%E7%BB%93%E6%9E%84&prop=wikitext&format=json
[19] https://api.github.com/repos/Sage-of-Mirrors/Faura
[20] https://api.github.com/repos/Daniel-Leite-hub/ArTonelico_PTBR
[21] https://raw.githubusercontent.com/Sage-of-Mirrors/Hymma/67e63768123adee341f97a704d7b9b6d3074627f/LICENSE
[22] https://raw.githubusercontent.com/Sage-of-Mirrors/Hymma/67e63768123adee341f97a704d7b9b6d3074627f/Hymma/src/util/lzr.cs
[23] https://raw.githubusercontent.com/Sage-of-Mirrors/Hymma/67e63768123adee341f97a704d7b9b6d3074627f/Hymma/src/image/tim.cs
