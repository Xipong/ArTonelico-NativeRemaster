# Editable menu headings: source-bound native captions

## Текущий результат — Rodin outline A

Принятый пользователем вариант **A** исполняется самим `at1_texture_labels`:
существующие recipes → production compiler `--font` → `.at1labels` v2 с
поглифным alpha8-ресурсом → original AOT seam → настоящий dense `Canvas`.
Это не DDS с целой строкой, не отдельный specimen и не наследование временного
M PLUS/GDI provider страницы System. Семейство оригинального японского шрифта
**не установлено**; Rodin здесь — принятый художественный выбор для RU.

Оба исходных seam сохранены: kind0 `118b58`, kind1 `116690`; original frame
`116588`, animation/tint/fade, `10694c` flush/resume, original `118b90` continuation
и `118fe4` epilogue остаются владельцами выполнения. На отказе выполняется
`114a28 → 1147e8` с исходным sprite. Нет host pending draw или guest pointer,
живущего через yield. Navigation, input, save, GS/CLUT/texture bytes не меняются.

### Самодостаточный provider

- Файл выбора — точный private `Ro-B.otf`, SHA-256
  `0987c57944b505e7bc62b51efc2102942aacb9ec735a4276e86572a8c8be5ac7`.
  Другой файл, отсутствующий cmap или `.notdef` отвергается компилятором.
- Каждый используемый **реальный** em в диапазоне minimum…preferred получает
  161 поглифный raster: printable ASCII32…126 и все66 русских букв, включая Ё/ё.
  Em24 — FreeType96px, а не увеличение готового24px tile. В package сохраняются
  точные FT bearings/advance26.6, ascent/descent и cropped alpha8 masks.
- Runtime имеет свой bounded glyph provider. `install_font()` для v2 **не нужен**;
  тесты устанавливают `native_ui::install(sink,nullptr)` и получают native pixels.
  При v1 этот API по-прежнему обязателен: 24×24 alpha4 callback и actual source_em,
  явный install до первого hook. Существующий System raster не подхватывается.
- Runtime один раз готовит разрешённые layout/effect canvases при load. Catalog,
  glyphs и эти CPU canvases неизменны; draw копирует готовый canvas, применяет
  текущий source tint/alpha и повторяет admission после реального flush.
  Gaussian/dilation/font layout **не пересчитываются каждый кадр**.
- Canvas `x/y/width/height` остаются source logical pixels;
  `raster_scale=4`, RGBA `(width*4)*(height*4)`. Renderer/shared UI принадлежит
  отдельному owner; модуль его не переписывает и не upsample'ит low-res glyphs.

У em24 поглифный font section имеет593496 bytes; в проверенном full-RU каталоге
из11 строк подготовлено5 canvases. Это измерения данного candidate, не лимиты API.

### Исполняемый preset A

`native_preset: "rodin-outline-a"` — явный opt-in в **том же** регионе/asset
существующего `at1-texture-authoring-recipes-v1`. Без `--font` остаётся прежний
v1 pipeline; новый preset не меняет его стиль молча.

- em24, +0.20 **run-global** shear, исходные glyph contours;
- proportional ink +1 source px с каждой стороны; пробел0.28em;
- fill RGB `(106,119,145)` → `(48,62,102)`;
- одна light rim `(212,219,242)`, disk radius1;
- outer dark `(33,46,89)`, disk outer radius1.25, alpha64/255;
- shadow `(2,6,14)`, offset `(0,+0.5)`, Gaussian sigma0.25, alpha64/255;
- порядок shadow → dark → rim → fill. Straight RGB; переход к native alpha0…128
  выполняется **один раз после** композиции слоёв. Затем source tint RGB/128 и fade.

SHA масок всех глифов, участвовавших в принятом исследовании, побайтно совпал с
его evidence. C++ использует dense bicubic shear и bounded Gaussian kernel;
финальный post-effect raster не объявляется побайтной копией Pillow specimen.
Неизменность контуров и заданные геометрия/цвета не означают, что исходный
японский алгоритм эффектов восстановлен.

## Editing / public compiler

Единственный источник перевода — существующие `ru` и explicit `render`:
identity `(asset.id, region.ja, region.rect)` остаётся неизменной. Чтобы вернуть
полный `ru`, удалить старую сокращённую `render` вручную; компилятор сам её не
удаляет, не сокращает текст, не переносит слова и не меняет canonical `ru`.
Существующий HTML editor сохраняет неизвестные native metadata; initial preset
задаётся в JSON, отдельная native translation table не создаётся.

