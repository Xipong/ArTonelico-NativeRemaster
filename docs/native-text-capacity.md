# Расширенный русский текст: контракт ёмкости и точка подключения

## Решение для интегратора

**Не увеличивать EVD и не передавать длинный перевод в исходный `strcpy`.** Самый узкий путь — оставить исходный текст/VM неизменными, выделить отдельный блок через **существующий guest heap**, а после исходного копирования, **перед `L_0013F2E8`**, заменить `$s0` на адрес подготовленного перевода. Оригинальные `sw $s0,0x40($s1)` и вызов `0x132af0` затем сами передадут **тот же** перевод измерению, typewriter и отрисовке. Существующий модуль русских глифов продолжит получать обычные guest RAM pointers. Новый адресный aperture для этого не нужен.

Установлены три независимые границы:

1. У сообщения **пять статических слотов**, не динамические буферы по 480 свободных байтов. После текстового объекта начинается копия в `slot+0xf4`; **`slot+0x1de` — живая очередь/ранг сообщения**. `480-244=236` не является ёмкостью строки. Верхняя граница до первого доказанного хвостового поля — **234 байта вместе с NUL / 233 без NUL**, но это **не доказанный размер объявленного массива**. Для домена из двухбайтовых символов и чётных controls предел по этой верхней границе был бы 232 payload bytes. Разрешения записывать туда любой такой перевод пока нет: байты `+0x1dc/+0x1dd` и отсутствие других alias-consumers не сертифицированы как запас массива.
2. Даже отдельная большая allocation **не расширяет typewriter**: доступный счётчик — `uint8`, максимум **255 двухбайтовых знаков**, затем сужение/недостижимый конец. 256-й знак нельзя считать поддержанным.
3. Измерение имеет **три таблицы по 20 строк без проверки верхней границы**. Допустимы индексы строк **0…19**. Переход к индексу 20, в том числе завершающий `CR`, уже пишет поверх соседней таблицы. Количество байтов и число глифов сами по себе этого не предотвращают.

Это конкретный **legacy Russian expanded adapter**, не общий Unicode/layout renderer. UTF-8 остаётся форматом редактирования; компилятор обязан сам проверять native limits и выдавать диагностику/preview, а не заставлять переводчика считать японские байты. Для текста сверх 255 знаков или 20 строк потребуется отдельная реализация пагинации/расширения счётчиков; ни усечение, ни рисование целой строки поверх native draw этого не заменяют.

**Статус:** ниже подготовлен source-bound контракт и минимальные runtime seams. Runtime/CMake, font-модуль, существующие инструменты/тесты не изменены. Отдельный `at1_text_arena.*` не добавлен: без исполнения guest allocator через владельца runtime и preflight реальных controls такой файл был бы непроверенной оболочкой, а не решением ёмкости.

## 1. Привязка доказательств

Исходный ELF повторно проверен: `private/retail-files/SLPS_256.04`, SHA-256:

```text
2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15
```

Все private paths ниже относительно `/home/xipong/agent-work-main/builds/ArTonelicoNative/`. Использованы существующие `private/localization/native-text-hooks/bytes/*`, исходные bytes и EE-aware `private/generated/retail-2f0a3fe2-port-ipu1/unit_*.cpp`. Бинарник **не импортировался заново**, Ghidra/REA не запускались. Для file-backed PT_LOAD: file offset = VMA − `0xff000`; `.bss` не имеет соответствующего source-file payload.

Содержимое функций прочитано в translations, новые утверждения сверены с original instruction words. Generic-MIPS Ghidra не используется для восстановления EE/MMI. Диапазоны ниже полуоткрытые; это **проверенные spans, не обещание исходных function extents**.

