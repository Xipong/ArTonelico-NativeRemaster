# Русский proportional advance: минимальный source-bound контракт

## Решение для владельца V2 — сначала это

**У измерения и ordinary draw нет общего advance-helper.** Минимум — две прямые generated-label вставки: **`L_001321D4` (draw) и `L_00132CD8` (measure, ветка без autowrap)**, меняющие только `$t7/r15`, плюс подготовка pixel-wrapped строки в уже существующем post-copy seam **`L_0013F2E8`**. Сохранять native glyph quad/UV, classifier, CR-handler, typewriter и completion. Метрики брать из **того же Windows GDI glyph/TTF/profile**, что даёт bitmap, а не из ширины чёрных пикселей.

Для самого узкого варианта заранее вставлять `CR`, сохранять исходные controls и выставлять **только этому переведённому `T` поле `T+30=255`**, причём preflight обязан доказать **не более 254 ordinary pairs между любыми CR/NUL**. Это не универсальный флаг отключения wrap: отсутствие native autowrap следует именно из строгого `<255`-инварианта. Всего сообщение по-прежнему ограничено **255 ordinary pairs и индексами строк 0…19**. Ветка measure `L_00132C0C` тогда недостижима. Если не вводить этот инвариант, нужны третий advance seam и согласованная замена всех трёх wrap-алгоритмов ниже.

**Ещё обязательна привязка ink к pen:** нынешний rasterizer центрирует каждую black box в 24-пиксельной tile (`x=(24-gmBlackBoxX)/2`). С таким bitmap один callback advance не воспроизводит GDI spacing. Для русских tiles использовать `gmptGlyphOrigin.x` от общего pen, без горизонтального ресайза; bounds проверять до публикации. Японские/Hymmnos/icon bitmaps и их advance не менять.

Это **план интеграции, доказанный статическими исходными словами и EE-aware translations**, не реализованный runtime patch и не passing gameplay proof. Пагинация, choices, TIM-font `#`, полный Unicode и вся локализация этим не решены. Изменён только этот новый документ; runtime/font/compiler/instrumenter не редактировались.

## 1. Привязка и единицы

ELF: `builds/ArTonelicoNative/private/retail-files/SLPS_256.04`, повторно проверенный SHA-256:

```text
2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15
```

Ниже private paths относительно `builds/ArTonelicoNative/private/`. Прочитан `generated/retail-2f0a3fe2-port-ipu1/unit_000C.cpp` (SHA-256 `0cdb320001361f4c284a4b169fb4998122697429742410763670cd10bacae09f`), а также `unit_000F.cpp`, `unit_0010.cpp` и существующий `localization/native-text-hooks/bytes/`. Words сверены непосредственно с ELF; file offset = VMA − `0xff000` только внутри file-backed PT_LOAD. Новый generic-MIPS импорт/компиляция/игра не запускались.

Обозначения:

* `slot = 0xc3fb98 + i*480`, `i=0…4`; `T=slot+0x40`, `S=ld32(T)`.
* `C` — временный draw/measure context на guest stack. `C+36` — **текущий** pointer, `T+0` — **начальный** pointer того же текста.
* Координаты/размеры — **1/16 экранного пикселя**, не число символов. Native extent `0x132e54` переводит измеренный размер через `>>4`.
* `D=ld16(T+22)` — ширина полного glyph quad, `H=T+24` — высота; `G=T+26` — межзнаковая добавка, `V=T+28` — межстрочная. `C+60/+62` — local scale (%); `T+174/+176` — общий scale (%).

**Не зашивать D=384 даже при 24×24 atlas.** Init `0x131ac4` задаёт `D=H=288`; dialogue setup `0x13f294` вызывает `0x140360`, затем `0x13f29c` сдвигает результат на 4 и stores в `slot+0x56/+0x58 = T+22/+24`. `0x14036c=0x24020016` по умолчанию возвращает **22**, а branch может взять положительное значение через `[0x58eff4]+308`. Atlas tile 24×24 и экранный quad — разные размеры. Фактический `D/H` читать и привязывать при setup, а не выводить из семейства шрифта/PNG.

