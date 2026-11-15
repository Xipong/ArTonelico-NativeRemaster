# Русские имена говорящих: отдельный native-срез

## Доставлено и существенная граница

`native/at1_name_text.hpp/.cpp`, `tools/instrument_name_text_units.py` и отдельный CPU fixture подключают **реальный dialogue name-image consumer**, а не проверенный ранее getter `185120`. Поддержаны обычный style 0, native image IDs **1…10**, обе штатные стороны name box, исходные name frame/body/tail и approved short-name строки существующего `basic-ui.at1ui`.

**Текущий source-срез добавляет реальную белую обводку 1 px и индивидуальную цветную заливку через штатные native GS GIF glyph packets.** Сначала восемь полных белых строк со смещениями `(-1,-1)…(1,1)` без центра, затем полная цветная строка. Только name draw поднят на 1 px внутри прежней рамки, чтобы реальные нижние выносные Mplus вместе с каймой помещались по высоте. Сохраняются тот же приватный M PLUS/body-font provider, форма букв, GDI advances, 24-pixel name region и обе стороны box. Это НЕ pixel-exact перенос японского lettering: заливка однотонная, без исходного bevel/градиента/серой тени. Окончательная видимая чистота каймы проверяется родителем после combined build.

Core/runtime/UI/story/build/launcher файлы, ELF, ISO, HD-пак, saves и старые releases этим worker не изменены. Дополнительный шрифтовой bank/provider, spare RAM и content-only aliases не введены. Outline не зависит от WGPU-постобработки или HD-пака.

После первоначальной передачи родитель подключил bootstrap/report/cold guard и собрал V12c для Windows. В реальных ISO-only кадрах 14 400 / 30 000 прочитаны **Лайнер** / **Шурелия** в штатных name boxes: без обрезки и наложений, вместе с русскими репликами и рабочим UI. Это проверка функционального основного шрифта; цветной outline оригинальных TIM-имён не воспроизведён. Не все165 name images входят в этот срез.

## Почему generic UI trace не видел имена

Exact original ELF: `SLPS_256.04`, SHA-256
`2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`.
Private reviewed AOT: `builds/ArTonelicoNative/private/generated/retail-2f0a3fe2-ru-opening-v10`.

Original closure:

```text
slot+42 native name ID
 -> 13ffb4: name_id - 1
 -> 13ffb8: store index at selected template+104
 -> 13ffc4…140020: right box x = width-116-21, or left x = 21
 -> 1401e4 -> 119060 -> 1163b0 -> 116588
 -> type table 968110, kind0 -> 118b58
 -> sprite = 40ff80 + index*20
 -> 114a28 -> 1147e8: original textured GIF packet
```

Обычный descriptor `58efe0` указывает template `4177b0`; его record 2, **`417810`**, имеет kind0 и base `40ff80`. Это таблица **165 pre-rendered name sprites 116×24**, не текст, который должен попасть в `13233c`/`132af0`. Поэтому отсутствие имён в live UI trace закономерно.

20-byte sprite format, подтверждённый actual builder: s16 texture slot `+0`, UV x0/y0/x1/y1 `+2/+4/+6/+8`, width/height `+10/+12`, native flags `+14`, offsets dx/dy `+16/+18`. Для этих десяти sprites UV — `(6,0)` либо `(6,24)`, width116/height24, flags/dx/dy=0.

Texture registry для name atlases начинается `40f4c4`, records `[native_id, flags, pathptr]`, stride12. Native IDs `48…50` hex связывают изображения с `res/TIM/chara_name/AT_NAME01…09.tim`; compressed member triples находятся в ELF `3fe080`, исходный pack — `fpack/chara_name.fp` внутри RPK. TIM здесь PSX 4bpp (`magic16`, flags8), palette16 RGB555, 256×256 pixels. Это отдельные изображения, не main font-cache tiles.

### Важное несовпадение идентификаторов

**Порядок image IDs не совпадает с таблицей C-strings `6f2028` после Аятанэ.** Присваивать `table[name_id-1]` нельзя. Getter `185120` ограничен восемью результатами и не доказывает имя в dialogue header.

Mapping ниже установлен **просмотром actual selected TIM crops** и закреплён crop-RGB SHA-256, exact sprite/texture registry/member bytes в новом тесте. Русские решения сверены с source-bound approved UI catalog, не придуманы заново.