| Original VMA span | SHA-256 исходных bytes |
|---|---|
| `0x13e4c0…0x13f6e4` — slots/lifecycle/setup | `0744c60b2a69212d5be218a7e3a5b5434a83b66d509953539472fd28586a0534` |
| `0x131a8c…0x131c2c` — text init/tick | `5a4897cded9dcad9f64ffe98803280341fb51a17b84d942b5367e7366d425444` |
| `0x1320dc…0x13233c` — ordinary glyph/line advance | `473906675a4fbc0f5e374b5043c5d32b9463064279c722da0e54b366976b3124` |
| `0x132510…0x1326d8` — completion/count | `d830bf9c3eb7770aa1cd6a69477b20edc6659343bbd72d3f6ca32e8e5b988c47` |
| `0x132af0…0x132e54` — measure | `44823b1dbd5c34d0640ab0b6b1161637113b47fabba269dc2457405ff3ffce17` |
| `0x3d6f50…0x3d7064` — original string copy | `ccab32cca5cb8d1184e52588262309bd8b47b8709d321409accb877a4fd28670` |
| `0x100388…0x100404` — heap wrappers | `5b5af64998f754364dc88bf975298f5a8e5f2ed9d7485141d660c5042ba117e2` |
| `0x3d4ec8…0x3d50f8` — allocation/free entries | `e35b0b5fd36c54e861cf3c3b7b101cb5d456c254bdebd235681dba33bdff3515` |
| `0x3d5c40…0x3d5ce8` — allocator locking | `5f436087d1309b594c07f9b04d05ed3a4140f50b6591b27c1b55f5e2548eb00e` |
| `0x195bf8…0x195ce8` — stack EVD caller | `084041531620806fe7cbf194f13c05d758c59a77143f81243ec20c465498b088` |
| `0x196030…0x1960b4` — second stack EVD caller | `f16f7db5bc895175601b056d5c4d6d9db65da3a4a143fda7143f0e44e1ebdaa1` |

Основные generated witnesses:

| File in `retail-2f0a3fe2-port-ipu1` | SHA-256 |
|---|---|
| `unit_0000.cpp` | `4566c21df23810deb4bb865c35c2b32dde770231827765a064b560fcd4eed9ba` |
| `unit_000C.cpp` | `0cdb320001361f4c284a4b169fb4998122697429742410763670cd10bacae09f` |
| `unit_000F.cpp` | `5f840dbd0db39c198329204287e5ef3f76c89d33241f94f7bc4f5a1700555c91` |
| `unit_0010.cpp` | `1e8d3164c7e3be462823609f080ad5c6e70ba72e552fd7f4049e8a383d5407b7` |
| `unit_00B5.cpp` | `ecd4d07c5c8a01d3bd717ef708cbc3f2bd7f4d648d975c25a66d86ecf9fe6d03` |

Старые private excerpts `dialogue-setup.generated.cpp.txt`, `string-draw.generated.cpp.txt`, `control-dispatch.generated.cpp.txt`, `main-cache-preload.generated.cpp.txt`, `source-evidence.json` остаются свидетелями из предыдущего mapped output; их хеши не подменены хешами нового port-ipu1 output. Контракты EVD identity/VM описаны в [native-text-hooks.md](native-text-hooks.md).

## 2. Реальное владение message slots

`0x13e4c0` и setup `0x13ed88` работают с `.bss`-массивом:

```text
base          = 0x00c3fb98
slot(i)       = base + i * 0x1e0,  i = 0…4
array end     = 0x00c404f8
current index = int16 [base + 0x960]  // сразу ПОСЛЕ пяти слотов
```

`0x13e4e4` задаёт stride 480; `0x13e510` (`2a2f0005`) ограничивает цикл пятью слотами. Инициализатор вызывает `0x131a8c(slot+0x40)` и ставит `int16 [slot] = -1`. Heap allocation/release для самих этих слотов **нет**.