```json
{
  "ja": "ヘルプ", "ru": "Справка", "rect": [0,46,69,25],
  "native_preset": "rodin-outline-a",
  "native_layout": "shared-title-left",
  "font_size": 24, "minimum_font_size": 24,
  "padding": 0, "align": "center"
}
```

A допускает font_size/minimum8…32, padding0…16, align left/center/right,
одну непустую строку из bounded ASCII/RU. Default —24/24, padding0.
Изменение размера ниже24 требует явного authored minimum; ниже него fit не идёт.
Legacy `stroke_width`, `fill_rgba`, `outline_rgba`, `letter_spacing` конфликтуют
с выбранным фиксированным A и отвергаются, а не игнорируются. Asset scale/font
bitmap-пути не выбирают runtime font. Unknown style/preset/layout/glyph → refusal.

```bash
# OUT — свежий agent-storage output. Existing required CLI flags не изменены.
"$W/scripts/agent-python" "$P/tools/build_native_labels.py" \
  --recipes "$RECIPES" --source-dir "$Q" \
  --elf "$P/game-data/boot.elf" --rpk "$B/retail-files/RPK.BIN" \
  --font "$W/research/ar-tonelico-font-identification/web-candidates/Ro-B.otf" \
  --output "$OUT/menu.at1labels" --report "$OUT/menu-labels.json"
```

Позиционные аргументы `compile_labels(recipes,source_dir,elf,rpk,output,binding)`
сохранены; добавлен только keyword-only `font=None`. Report v2 содержит реальные
font SHA/versions/metrics, admitted extent, chosen fit либо minimum overflow для
каждой строки. Переполнение — скомпилированная source-bound строка с **original
fallback**, а не ложный native success. Нет shrink ниже minimum, clipping,
растяжения outlines/bitmap, ellipsis или скрытой abbreviation.

## Layout: ширина не выводится из texture ID

`native_layout` по умолчанию `original`: точный sprite box. Единственное
расширение v2 — **`shared-title-left`, 154×32, X53/Y19**, и только при доказанном
оригинальном parent route. Это не глобальное расширение всех eleven sprites.

Source proof в binding охватывает:

1. `2bfa50` устанавливает background `418170`, title `419760` в owner+100,
   secondary `426c90` в owner+200 с origin209/20.
2. `2bfb44` рисует эти три owner; selected title — единственный centered record,
   anchor130/19. Canvas заканчивается на X207, сохраняя2px перед secondary;
   Y19…51 остаётся выше следующего background region с Y71.
3. Runtime требует **сам widget419760**, kind1, неизменный template/terminator,
   нулевой parent origin, exact owner pointers/state/secondary origin и цепь
   original saved returns `1163f4 →11907c →11e4e8 →11e430 →2bfb88`.
   Update wrapper `11e3d4` сохраняет дополнительный 32-byte frame: от decoder SP
   `11e430` лежит по +2304, `2bfb88` — по +2336; owner совпадает в +2224/+2288/+2320.
   ELF и AOT body этого wrapper закреплены отдельно. Прежняя fixture пропускала
   этот кадр и давала ложный положительный CPU-результат; live trace выявил отказ.
4. Original ELF/AOT bodies, list/wrapper/parent bytes и background descriptors
   закреплены source spans; `Binding.shared_title_layout` включается только
   соответствующим generated prefix. Copy widget, другой caller, kind0,
   перемещённый parent/secondary или изменённые source bytes → original.

Это source-certified parent layout, **не** проверка каждого экрана в игре;
parent frame в CPU fixture построен из этих исходных контрактов. Все реальные
parents/размещения за пределами этой цепи остаются original. Никакой колонки
шире154 или высоты больше32 не разрешено только потому, что русский текст длинный.

При полном `ru`, фиксированном em24/min24 и этом parent contract:

| Перевод | Требуется, px | Результат |
|---|---:|---|
| Главное меню |183×28|original fallback|
| Установка |143×28|native eligible|
| Предметы |136×32|native eligible|
| Перекристаллизация |276×32|original fallback|
| Сохранить |144×32|native eligible|
| Коллекция карточек |271×32|original fallback|
| Построение |159×32|original fallback|
| Система |116×28|native eligible|
| Снаряжение |165×32|original fallback|
| Песенная магия |203×28|original fallback|
| Справка |116×32|native eligible|