| Native image ID | Реальная надпись | Existing ELF C-string VA | Approved RU |
|---:|---|---|---|
| 1 | ライナー | `9b1ca0` | Лайнер |
| 2 | オリカ | `9b1cb0` | Орика |
| 3 | ミシャ | `9b1cb8` | Миша |
| 4 | ジャック | `9b1cc0` | Джек |
| 5 | クルシェ | `9b1cd0` | Круше |
| 6 | ラードルフ | `9b1ce0` | Радольф |
| 7 | アヤタネ | `9b1cf0` | Аятанэ |
| **8** | **クレア** | `9b1d20` | **Клэр** |
| **9** | **シュレリア** | `9b1d00` | **Шурелия** |
| **10** | **レアード** | `9b1d28` | **Леард** |

Именно ID9 — blue/white Shurelia, TIM06 `(6,24)`; ID10 — gray/white Leard, TIM07 `(6,24)`. ID11 — リルラ, **не Леард**, и здесь остаётся native. Не заявляется перевод всех165 name images или всех19 name-category UI rows.

Private reviewed montage:
`logs/agent-runs/at-name-identities-19-02a7dd6dfaac4df8a06eba8d1733d89a/kept/out/names.png`.

## Реализованный переход к существующему шрифту

Первый AOT hook — **PRE `116588`**, original word `27bdf750`. `observe()` всегда возвращает false, оставляя оригинальный prologue/dispatch/return исполнителями. Для outline добавлен только **completed-jal `117640`**: exact original words `117638=0c04c8cf` (`jal13233c`), `11763c=00000000`, `117640=10000668`, `117644=8eaf001c`. `next_pass()` возвращает true только для локального `goto L_00117638` в том же native frame; это НЕ leaf completion/dispatcher return и не новый generic renderer hook.

Он принимает только `r5==417810`, current RA `1163f4`, saved list caller `[sp+32]==11907c`, saved outer caller `[sp+48]==1401ec` и saved original `r17=[sp+8]==slot+16`. Это фактические 48-byte `1163b0` и 16-byte `119060` frames. Далее проверяются native slot alignment, active slot, style0, scale100, name ID/index, исходные source C-string и выбранный sprite, resident code/table words, native X/Y scales1 и native left/right offset.

При configure:

- Existing UI owner уже должен принять **тот же** `.at1ui` с **теми же** mode/font. Module отдельно проверяет ELF/hash и предоставленные известные source rows: original bytes, flags, отсутствие дублей, format/control/unknown glyphs.
- Для полного opening-пакета используются все десять имён. В пользовательском UI-подмножестве отсутствующие и неизменённые имена остаются исходными; предоставленные известные строки проходят те же exact source/flags/duplicate guards. Пакет без имён не включает addon, а fixed-grid present сохраняет исходные name images, не блокируя существующий UI-режим.
- Через **публичный `rasterize_translated_glyph`** того же private-font backend проверяются GDI advances/ink и все ненулевые texels: каждый перевод вместе с 1px outline обязан помещаться в исходные116×24. Для fill ink допускаются X1…114 и исходные tile Y2…23: name draw-only сдвиг −1 px переводит их в box Y1…22. Shared baseline/cache, advance и body не меняются. При нехватке места configure явно отказывает, не обрезает кайму и не подменяет шрифт. Present требует proportional font.
- В **существующем shared checked pool** регистрируются 48-byte shadow descriptors предоставленных имён: 480 immutable bytes для полного opening-пакета. Никаких абсолютных guessed heap addresses или второй allocation.
- Shadow kind15, index0, **X−1/Y5 для первого белого прохода**, columns255, size24, `+24=exact original ELF C-string VA`, **`+28=0` всегда**. Цветная заливка X0/Y6. Native source остаётся источником идентичности, а UI owner выполняет подмену/метрики. Нулевой `+28` исключает штатную ветку, меняющую global colour word.

При draw hook меняет только volatile `r5` на собственный проверенный shadow record и `r6` на `r6+original_name_x*16`. List сохраняет свой исходный origin; следующие body/tail records от этого не зависят. Native template, slot/name index, body bbox, tail, speaker target и lifetime words не переписываются.

```text
116588 -> kind15 (table 96814c -> 117164)
 -> 116510 -> 131a8c (native stack-local text object)
 -> 117638 -> 13233c (existing source-bound UI substitution)
 -> 131318 -> 131440, actual bank0 / RA1313c4 (existing glyph provider)
 -> existing native ordinary-glyph packet builder
```

Здесь доказан именно новый bank0 путь, а не заявлено, что исходные coloured TIM images обслуживались этим provider. Names module не хранит mutable copied-name aliases или message generations: при каждом действительном native draw заново проверяется выбранный native ID и исходный owner stack. Native birth/close/reuse продолжает принадлежать исходному dialogue runtime.