| Offset от slot | Доказанное использование |
|---|---|
| `+0x00` | signed 16-bit activity/type; `-1` — свободен |
| `+0x04`, `+0x08`, `+0x0c` | setup сохраняет исходные presentation arguments; `+0/+4` участвуют в повторном выборе слота |
| `+0x10…+0x3f` | balloon/window state; `0x140310`, `0x140278`, `0x13f9e4` получают pointer сюда |
| `+0x40` | начало text object; первый word — указатель строки |
| `+0x5e` | `text+30`: обычных знаков на строку; setup выбирает 13, 20, 26 либо установленное значение |
| `+0x5f…+0x69` | `text+31…41`: видимость/typewriter/wait/effect state, отдельные от text bytes |
| `+0x72…+0xe9` | три native line arrays: `text+50/+90/+130`, по 20 halfwords |
| `+0xea/+0xec` | `text+170/+172`: вычисленные общие размеры |
| `+0xee/+0xf0` | `text+174/+176`: scale; инициализируются в 100 |
| `+0xf4` | destination исходного string copy |
| `+0x1de` | signed byte rank/order, **не часть текста** |

Очередь не состоит из одной «текущей строки». Setup может найти уже существующий slot по `+0/+4`, взять свободный, либо переиспользовать старший rank. `0x13ecd8` рекурсивно переставляет ранги других слотов; адрес `slot+0x1d0` там используется для доступа к **`+14` = rank**, а не доказывает начало какого-либо другого строкового буфера. `0x13efbc` (`a1e001de`) обнуляет rank нового current slot. Draw `0x13e954` проходит живые слоты в порядке rank 4…0. Update `0x13eaa8` освобождает слот записью `-1` в `+0` после balloon-close; `0x13f528/0x13f578/0x13f5e0/0x13f644` инициируют закрытие. Сохранённый pointer не обязан быть обнулён при освобождении.

Следствие для sidecar: владеть **поколением содержимого слота**, а не только current index. Нельзя освобождать память предыдущего сообщения при следующем показе, пока другой rank ещё отображается. Статический адрес слота не является идентичностью диалога.

### Что доказано и не доказано о внутреннем запасе

* Copy начинает с `+244`, rank находится в `+478`: строка с NUL-inclusive length 235 уже обязательно пишет в rank; length 237 пересекает следующий slot. **236 никогда не был безопасным лимитом.**
* Между `+244` и `+478` в рассмотренных прямых message/text consumers не обнаружено отдельного живого поля. Но native C array declaration/DWARF отсутствует, хвостовые padding bytes не доказаны, а поиск immediates не является полным alias analysis. Поэтому 234 — **верхняя граница**, не сертификат разрешённой записи.
* Оригинальный `0x3d6f50` — unbounded NUL copy. Он не знает размера message buffer. Его byte-tail `0x3d7040…0x3d7058` копирует до первого NUL; широкие ветки проверяют NUL перед полным store. Рассмотренный message destination имеет alignment 4 mod 8 и попадает в byte path.
* Из существующего smoke «не длиннее исходника» нельзя заключить, что любой более длинный перевод помещается. Нельзя также объявлять произвольную исходную строку безопасной только потому, что native copy не проверяет bounds.

Поэтому рекомендуемый расширенный путь **вообще не пишет translated bytes во внутренний массив**. Это снимает зависимость от неизвестного `sizeof(buffer)`, сохраняя исходный copy без изменений.

## 3. Точная producer → presentation точка

```text
EVD ordinal → record+0x14 → 0x13f444 → 0x13ed88
  original pointer сохранён в $fp ($r30)
  selected slot — $s1 ($r17)
  $s0 = slot+0xf4
  0x13f2e0: jal 0x3d6f50       // a0=$s0, a1=$fp; только ORIGINAL
  0x13f2e8: sw $s0,0x40($s1)  // поставить translated guest address В $s0 ДО этой инструкции
  0x13f2ec: jal 0x132af0       // a0=slot+0x40 в delay slot
  ... original update/draw/completion ...
```

Проверенные words: `0x13f2e0 = 0x0c0f5bd4`, `0x13f2e8 = 0xae300040`, `0x13f2ec = 0x0c04cabc`. В исходном generated unit уже есть label `L_0013F2E8` с первым `st32((c.r[17].w[0] + 64u), c.r[16].w[0]);`.