## 2. Ordinary step, measure и lineCount: точная геометрия

### Draw ordinary `0x1320dc`

ABI на входе: `$a0=render packet context`, `$a1=T`, `$a2=C`. После prologue: `$s1/r17=T`, `$s0/r16=C`.

1. `C+48` увеличивается один раз на ordinary pair; видимость проверяется против `ld8(T+31)+1` (`L_00132100/110`). При превышении выходит с `v0=1`, **без draw/advance**. Не переносить metric hook перед этой проверкой и не менять этот счётчик.
2. Читает pair из `[C+36]`. ASCII space и `81 40` пропускают glyph emission; остальные идут через `0x131f64`. Все эти случаи затем увеличивают **`C+52` на 1**, не на pixel width (`0x132150/154`).
3. `0x132158=0x922e001e`, `0x13215c=0x01ee782a`: если `C+52 < ld8(T+30)`, переход на `L_001321B0`; иначе lookahead pair `current+2` → `0x130adc`. Kinsoku hit или следующие ASCII `CR` удерживают текущую строку. Иначе `0x1321a0=0x0c04c886` вызывает line advance `0x132218` и **не исполняет обычное прибавление x после последнего glyph строки**.
4. Normal advance:

```text
scaledGlyph = trunc(D * ld16(C+60) / 100)
C.x += trunc((G + scaledGlyph) * ld16(T+174) / 100)
```

`C.x=ld32(C+16)`. `L_001321D4` уже имеет `$t7=scaledGlyph`, `$t6=G`, `$t5=100`; последующие оригинальные инструкции делают остальное.

### Measure `0x132af0` — ДРУГОЙ ordinary implementation

После prologue `$s0/r16=T`, `C=$sp/r29`; current pointer в `[sp+36]`. Вызывает общий **control dispatcher** `0x133128` с measure mode `a4/r8=1`, но ordinary draw helper **`0x1320dc` не вызывает**.

* `0x132bc4…0x132bd8` увеличивает `C+48/+52`.
* `0x132bdc=0x920e001e`, `0x132be0=0x01ee782a`, `0x132be4=0x15e00034`: сравнивает **колонки** с `T+30`.
* Normal path `L_00132CB8…L_00132CD8` и threshold path `0x132bec…L_00132C0C` **дублируют** `D*localScale/100`, затем делают `C.x += G + scaledGlyph`. Measure не применяет `T+174` здесь; общий scale применяется потребителями измеренного extent.
* Threshold path **сначала прибавляет ширину текущего glyph**, обновляет line-height, потом вызывает kinsoku на `current+2`. Если next=`CR` или NUL, автоматического `0x132218` нет; иначе вызывает его из `0x132ca8`. Это отличается от draw на последнем glyph: draw не проверяет next=NUL перед line advance.
* Finish `0x132d58=0xa5ee005a` сохраняет последний `C.x` в `T+90+2*line`. Общая постобработка `0x132d70…` убирает последний `G`, только когда width>G; `T+170` получает max width, `T+172` — суммарную высоту, `0x132e2c=0xa60f0030` ставит `T+48=lineIndex+1`.

**Следствие:** менять только draw, только GDI font либо только `T+22` нельзя. `T+22` одновременно задаёт quad width, старый advance, alignment и layout-changing controls; его уменьшение сожмёт bitmap и затронет не только трекинг.

### Line advance `0x132218` — общий для CR/автопереноса

ABI `$a0=T`, `$a1=C`. `0x132218/21c/220` (`90af001c/25ef0001/a0af001c`) увеличивает byte `C+28` без upper-bound check. Если `T+48!=0`, берёт измеренное y строки из `T+50+2*index`, масштабирует и прибавляет `T+12`. В measure (`T+48=0`, mode byte `[gp-31408]=1`) дописывает width/height/y native arrays. `0x132328=0xa5ee0032` пишет y новой строки; `0x132330=0xacaf0010` сбрасывает x к `C+40`, `0x132338=0xaca00034` сбрасывает колонки.

Таблицы `T+50/+90/+130` имеют по 20 halfwords. Новый lineIndex=20 уже адресует соседнюю таблицу. Guard нужен **до measure**, включая исходные и вставленные CR, пустые строки и завершающий CR. Высота 20 строк не доказана пригодной для balloon/экрана.