Unknown IDs, foreign callers/records, changed source/index/code, disabled names, non-style0, non-100% scale, неподготовленный/изменённый shared descriptor pool дают identity fallback к оригинальному name image. Observe-only не меняет CPU/RAM. Header text uses existing native widescreen text path, не произвольные host coordinates.

### Source-guarded outline consumer

`observe()` регистрирует bounded host-scope (не guest allocation) только после всех исходных проверок: фактический `116588` entry SP, slot, shadow descriptor, native packet context и исходные coordinates/alpha. После каждого настоящего `13233c` draw `117640` проверяет тот же2224-byte frame (`[sp+2216]=1163f4`), оба внешних saved RA, source/sprite/selected ID, неизменённый shared descriptor, stack-local object `sp+464`, native24px/100%/255-column параметры, точные XY/RGB/alpha. Первый проход уже штатно получен из shadow; следующие меняют **только** XY/RGB локального text object и volatile r4/r5 для следующего настоящего native jal. Последний возвращает RGB128, удаляет host-scope и пропускает исходный epilogue.

Каждая из девяти строк повторно проходит `13233c -> UI scoped substitution/metrics -> bank0 preload -> 131c2c` и исходный GIF builder: исходные cache tiles, CLUT, TEX0, UV, размеры, Z, alpha, widescreen projection, native allocation/flush и budget accounting не подменяются. Все восемь белых строк предшествуют всей заливке, поэтому halo следующей буквы не закрашивает предыдущую цветную букву. Никаких CPU renderer calls, нового font opcode domain, shader/postprocessing или backend-specific веток. Обычный UI draw того же исходного имени остаётся единственным белым draw. Доказана backend-neutral packet emission, а не выполненный внешний PCSX2 GS/WGPU pixel test.

Палитра выбрана после просмотра retained японского montage и повторной декомпрессии exact TIM crops. Test связывает все десять констант с modal nontransparent/nonwhite RGB555 crop entry (STP исключён):

| ID | Цвет | RGB555 | RGB8 из TIM |
|---:|---|---|---|
| 1 | красный | `1918` | 197,65,49 |
| 2,8 | розовый | `5138` | 197,74,164 |
| 3,7 | фиолетовый | `592e` | 115,74,180 |
| 4,6 | зелёный | `2a26` | 49,139,82 |
| 5 | охра | `09f8` | 197,123,16 |
| 9 | синий | `65a6` | 49,106,205 |
| 10 | серый | `39ce` | 115,115,115 |

Белый outline использует RGB128/128/128 (GS MODULATE unity); fill-channel = `round(RGB555_channel*128/31)`. Поэтому конечный оттенок может немного отличаться от RGB8 table из-за native texture modulation/AA/rounding. Исходные TIM имеют дополнительные highlight/shadow оттенки, здесь они намеренно не реконструируются.

Все admission failures до редиректа сохраняют original kind0. Foreign `117640` без admitted scope — identity. **Повреждение уже принятого активного frame/object/pool — fatal до следующих guest writes**, как существующий scoped UI guard; не выдаётся ложный success и не продолжается полуповреждённая серия проходов. Cold-boot/save-state barrier остаётся существующим, ordinary memory-card saves не затрагиваются.

## Минимальное подключение родителю

Родителю остаются только его файлы сборки/bootstrap/cold-boot guard:

1. Добавить `native/at1_name_text.cpp` и canonical `native/` include directory; существующие core/UI/font backend/story controls и Windows GDI/bcrypt остаются общими.
2. После успешного core и UI configure, **до первой shared allocation**, вызвать:

```cpp
#include "at1_name_text.hpp"
const bool names_ready = from_disc
    ? ps2::at1_name_text::configure(ui_package, boot_elf, mode, font, error)
    : ps2::at1_name_text::configure(ui_package, os::path(program), mode, font, error);
if (!names_ready) return false; // не называть отказ успешным RU startup
```

Нужны уже принятый тот же UI package, proportional profile и существующие UI metric/entry/exit hooks. Empty path выключает names. Никакой дополнительной делегации в Core `observe()` не нужно: новый hook прямой.

3. OR `at1_name_text::state_requires_cold_boot()` в существующий state-load/warm-reset barrier; normal game saves не запрещаются. `report()` можно вызвать рядом с существующим text report.
4. На свежем, принадлежащем сборке output применить `instrument_name_text_units.py snapshot/apply` **после UI instrumentation**. Пример API: `binding=snapshot(input,elf); receipt=instrument(input,fresh_output,elf,binding)`.