Контракт hook: зарегистрировать exact source record/descriptor generation, сверить оригинальные bytes/header/source hash, проверить `$fp` и что `$s1` — один из пяти slots. На miss/disabled **не менять ни одного регистра/байта**. На успех — только `$s0 = owned_guest_text_address`; затем выполнить родную store и measurement. `$s0` восстанавливается original epilogue. Если hook ставить только перед `0x13f2ec`, нужно уже переписать `[slot+0x40]`; это альтернативный seam, не второй обязательный hook.

Не подменять `record+0x14`, VM streams или EVD raw storage. Post-parse `0x196014` остаётся registration/readback, а `0x13f444` — identity observation. Текущий font worker реализует другой, промежуточный контракт — SAME-OR-SHORTER запись в raw EVD. При интеграции expanded mode этот raw write должен быть отключён владельцем модуля, иначе исходный источник уже не immutable. Нельзя просто снять проверку длины пакета и оставить старый writer.

Перехватить **generated label**, а не только глобальный dispatch: прямые unit calls/local gotos обходят dispatch hook. Изменение `c.pc` в void observer не пропускает original instructions. Для предложенного repoint original instructions вообще не требуется пропускать.

## 4. Замкнутость текстовых consumers и отдельные ограничения

Обозначение `T = slot+0x40`, `S = [T]`, временный draw/measure context `C` лежит на guest stack.

| Consumer | Что реально читает/изменяет; значение для расширения |
|---|---|
| `0x131a8c` init | Сбрасывает `T` pointer, fields/counters; за text object не выходит при инициализации. Не выделяет текст. |
| `0x132af0` measure | Берёт `S` из `T`, сканирует controls через `0x133128` в measure mode, ordinary pair учитывает как один знак. Заполняет `T+50/+90/+130`, `T+48`, `T+170/+172`. Поэтому repoint должен произойти **до него**. |
| `0x13233c` draw | Берёт тот же `S`, сначала preload `0x131318`, затем control dispatch и ordinary step `0x1320dc`; на конце flush `0x131c2c`. Layout не заменяется одной новой draw-функцией. |
| `0x131318` preload | По всей строке вызывает classifier; ordinary char → cache lookup/fill. Cache хранит двухбайтовый code+bank, **не pointer на перевод** (`0x1313c4…0x1313e8`). |
| `0x131598`, `0x13153c`, `0x131440` | Читают двухбайтовый pair; missing Russian fill покрывает текущий font-модуль. Guest heap pointers проходят его RAM-span guard; aperture pointers пока **не проходят**. |
| `0x131f64`, `0x131f14`, `0x131c2c` | Cache hit → batch; miss → flush и непосредственный glyph packet. В просмотренной ordinary цепи межкадровое хранение source string pointer в glyph cache не найдено. Это не доказательство всех UI callbacks. |
| `0x1320dc` ordinary step | Увеличивает `C+48` (видимые обычные знаки) и сравнивает с `ld8(T+31)+1`. Позиция растёт на legacy fixed advance/scales, не на GDI proportional advance. `C+52` считает колонки. Wrap вызывает `0x132218`. |
| `0x131b38` frame tick | `T+31` — byte visible count, увеличивается до 255; `T+32/+33` — pacing. Wait/effect поля `T+34…41` также byte. Простое увеличение allocation их не расширяет. |
| `0x1326a0` count | Считает **signed-negative lead bytes**, перепрыгивая пару; ASCII пропускает по байту. Это не UTF-8/scalar counter. |
| `0x132510` fast-forward | Вызывает count и сужает результат в `st8(T+31)`; при 256 результат становится 0. |
| `0x132584` completion | Сравнивает `ld8(T+31)` с count; для >255 обычных glyphs конец может никогда не наступить. |
| `0x1325d0` positioning | В alignment branches отдельно вызывает тот же count; draw-only extension его не меняет. |
| `0x1329f4` line count | Отдельно сканирует classifier/line width. Прямые source callers `0x11d9d8`, `0x1413ec`; это ещё один UI consumer, не доказанный путь данного dialogue slot. |
| `0x132e54` extent | Читает измеренные размеры/scale; его использует balloon draw `0x13e814`. Размеры нужно получать из того же перевода. |