### LineCount `0x1329f4` — третья, счётная версия wrap

ABI `$a0=T`. `$s1=T`, `$s0=current pointer`, `$s3=column count`, `$s2=completed line count`. `L_00132A6C` читает `T+30`; `0x132a70=0x026f782a` сравнивает колонки. Threshold → `0x130adc(current+2)`; next=`CR` подавляет autowrap, **NUL отдельно не проверяется**. CR classifier result=0 сбрасывает колонки и увеличивает число строк. В конце возвращает completed + `(columns>0)` (`L_00132AC0`), поэтому trailing CR/empty не обязаны давать то же число, что `T+48`.

Прямые source callers известны в `0x11d9d8`, `0x1413ec`; что это обязательные consumers именно текущего message slot, не доказано. При варианте «явные CR + каждая строка<255 + T+30=255» он естественно считает те же break-позиции **без нового hook**. Не заменять его результат без сохранения native empty/trailing-CR semantics.

### Kinsoku `0x130adc` — не word wrap

ABI `$a0=pointer на следующие два bytes`, `v0=1` при совпадении. `0x130b28/2c` (`3c0f0059/8defddb0`) читает NULL-terminated pointer table **`0x58ddb0`**. `0x130b50=0x0c0f5cd4` вызывает compare `0x3d7350` с `a2=2`. Проверяет перечисленные японские punctuation pairs, не ширину/пробелы/русские слова. Для неизменённого native path привязывать живую таблицу и padded lookahead; не менять её глобально ради русского.

## 3. Точные advance seams: что передать и что менять

Вставлять **перед первой инструкцией label**, сохраняя её исполнение. Это observer, который не возвращает `true`/не завершает guest function. Все пути miss побитно сохраняют регистры/RAM. Dispatch-only hook недостаточен: существуют direct calls/local gotos.

| Label / source word первой инструкции | Точный context | Разрешённая замена |
|---|---|---|
| **`L_001321D4`, `0x01cf7021`** (`addu t6,t6,t7`) | `T=r17`, `C=r16`, glyph pointer=`ld32(C+36)`, localScale=`ld16(C+60)` | **r15/t7** = новый scaledGlyph. Сохранить r14/t6=G, r13/t5=100; родной outer scale остаётся. |
| **`L_00132CD8`, `0x01af6821`** (`addu t5,t5,t7`) | `T=r16`, `C=r29`, glyph pointer=`ld32(sp+36)`, localScale=`ld16(sp+60)` | **r15/t7** = тот же scaledGlyph. r13/t5=G не трогать. Это минимальный второй hook для explicit-CR режима. |
| `L_00132C0C`, `0x01af6821` | Те же `T=r16`, `C=r29`; threshold branch | Тот же r15, **если вообще допускается native threshold path**. В минимальном режиме запрещён admission-инвариантом, не «забыт». |

Одна host pure callback, вызываемая в двух/трёх местах:

```text
translated_scaled_advance(T, currentGuestPairPtr, localScale, nativeScaledGlyph)
    -> nativeScaledGlyph на non-owned/non-Russian glyph;
       trunc(A * localScale / 100) для admitted Russian/translated blank.
A = trunc(gmCellIncX * D / 24)   // GDI tile pixels -> native quad coordinate units
```

`gmCellIncX` — advance из фактического `GLYPHMETRICS` exact selected glyph, не `gmBlackBoxX`. `D` — исходный неизменённый `T+22`, потому что UV покрывает все 24 texels. При D=384 получается `16*gmCellIncX`; при другом D эта нормализация обязательна. Умножения считать checked wide arithmetic, округление одинаковое в planner и обоих callbacks. Не вводить kerning между pairs в первой реализации; basic Cyrillic без combining marks не требует новой shaping pipeline.