Пять положительных исходов и шесть overflow подтверждены actual C++ consumer,
не только Python fit report. Старые bitmap abbreviations в тестовом candidate
были удалены **в owned temporary copy** existing recipes. Production recipes
остаётся выбирать/stage'ить parent; originals не перезаписаны.

## Catalog, opt-in, fallback

Только `PS2_AT1_NATIVE_LABELS=<UTF-8 path>`; отсутствие/empty — original Japanese.
Env/path читаются через **существующие** `ps2::os::env/os::path`, включая Windows
wide environment. Нет собственного ACP→UTF8 reinterpret_cast или второго env owner.
Отдельный флаг заголовков не нужен: после загрузки подходящего каталога
нативные заголовки применяются автоматически к строкам `shared-title-left`
с подтверждённым исходным виджетом. Без таких строк заголовки не меняются.
Каталог process-once/cold-boot; hot reload нет. Parent до первого hook учитывает
сам непустой opt-in; после успешной загрузки `state_requires_cold_boot()` true,
включая каталог, у которого конкретная строка не помещается.

V1 `AT1LBL1\0` до64KiB и его explicit `install_font()` семантика сохранены.
V2 `AT1LBL2\0` до16MiB: тот же ELF/profile-bound header и count; exact font SHA,
scale4,1…25 sorted faces8…32; каждый face имеет ровно161 ordered glyphs;
поглифные metrics/alpha8 с максимумом192×192; строки с executable
preset/layout IDs, sprite, preferred/minimum/align/padding/width/height, UTF8;
footer CRC32 всех предыдущих bytes. В v2 нет неиспользуемых legacy colour/stroke
slots. CRC — защита от порчи, не криптографическая авторизация авторского файла.

Проверяются границы файла/чисел/памяти, source/profile hash, exact scalar order,
nonempty glyphs, duplicate rows, geometry, UTF8/control grammar, face presence,
CRC и отсутствие trailing bytes. Нет silent fallback font или glyph substitution.
Missing/corrupt/foreign catalog, font/style/geometry drift, watch, invalid frame,
negative budget, renderer refusal и layout overflow оставляют original sprite.

## Source recovery / покрытие

Binding: `config/game-bindings/slps-25604-texture-labels.json`.
Exact ELF SHA-256:
`2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`.

Compiler повторно восстанавливает ELF FP index, сверяет root/member/name/extent,
читает только три нужных RPK extents, сверяет packed/decoded SHA и private TM2
copy. В profile нет RU списка: только оригинальная identity, sprite/registry,
UV, bytes, размеры и source/AOT pins. AOT prefix независимо генерирует
ожидаемые guards из actual ELF; runtime проверяет resident decoder, kind0/1,
packet/wrapper/flush/epilogue, type table и registry/path плюс selected sprite.
Ни palette-only match, ни DDS key, ни одинаковый размер не дают admission.

Original registry (stride12 `id,flags,pathptr`): `40f434/40f440/40f44c`, IDs60/61/62.
Source: root2269 `fpack/status.fp`, members6/7/8, MENU_MOJI/MOJI2/MOJI3.
Actual sprite table **411c18**, stride20; ширина source rectangle рецепта может
включать transparent margins и не является автоматически sprite width.

| Index | Sprite VA | Recipe source | Оригинал | Sprite box |
|---:|---|---|---|---|
|0|411c18|r2269-m6|メインメニュー|140×24|
|1|411c2c|r2269-m6|インストール|120×24|
|2|411c40|r2269-m6|アイテム|83×24|
|4|411c68|r2269-m6|再結晶化|91×25|
|6|411c90|r2269-m7|セーブ|66×25|
|8|411cb8|r2269-m7|カードコレクション|154×24|
|9|411ccc|r2269-m7|隊列|50×25|
|10|411ce0|r2269-m7|システム|84×25|
|11|411cf4|r2269-m8|装備|46×25|
|12|411d08|r2269-m8|詩魔法|68×25|
|19|411d94|r2269-m8|ヘルプ|68×25|