### Line array overflow — точный механизм

`0x132b28` обнуляет по 20 halfwords по offsets `T+50`, `T+90`, `T+130`. `0x132218` увеличивает byte line index в `C+28` **без `index<20`**, затем при measure пишет y следующей строки в `T+50+2*index`. При `index=20` это **`T+90`**, начало width array. Дальнейшие записи продолжают пересекать соседние поля. На обычном тексте wrap зависит от `T+30` и kinsoku helper `0x130adc`: нельзя заменить реальный расчёт на `ceil(chars/13)`.

Нужен preflight до вызова original measurement, а не проверка испорченного объекта после него. Preflight должен повторять решения native classifier/ordinary wrap/kinsoku/CR и учитывать layout-changing controls. Максимум 19 line advances из исходной строки с index=0, включая завершающий `CR`. Полезный экранный предел/высота balloon — отдельный presentation constraint; «20 безопасных индексов» не означает хороший вид двадцати строк на экране.

### Controls: что сохраняется и где пишется state

* Classifier `0x132fec` использует 25 исходных entries, consumed lengths и специальный `#`; сравнения идут через `0x3d7350` (legacy `strncmp`), длина prefix через `0x3d7064`. `0x130adc` тоже вызывает compare. Для normal RAM allocation нужно оставить читаемый padding для wide compare/lookahead, не размещать NUL у самой границы allocation.
* `CR` → `0x132218`. Color/RG/AL handlers меняют временное `C`, а не source string. `SC` меняет `C+60/+62`. Масштабирование не превращает фиксированную ширину в пропорциональную.
* `IM` (`0x133304`), scale branches и `TG` paths содержат indexed halfword writes в line geometry и обновления `C+16/+52`. Их нельзя игнорировать при line/extent preflight, даже если bytes control остались исходными.
* `VB/WF` branches в `0x13353c…0x133584` меняют persistent `T+38…41`. `TGXY` меняет GP state. `#` branch `0x1337dc` меняет `T+34/+35/+37`, копирует variable ASCII span в локальный 256-byte scratch и вызывает альтернативный TIM-font measure/draw (`0x11a22c`, `0x119a54`). Это не обычный русский glyph consumer.
* В просмотренном dispatcher нет store обратно в source string: persistent writes идут в `T`, временные — в `C`/stack, глобальные — в известные GP/font slots. Поэтому immutable translation allocation подходит **для этой рассмотренной цепи**. Это не доказательство произвольных menu/battle text consumers.
* Начальный безопасный admission domain для expanded adapter можно ограничить ordinary двухбайтовым текстом + `CR`/проверенными color controls. `F/#` текущий compiler уже отвергает. Остальные controls разрешать только после реализации их preflight, либо честно отказывать **всей целевой записи до mutation**. Сохранение opaque bytes само по себе не является доказательством geometry safety.

## 5. Существующий legal guest allocator: точная ABI

Вместо выдуманного spare RAM range доступна уже используемая игрой allocation:

| Entry | ABI и bound evidence |
|---|---|
| `0x100388` | wrapper: `a0=alignment`, `a1=bytes`; JAL `0x3d4ec8` в `0x100390`; возврат guest pointer в `v0`, 0 на allocation failure |
| `0x3d4ec8` | берёт global heap context из `[0x008fb7f8]`, передаёт alignment/size в `0x3d4ef0`; для alignment≤16 переходит в `0x3d5350` |
| `0x1003a4` / `0x3d50b8` | обычная allocation: `a0=bytes`, `v0=pointer`; lower entry `0x3d5350` |
| `0x1003c0` | game free wrapper: `a0=guest pointer`, дополнительно пропускает reserved interval `[*(0x00acd664), *(0x00acd668))`; за его пределами вызывает `0x3d50d8` |
| `0x3d50d8` | `a0=pointer`; берёт тот же heap context и переходит в `0x3dbf38` |