Самый узкий admission: color controls + CR, `C+60/+62=100`, `T+174/+176=100`, `G=0`, положительные привязанные `D/H`, **`ld32(T+4)&15==0`** (left alignment). Значения проверить на реальном setup, а не утверждать, что они всегда такие. При необходимости ненулевой G/scale расширять с точным integer rounding выше и native final-gap correction, не незаметным fallback. Center/right `0x1325d0` вычисляет count*(D+G), а не measured width: **их нужно отвергать или отдельно адаптировать**. Изменение одного advance это alignment не исправляет.

## 4. Quad positioning и ink: почему quad сужать не надо

* Cache-hit leaf **`0x131f14`** получает `(a0=render,a1=T,a2=C)`; `0x131f28=0x78cf0010` — EE `lq` из `C+16`; `0x131f2c=0x7dcf0040` — `sq` в `C+64+16*queueIndex`. В entry сохраняются **x,y,cache index,line index**, не исходный string pointer. Пропорциональный pen, уже накопленный в `C.x`, попадает в очередь без нового quad-position hook.
* Batch flush **`0x131c2c`**: `s1=T`, `s0=C`. В `L_00131DB4…` и `0x131e94…` top-left x берётся из queued entry `+0`; right x = queued x + `trunc(D*localScale*Tscale/10000)`. `0x131e70=0x962e0016` читает D, **не advance**. UV 24×24 рассчитываются из cache index/21 и остаются прежними.
* Miss/direct path **`0x131f64`** имеет те же T/C. `0x131fb4…` берёт `C.x` в static first vertex; `L_0013203C` (`0x962f0016`) читает D для right vertex. `L_00132064` (`0x8d8eded0`) начинает прибавление x, `0x13206c=0xad6fdee0` пишет right x. Bitmap/quad width остаются полными, advance может быть меньше за счёт прозрачной части tile. Проверять и hit, и miss: одной пачки недостаточно.

Предпочтительное дополнение font owner: при rasterization **только 66 русских letters** поместить grayscale ink в `tile.x = gmptGlyphOrigin.x`, `tile.y=baseline-gmptGlyphOrigin.y`, сохранив естественный размер bitmap. Запомнить gmCellIncX/blackbox/bearing рядом с tile. Negative bearing, ink outside [0,24), неверный face/weight/em, zero/отрицательный advance — refusal до публикации либо отдельно спроектированный pen-padding контракт. Не центрировать каждый glyph независимо и не ресайзить PNG.

Альтернатива при неизменяемых центрированных tiles потребует per-glyph x-offset **и в queued, и в miss path**: `(gmOrigin.x - centeredTileX)*D/24`; надо сдвигать обе стороны quad одинаково, **не C.x**, иначе advance исказится. Это больше seams и хуже минимального исправления rasterizer.

Граница языков: callback активируется по owned **T/S**, а не по глобальному font bank. Для Japanese/Hymmnos/unknown pairs возвращать оригинальный nativeScaledGlyph; `F/#/IM/TG/SC/...` в минимальном режиме отвергать всей записью. Для lowered пробела `81 40`, который ordinary draw уже не рисует, можно использовать отдельный GDI **U+0020** advance только внутри выбранного русского target. `GGO_METRICS` может успешно вернуть bitmap size=0: это нормально для пробела, не missing outline. Если важен исходный U+3000 в смешанном тексте, нужен byte-offset semantic map/явный target policy, иначе сохранять full-width. Японскую punctuation/Latin full-width tile нельзя просто продвигать узким GDI advance: её ink остаётся full-width. В первом варианте оставить ей родную ширину; перенос при этом считать эту реальную ширину. «Полностью пропорциональная латинская пунктуация» потребует отдельного glyph/cache contract и здесь не обещана.

## 5. Explicit CR: самый маленький рабочий wrap-контракт

В **`L_0013F2E8`**, после original copy, но **до** `sw s0,64(s1)` (`0xae300040`) и measure JAL `0x13f2ec=0x0c04cabc`:

1. Использовать уже доказанные source identity/generation/slot/FP/source-copy guards V2. Считать `T=slot+0x40`, сохранить исходные `N=ld8(T+30)`, D/H/G/V/alignment/scales. Bounds строки и glyph coverage обязательны.
2. Из канонического lowered target построить host layout plan **по реальным GDI advances этого exact font**. Планировать в native fixed coordinates, не в HD/backbuffer pixels: HD upscale не меняет guest wrap. Для plain G=0 разумная верхняя ширина исходной сетки — `W=N*D`; если нужен более узкий usable balloon, задать и проверить его явно. Не выводить W из числа букв или растянутой screenshot.
3. Разбивать по пробелам/границам слов; U+2028 и исходные CR — hard breaks. **Сохранять исходные opaque controls byte-for-byte и в прежнем порядке относительно текста**. Можно вставлять CR после boundary-пробела, оставляя его в byte stream (typewriter count не меняется; trailing blank входит в line width). Заранее проверять line width с этим пробелом. Иной вариант с удалением boundary-пробела требует явного lowering policy и пересчёта всех counters. Длинное неразрывное слово — диагностический отказ или явно выбранный character-break; не переполнение/усечение/тайная пагинация. Не вставлять CR внутри native pair/control.
4. До guest write проверить: всего ordinary pairs ≤255; **каждый CR-delimited run ≤254 pairs**; не больше 19 line advances; trailing/source CR тоже учитываются; все line widths/heights/sums помещаются в native halfwords. Ink-right, не только pen advance, должен помещаться в выбранный W с учётом GDI bearings/quad mapping. Не добавлять искусственный trailing CR. Размер NUL-inclusive layout+padding в allocation проверять отдельно.
5. Только после полного успеха скопировать layout bytes в owned guest span, сохранить slot binding/план и **поставить `T+30=255`, `$s0=layoutPointer`**. Оригинальные store+measure выполняются. Не менять T+22/24/26, visible count, VM/EVD. Miss/failure до публикации оставляет исходные bytes/regs/column limit. Для ранее опубликованного metric-mode неожиданная потеря guards — fatal/refusal всей сессии, не по-глифовый откат в fixed width после уже выполненного measurement.

Почему это замыкает wrap: ordinary pairs увеличивают C+52 ровно на 1; permitted controls его не увеличивают; CR обнуляет. Максимум 254 <255, поэтому draw идёт на `L_001321B0`, measure — на `L_00132CB8`, lineCount пропускает threshold. **Kinsoku не вызывается для автопереноса**; японский kinsoku остаётся нетронутым для всех других T. CR использует один native line helper и те же native arrays. Typewriter/count/completion видят **одни и те же окончательные guest bytes**; вставленный ASCII `CR` не добавляет ordinary pair в `0x1326a0`.

Если вместо preinserted CR делать pixel-wrap непосредственно в native loops: draw решает wrap уже **после glyph emission**, measure уже прибавил glyph width, lineCount имеет только columns. Нужны новые одинаковые lookahead/word-boundary decisions, CR suppression и lineCount adaptation во всех трёх. Простая замена `columns>=N` на `x>=W` не даёт word wrap и не чинит last/NUL различия. Этот вариант больше минимального; третий metric hook `L_00132C0C` сам wrap не исправляет.

## 6. Изоляция перевода и lifetime без взрыва guest heap

Не использовать свободный bit в T: не доказано, что он свободен. Host sidecar:

```text
SlotMetrics[5] = {slotGeneration, T, exact S, layoutByteLength,
                 targetIdentity, font/profile identity, D/H/G/V/scales, plan}
lookup(T,current) succeeds iff T == slot(i)+0x40,
    slot active, SlotMetrics[i].S == ld32(T),
    current is a proved ordinary-token offset inside this generation's layout.
```

Проверки `S` в owned span недостаточно: в blob несколько target/variants; адрес/текст прежнего generation не идентифицирует нынешний slot. Для текущего V2 owner уже есть `slots[5].generation/pointer`; расширять именно этот binding. При **каждом** `0x13f2e8`, включая unmatched/original fallback, инвалидировать прежний metric binding выбранного slot. Native setup заново пишет T+30 в `0x13f288=0xa22f005e`; прежнее значение 255 не должно утечь в новое original message. В draw entry `T=a1`, в measure/lineCount `T=a0` — owner может проверить invariant до consumers; callback затем не угадывает язык по pair.