Instrumenter проверяет exact ELF/PT_LOAD/selected words, полный input inventory и один из двух **прежних reviewed complete `unit_0005.cpp` digests** (text-ascii либо actualv10); allowlist не расширялся. Изменяет только этот unit, добавляя include, PRE116588 и completed-jal117640; остальные input bytes сохраняет. Reapply/existing/overlap/unknown-unit/binding drift отказываются. Если другой worker изменил именно unit0005, нельзя просто добавить новый digest без просмотра diff. Текущая source UI repair в unit000C не требует изменения name module.

**Builder integration:** получить свежий output повторным name instrumentation после UI stage, до старого name-stage (не применить поверх frozenV13 и не скопировать только новый cpp в старый generated tree). Теперь receipt `hooks` содержит `00116588` **и `00117640`**, а `outline` — radius1/white8/fill1/RGB555. Родитель должен обновить свои точные expected-hook/export/source-binding inventories, если они перечисляли только116588, и пересобрать unit0005 вместе с module. Bootstrap configure/API и shared allocation размер480 остаются прежними; новых файлов или shared-renderer objects не требуется.

## Проверки и их честная граница

```sh
/home/xipong/agent-work-main/scripts/agent-storage run --task at-native-name-text \
  --keep out/native-name-text/cpu-result.txt \
  --keep out/native-name-text/source-receipt.json \
  --keep out/native-name-text/instrumentation-receipt.json \
  --keep out/native-name-text/atlas-identities.json -- \
  /home/xipong/agent-work-main/scripts/agent-python \
  /home/xipong/agent-work-main/projects/ArTonelicoNative/tests/test_native_name_text.py
```

**3/3 PASS**, Linux clang++ C++20, actual retail ELF/AOT:

- Actual atlas member/registry/sprite/crop bytes и approved source identities всех10 имён, включая непараллельные Claire8/Shurelia9/Leard10.
- Exact stage/inverse, сохранение всех остальных файлов, отказ existing/reapply/binding drift и syntax check полного transformed unit0005.
- **100 actual native cases / 900 native GS glyph batches**: 10 имён × left/right anchors × tail0/2/3/5/7. Исполняются real named producer, полный list/type switch, body type14, name frame type25, original name image kind0 baseline и new kind15 → existing UI → native Cyrillic glyph packets. Проверены ровно8 white и затем1 TIM-coloured native RGBAQ, оба vertex XY на ±16 fixed units, все UV/size/Z/alpha/TEX0/register tags/advances byte-identical после удаления только ожидаемых XY/RGB различий. Every RU glyph каждого прохода реально проходит UI metric callback. Original template и все slot/lifetime bytes сохраняются; body/frame packet prefix и tail packet совпадают с Japanese baseline byte-for-byte.
- 20 identity refusals (включая все новые exact source words); unsupported ID11 сохраняет настоящий original kind0 path; observe-only и no-package не меняют CPU/RAM. 9 mid-scope corruption cases прекращаются до CPU/RAM writes; exact completed last-layer frame успешно retire. Обычный UI consumer **того же source name** даёт byte-identical одиночный draw независимо от включения names; проверены допустимые и недопустимые крайние texels outline, custom subsets/unchanged/fixed-grid.
- Отдельный **cache-miss** проходит новый name path до actual existing provider: **6 вызовов bank0/RA1313c4**, точные 24×24/4bpp cache tile stores проверены. Перед первой настоящей GS upload boundary тест **останавливается**, не подделывает её успех.

Evidence текущего outline-среза:
`logs/agent-runs/at-name-outline-final-b3b035c2f2fc43a9a62296662d5852bf/kept/out/native-name-text/`.

Исторический CPU-срез до outline:
`logs/agent-runs/at-native-name-text-final-09b7b36507a147338c74f3037f66dcd1/kept/out/native-name-text/`.

Это не новый Windows/game/GS acceptance и не реальный GDI rasterization тест. Font advances/cache tiles и shared heap publication в fixture контролируемые; реальные public pool-registration/address checks исполняются, но kernel allocator не вызывается. Windows present-mode configure с actual bundled font и финальная видимость чистой цветной/белой каймы остаются родительским combined-build acceptance. Private game slices не сохраняются в project source; временные builds удаляет agent-storage. Дополнительные8 полных native draw проходов добавляют работу/packets только переводимому заголовку; runtime performance/device-loss здесь не измерялись.