Reachability — не предположение по имени: original resource path имеет JAL `0x100388` в `0x102300` и `0x102434` с `a0=16`; resource parser освобождает временный resource через wrapper. В полном `.text` обнаружены 106 прямых calls к `0x100388` и 136 к `0x1003c0`. Нужные labels действительно присутствуют в существующих `unit_0000`, `unit_00B5`; это **статическая AOT coverage**, не выполненный allocation test.

Allocator не является host `malloc`: он пишет guest heap metadata и вызывает lock/unlock `0x3d5c40/0x3d5c98`, которые читают/меняют EE interrupt state через `0x343bb0`, `0x34c108`, `0x34c158`. Поэтому нельзя «для удобства» вызвать generated allocation на копии `Cpu` или подменить только `c.pc` внутри текущего observer.

### Минимальный runtime seam, который остаётся владельцу runtime

В `private/runtime-port/runtime/src/kernel.cpp:203–232` **уже есть** internal `run_guest(Cpu&, address, a0,a1,a2,gp,a3)`: сохраняет `ThreadContext`, устанавливает kernel-owned stack `0x80000`, return sentinel, выполняет dispatch до возврата и восстанавливает context/CP0 status. Он не экспортирован и предназначен для guest callbacks. Не объявлять его автоматически безопасным generic allocation API.

Самое маленькое расширение на стороне runtime — узкий проектный wrapper **только allocate/free text** около этого существующего helper, а не новая VM/host allocator:

* Вызывать только на emulation thread, вне handler и вне heap critical section; exact retail/heap initialization binding обязателен. Использовать существующий callback stack, не «свободный» стек/глобальный RAM диапазон.
* Allocate: actual guest entry `0x100388`, `(a0,a1,a2,gp)=(16, padded_blob_bytes, 0, 0x00a7ea70)`; free: actual guest `0x1003c0`, `(a0,a1,a2,gp)=(blob_base,0,0,0x00a7ea70)`.
* Предпочесть **один immutable blob всех подготовленных переводов**, а не malloc/free на каждый кадр. Индекс host offset→guest pointer, проверка size arithmetic, NUL и ≥16 zero padding у каждой записи. Размещать весь span в normal guest RAM; validate return/base/end и non-overlap с ELF, slots, текущим stack/owned runtime regions, а не маскировать плохой pointer в 32 MB.
* Первая allocation может происходить при первом matched setup до публикации `S`. Explicit continuation PC — `0x13f2e8`; нельзя сохранять случайное/stale `c.pc` как точку возврата. Результат allocation проверить до изменения `$s0`.
* Wrapper должен гарантировать восстановление всех guest call-visible registers, HI/LO/SA/FPU/status, неизменность thread/wait identity и завершение на sentinel. Выполненная работа расходует настоящий runtime budget/time; не откатывать clock и не списывать allocator как «бесплатный». Bounded failure/exit обязателен: существующий `run_guest` сам повторно выдаёт budget и не является гарантией bounded completion.
* Пока перечисленные свойства не проверены на настоящем generated allocator + runtime harness, это **кандидат integration seam**, не готовая функция. Вызов напрямую из observer без такого gate не разрешён.

Ownership: blob принадлежит localization session от успешной allocation до полного прекращения EE consumers. Все пять slots ссылаются на него; bytes никогда не перемещаются/не перезаписываются. Event reload/nested return инвалидирует **source identity registry**, но не освобождает blob, пока старые slots ещё живы. Больше одного blob/version за session не публиковать без отдельной политики удержания старых references.