**Не обязательно хранить immutable layout каждого record×N×D.** Нынешний один V2 immutable blob всех targets можно сохранить как canonical storage; derived layout может жить в **пяти** отдельных reuse buffers, по одному на slot. Source доказательство реального generation boundary: original unbounded copy в `slot+0xf4` уже завершён к `0x13f2e8`; раньше игра сама перезаписывала тот же slot text buffer в этот момент. Значит для исследованной message consumer closure допустимо перезаписать **только buffer этого slot** после original copy и до новой native pointer store. Остальные четыре ranks не трогать. Предыдущий S мог численно сохраниться в T до store — это не дополнительный generation holder, раз native сам переиспользует его storage здесь. Не освобождать общий blob/другие slots при истечении EVD registry.

Cache сохраняет code/bank/atlas, queued entries — координаты/index/line, не pointer на старый translation. Это поддерживает slot reuse в исследованной цепи, **не общий alias proof всех UI callbacks/threads**. Нужен runtime test пяти живых ranks + повторного reuse одного slot между completed frames; не делать reuse во время незавершённого draw/batch и не разрешать новый consumer сохранять S без расширения ownership.

При текущем package limit 4096 NUL-inclusive bytes на layout и ≥16 zero padding: capacity `align16(4096+16)=4112`, пять buffers = **20 560 bytes** плюс allocator overhead. Это вычисленная верхняя ёмкость buffers, не измеренный guest free heap. Для сравнения, 4096 records × 3 variants ×4112 = **50 528 256 bytes** до других game allocations, уже больше всей 32-MiB RAM. Реальная layout-capacity должна включать **вставленные** CR (канонический target сам может быть у лимита); если >4096 — отказ/большая явно проверенная bounded capacity. Не выдавать число package bytes за готовый layout bound. Host canonical plans можно кэшировать без guest allocation на каждый вариант.

Allocations — только через checked legal guest heap API владельца, без маскирования в 32 MB; один постоянный block с пятью padded slices достаточен. При росте не free/move live slices; предвыделенная верхняя ёмкость проще. Cold-boot/save/reset ограничения V2 сохраняются.

## 7. Обязательные проверки владельца до заявления «работает»

Здесь **не выполнены** runtime tests. Для минимальной интеграции нужны:

* Actual bundled Windows GDI: 66 letters + blank, exact face/weight/em, метрики/bearings/uncropped ink; `Папа`, `мими`, `ШЩ`, `Ёй`, `Друид` в реальном native dialogue. Проверить измеренные x-deltas, а не только приятный PNG.
* В том же Cpu trace: setup S → measure → preload → draw → count/fast-forward/completion совпадают; measured widths равны layout plan, queued/miss x совпадают, original quad width/UV неизменны. Проверить palette/CL controls между буквами.
* Boundary 254 на одной строке, 255 **разбито CR**, 255 без CR rejected этим mode, 256 всего rejected; indices 0…19, trailing CR и переход к 20 rejected. Отдельно нормальная screen/balloon высота, skip и конец сообщения. Это не полная пагинация.
* Близкое к W слово, пробел у границы, слово>W, inserted CR рядом с source color/CR, last glyph/NUL, punctuation и mixed Japanese: preflight и native measure/draw не расходятся; неподдержанный geometry control отвергается **до** T/S mutation.
* Observe-only/unmatched/original Japanese/Hymmnos/icons: regs/RAM/layout/cache/quad остаются прежними; даже одинаковый `81 40` вне выбранного target имеет native advance. Неизбранный original message, пришедший после русского в тот же slot, не наследует metric mode/255.
* Пять живых slots/ranks, reuse выбранного slot после original copy, EVD caller return/stack reuse; не меняются bytes старых четырёх messages, нет heap exhaustion от variants. Savestates/warm reset fail до mutation.

**Итого для текущих владельцев:** два новых label hooks + exact GDI metric table/pen-aligned Russian tiles + post-copy per-slot explicit-CR layout/`T+30=255` с `<255 per line` preflight. Существующие V2 identity/allocator/consumer contracts остаются. Если реальный dialogue имеет другой scale/alignment/control, сначала честный отказ или соответствующий дополнительный seam, не «пропорциональный draw поверх fixed measure».