**11 complete source-bound heading sprites**, а не39/80 captions и не доказанные
показы всех11 в игре. Разрезанные ダイブロード, partial synth, English/omake
siblings и names/status/config вне table остаются original. Help illustration
не содержит этой надписи и не заменяется. Known T4HH key
`1e6d24d79cd382b7-cea47bcbadaadddd-00001dec` — prior draw evidence, не universal ID.

## Integration handoff

Canonical module mirrors синхронизированы:

- `native/at1_texture_labels.hpp` → `runtime/include/at1_texture_labels.hpp`;
- `native/at1_texture_labels.cpp` → `runtime/src/at1_texture_labels.cpp`.

Существующие `loaded/matched/submitted/refused/layout_refused` counters сохранены;
добавлены `font_glyphs/prepared` для bounded provider/cache evidence. Shared UI/GPU,
launcher/build/installer/package семейство этим изменением не редактировались.

Stage `tools/instrument_texture_label_units.py snapshot/apply` ставится **после
текущего audio stage**. Меняются только0005/0006; источник read-only, fresh disjoint
output, полная inventory binding, reapply/overlap/drift refusal. Prefix генерируется
из actual ELF, не package. Полные spans и dispatch entries проверяются отдельно.

**Не whitelist нового полного unit hash.** Для0005 instrumenter инвертирует exact
current canonical name insertions и current `instrument_ui_text_units` prefix/
`native_list_insertion()`, проверяет reviewed complete predecessor из name owner,
затем проверяет точный forward round-trip. Поэтому обновлённый UI/A0 repair owner
требует актуального producer output, а старый r3 может честно отказать.0006 пока
присутствует в predecessor как целиком pristine original и закреплён полным hash.
Новая чужая suffix/body правка отказывается даже вне собственных caption spans.

Parent stages выбранные recipes и self-contained `menu.at1labels`; runtime больше
не нуждается ни во внешнем OTF, ни в `install_font` для v2. Japanese mode удаляет
inherited opt-in. Build sibling владеет module registration/source inventory,
последним composition и финальным PLAYER. Source-bound heading получает приоритет
над DDS только при принятом конкретном draw, а не над illustration/artwork.

## Focused evidence

Финальный run — **4 tests passed**, без skips: v1 пять subprocess cases и v2
двадцать, strict GCC C++20 ASan/UBSan; actual public CLI/real read-only ELF/RPK/TM2,
source-extracted decoder/kind0/kind1/flush/wrapper/epilogue.

- Полные161 glyphs; SHA масок совпадает с accepted study. Em16 edit `Ёж AV fi!?`
  проходит тем же provider; no external font callback, no regenerated label bitmap.
- Unicode package path с пробелом, original tiny-box overflow, original frame,
  scratchpad/RAM packet pointers, source tint/fade, unknown sibling, source guard,
  copied widget/foreign caller/secondary position и renderer refusal.
- Header/font/scalar/count/bounds/geometry/preset/layout/CRC/trailing/empty glyph
  negatives, cold boot и late install refusal.
- Current canonical predecessor inverse/forward проверен; stale canonical
  insertion и посторонняя правка полного unit отвергаются.
- Production CPU sink сохранён как4x RGBA input, native1x/nearest2x previews;
  все пять eligible строк целиком, без clipping. Это **не screenshot игры** и
  не утверждение о финальном shader/device/live menu. Shared renderer evidence
  принадлежит отдельному owner.

Receipt/evidence:
`logs/agent-runs/at-caption-final-7e83b67040264ac6b3571f1e2d5802ac/kept/out/`
— `native-texture-label-checks.json`, `native-caption-font-checks.json`,
`native-caption-runtime-proof.png`.

Воспроизведение: через agent-storage задать `AT1_LABEL_GENERATED` текущему output
перед label stage, `AT1_LABEL_SOURCE_DIR`, `AT1_LABEL_RECIPES`, `AT1_LABEL_RPK`,
`AT1_LABEL_FONT` exact OTF; затем `agent-python -m unittest discover -s tests -p
 test_native_texture_labels.py -v` и аналогично `test_native_caption_font.py`.
Использовались shared Python/Pillow12.3.0/FreeType2.14.3, без установки зависимостей.

Не выполнялись full suite, full Windows/runtime build, game/input/live GPU,
package/export, FPS или90-minute coverage. Финальные composition/build и проверка
реального parent route остаются у parent; шесть длинных полных заголовков требуют
отдельного source-proved layout, а не автоматического уменьшения/сокращения.