Важное уточнение: два рассмотренных EVD callers выделяют raw EVD **на guest stack**, не в heap: `0x195c34…0x195c40` и `0x196084…0x196090` округляют resource size до 16 и делают `sp -= size`; descriptor находится в caller frame, record array — `fp+0x5b30`. Парсер получает `a2=sp`. Нельзя считать EVD «долгоживущим heap block», расширить его tail host-записью или оставить pointer после возврата caller. Отдельный process-lifetime translation blob убирает эту зависимость.

Reset/save policy для первой интеграции: **cold boot only**, как у текущего font adapter. Запретить quick save/load, startup state load и in-process warm reset **до изменения EE/RAM или registry**, не только в CLI. Memory-card files/game saves этим не отключать. При нормальном shutdown можно освободить blob после detaching/reset всех message consumers через legal guest free, пока heap ещё действует; при завершении всего процесса отдельный free не обязателен. Не вызывать guest free после уничтожения heap и не очищать только host registry при сохранённых guest pointers. Если нужны savestates позднее — сериализовать blob ownership/identity и registry/generations вместе с RAM; текущая RAM-only serialization этого не делает.

## 6. Почему не выбран runtime-owned address aperture

Это рассмотренная альтернатива, а не предложение захватить произвольную RAM. В shared/runtime `memory.hpp:51–55` fast обслуживает physical RAM `<32 MB` и scratchpad; остальные адреса идут в slow helpers. `memory.cpp:184–188` задаёт physical aliases; `ram_mirror` затем **заворачивает любой physical address `<0x10000000` в 32 MB**. Поэтому «новый текст с `0x02000000`» испортит существующий RAM alias contract. Также нельзя просто увеличить `g_ram`, сохранив эту маску.

Если guest allocation seam окажется непригоден, возможен **явно зарегистрированный synthetic address interval**, например positive virtual `0x60000000…` (сейчас `physical(a)=a`, Region::None; не physical RAM), но только при следующем полном контракте:

* Это новый runtime address domain, не свободная guest RAM. Регистрировать точные immutable blobs/length/padding/identity; не отдавать host pointer в guest. Валидные внутренние offsets сохраняют обычную арифметику; проверить start/end/overflow для **всей ширины** доступа.
* До `physical()/ram_mirror()` проверять synthetic ownership в `load_fast<T>` и `store_fast<T>`; отдельно — `slow_ld128/slow_st128`, которые обходят эти templates. Inline `fast()` трогать не требуется, **только если** synthetic addresses гарантированно не попадают в RAM/scratchpad fast domain.
* Обслуживать ld8/16/32/64/128, а также unaligned lwl/lwr/ldl/ldr через их реальных helpers; wide libc compare/read может читать padding. Store в зарегистрированный read-only span — явный fatal/refusal, не незаметная запись в RAM/mapped IO. Прочие адреса должны побитно сохранять старое разрешение/alias semantics.
* Текстовая consumer closure выше идёт через memory helpers, но любые HLE bulk-copy/raw `g_ram + (address & mask)` обходы необходимо отдельно запретить/адаптировать. Не объявлять общий closure всех runtime subsystems. К этому synthetic span не должны обращаться DMA/IOP/VU или opcode fetch.
* В font adapter сейчас `span(a,2)` принимает только normal RAM (`at1_text_overlay.cpp:109,274`). Для aperture нужно отдельное bounded **text-read** API; не ослаблять RAM bounds у descriptor/cache destinations.
* Не допускать reuse адреса пока существует pointer прежнего поколения; стабильное хранение/удержание до process end — самая маленькая первая политика. Сохранение/загрузка должны fail **до** RAM mutation либо сериализовать allocations и ownership. Не подмешивать новые bytes к старому save с теми же numeric pointers.

Это больше runtime поверхности, чем один legal heap blob, и не устраняет 255-glyph/20-line ограничения. **Если невозможно оставить прежние RAM/KSEG/uncached/scratchpad aliases побитно прежними или замкнуть все реально используемые readers, aperture следует отвергнуть**, а не выдавать fallback в замаскированный RAM. В текущей задаче реальный guest allocator найден; оснований начинать с aperture нет.

## 7. Минимальные интерфейсы и обязательная проверка

Не вводить новый формат сценария. Достаточны три границы, реализуемые текущими владельцами:

```text
prepare(source_identity, typed_UTF8_segments, source_controls, font_binding)
    -> immutable legacy_bytes_with_NUL, glyph_count, native_layout_preflight
allocate_session_blob(Cpu&, prepared_messages)
    -> owned_normal_guest_base + checked offsets, либо явный отказ
select_at_13f2e8(Cpu&, descriptor_generation, original_$fp, slot_$s1)
    -> optional owned_guest_address; на успех записать только $s0
```

`prepare` не использует original byte length как target capacity. Строгий CP932 lowering/русские tiles остаются у font owner. Native limit admission и layout preview должен считать инструмент, а не человек. Не поддержанные scalar/control/line overflow/255 overflow отвергаются до allocation/publication, с record ID и причиной. Не заменять на `?`, не усекать, не менять choices/branch targets. Автоматическую пагинацию нельзя считать готовой, пока не доказан seam ожидания VM до последней страницы с сохранением controls/voice/skip/completion.

Минимальная матрица для интегратора (здесь **не выполнена**, готовых passing runtime proof нет):

1. **Producer/copy:** перевод длиннее source, но admitted; EVD/raw/records/VM побайтно прежние; до `0x13f2e8` original copy содержит original; после native store `S` указывает в отдельную allocation. Неизбранный record/no-op — прежние bytes/regs.
2. **Native consumers:** один и тот же pointer наблюдается у measure/preload/draw/count/fast-forward/completion; русский cache fill, dirty flag и balloon extent проверены отдельно. Это не только arena unit test.
3. **255 boundary:** 254/255 admitted и доходят до native completion; 256 отвергается заранее. Fast-forward не оборачивает счётчик, `WF/VB/#` отрицательные/поддержанные cases различены.
4. **Line boundary:** indices 0…19 сохраняют guards/table isolation; 20-й advance, trailing `CR`, auto-wrap с kinsoku и layout-changing control не допускаются к original measure. Проверка только явных `CR` недостаточна.
5. **Allocation/bounds:** actual guest allocator success/failure, padded exact end, alignment, addition overflow, source drift; никаких writes в slot tail/next slot; failure не публикует half-constructed pointer и не меняет VM. Перед свободным возвратом подтвердить normal RAM span без alias masking.
6. **Lifetime:** пять одновременно живых ranks, replacement/reuse current slot, close/background draw, nested EVD caller return/stack reuse. Старый translation blob не освобождается при истечении source descriptor.
7. **Guest-call ABI:** exact continuation/resume PC, все registers/HI/LO/FPU/status, budget/time accounting, handler/reentrancy refusal, bounded dispatch failure и heap metadata integrity. Wrapper на `Cpu` copy не считается passing реализацией.
8. **Reset/save:** startup state load и quick save/load отвергнуты до mutation; обычные memory cards доступны; cold restart не сохраняет host ownership прежнего процесса.

Для возможного aperture дополнительно нужны все размеры/unaligned reads, end-crossing, read-only stores, guard pages, stale addresses, отрицательные обычные RAM/KSEG/uncached/scratchpad/IO aliases, raw-HLE обходы и отсутствие cross-boundary fallback. Одного теста нового `read()` недостаточно.

### Остаточный blocker, точно

Не отсутствуют ни точка подмены, ни способ получить legal guest memory: **`L_0013F2E8` + normal guest allocation `0x100388` найдены и source-bound.** Не хватает **runtime-owned checked invocation allocation/free** и **preflight layout/byte counters до native measurement**. В текущем smoke их нет, а автоматически расширять его пакет/raw writer опасно. До этих двух небольших, но реальных интеграций расширенный текст не следует включать. После них поддержка длиннее японского original не зависит от неизвестного внутреннего размера slot buffer и не меняет сценарий/результаты выбора.
