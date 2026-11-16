# Bitmap-надписи: типографика в production authoring

Расширен **существующий** `tools/build_texture_localization.py`: JSON recipe →
`build()` → `author()` / `fit_text()` → master PNG → BC3 DDS → readback/proof.
Это не альтернативный генератор и не новый runtime-рендерер. Для подтверждённого
native-text consumer предпочтителен редактируемый native UI; здесь остаются
только надписи, которым действительно нужен bitmap fallback.

## Поля региона

Существующие `ja`, `ru`, `render`, `rect`, `font_size`, `minimum_font_size`,
`stroke_width` сохранены. `ru` остаётся каноническим переводом; только явно
заданный `render` выбирает уже согласованную короткую экранную форму. Инструмент
сам не сокращает слова, не меняет смысл и не добавляет переносы.

| Поле | Формат | Default / исполнение |
|---|---|---|
| `fill_rgba` | Четыре **целых** `[R,G,B,A]`; RGB 0..255, **raw GS A 0..128** | Fill исходного asset `style`; явное значение независимо заменяет его во время рисования |
| `outline_rgba` | Тот же формат | Outline исходного `style`; независимо от fill, используется при ненулевом `stroke_width` |
| `align` | `"left"`, `"center"`, `"right"` | `"left"`; блок и его строки размещаются в доступной ширине исходного rect |
| `padding` | Целое ≥0, в **исходных** пикселях | 1; свободная граница со всех четырёх сторон, с учётом outline |
| `letter_spacing` | Знаковое целое, в **исходных** пикселях | 0; добавляется к advance между соседними символами, включая пробелы, но не после последнего символа строки |

`true` / `false` **не** являются целыми. Нет преобразования строк, float,
нормализации `A=255`, silent clamp или fallback для неверного `align`.
Некорректное поле даёт `ValueError` с его именем. Неизвестные редакционные поля
вроде `ui_form_note` остаются допустимыми; это не новая закрытая JSON-схема.

Пример **не является изменением принятых переводов/recipes**:

```json
{
  "ja": "攻撃",
  "ru": "Атака",
  "rect": [0, 0, 90, 30],
  "font_size": 22,
  "minimum_font_size": 20,
  "stroke_width": 1,
  "fill_rgba": [249, 181, 72, 128],
  "outline_rgba": [32, 24, 72, 104],
  "align": "center",
  "padding": 3,
  "letter_spacing": 1
}
```

Весь диапазон RGB доступен независимо от именованных style presets. Для `plain`
явный fill не переписывает outline автоматически: при необходимости задать оба
цвета либо `stroke_width: 0`. Palette исходного TIM2 не ограничивает RU master;
финальный BC3, как прежде, имеет потери цвета.

## Читаемый и воспроизводимый путь

- Размер шрифта — размер **реальных outlines**, а не высота bbox и не ширина
  растянутой картинки. На `scale: 4` размер22 означает FreeType88px. Если нужен
  узкий рисунок, подать спроектированный condensed font, например уже имеющийся
  private `work-next/Bahnschrift-Condensed700.ttf`; инструмент не сжимает glyph
  bitmap по X и не меняет UV. Шрифт не включается в clean delivery.
- Для фиксированного размера задать `font_size == minimum_font_size`. Иначе
  перебираются реальные целые размеры FreeType между заданными границами,
  сверху вниз. Ниже minimum инструмент **не** спускается; дробная исходная
  нижняя граница округляется вверх до следующего доступного master-pixel size.
  Если текст не помещается, ошибка называет minimum, padding и tracking.
  Увеличение области/изменение текста инструмент сам не выполняет.
- При `letter_spacing: 0` сохранён старый whole-run Pillow path — включая
  kerning, ligatures, явные `\n`, нулевой межстрочный spacing и прежние styles.
  При ненулевом tracking сохраняются дробные advances и kerning FreeType,
  optional `liga`/`clig` отключаются, каждый glyph рисуется своим outline.
  Отдельный outline-pass не даёт обводке следующей буквы закрыть заливку
  предыдущей при отрицательном tracking. Очень тесный tracking может намеренно
  перекрывать буквы: это не автоматическое средство «уместить любой текст».
- Fit, alignment и draw используют один layout/метрики. Вертикальное
  центрирование сохранено. Дополнительно растеризация выполняется с guard-полем:
  любое изменение за padded rect даёт ошибку **до** вставки tile в master, а не
  скрытый crop. `validation.json` теперь записывает разрешённые цвета, alignment,
  padding, tracking, фактический размер font и `raster_bbox` (локальный rect,
  исходные пиксели, правая/нижняя границы exclusive), `raster_within_padding`.
- Canvas остаётся исходным ×1/×2/×4; source pixels снаружи объявленных rect
  побитно сохраняются в master. Background erase — прежний самый частый
  transparent RGBA исходника, не восстановление painted background.
- GS alpha хранится как 0..128 в master и DDS. Только preview удваивает её.
  Существующий BC3 writer сохранён: legacy DXT5, один base level, правильный
  `DDSD_LINEARSIZE` всего compressed level, собственные alpha extrema/indices.
  Нулевая alpha остаётся нулевой; сборка по-прежнему ограничивает max alpha
  error значением9. Lossless outside-rect гарантия относится к **master**, не к
  потерному BC3.

Публичный вызов `author(source, regions, fontpath, scale, style)` не изменён.
У `fit_text(text, fontpath, rect, scale, preferred=18, minimum=8, stroke=1)`
сохранены позиционные аргументы и результат `(font, bbox, spacing)`; добавлены
только keyword-only `align`, `padding`, `letter_spacing` с defaults выше.

## Проверки без игры

```bash
W=/home/xipong/agent-work-main
P="$W/projects/ArTonelico-NativeRemaster"
Q="$W/builds/ArTonelicoNative/private/localization/ru-opening/texture-localization"

# Только новый parse/render/alpha набор; private-тест пропускается без env.
"$W/scripts/agent-storage" run --task at1-label-check -- \
  env -u PYTHONPATH "$W/scripts/agent-python" -m unittest discover \
  -s "$P/tests" -p test_texture_label_typography.py -v

# Read-only legacy15/80 + маленький real-font specimen; никакого нового pack.
"$W/scripts/agent-storage" run --task at1-label-typography \
  --keep out/typography-proof.png --keep out/typography-4x.png \
  --keep out/typography-witness.json -- \
  env -u PYTHONPATH AT1_TEXTURE_TYPOGRAPHY_PRIVATE_ROOT="$Q" \
  "$W/scripts/agent-python" -m unittest discover \
  -s "$P/tests" -p test_texture_label_typography.py -v
```

Для production-кандидата использовать тот же builder, **новые private recipes**
и новый output, никогда frozen `work-next`, `work-live` или original delivery:

```bash
# RECIPES — новый private JSON, не существующий baseline.
"$W/scripts/agent-storage" run --task at1-label-candidate --keep out/candidate -- \
  env -u PYTHONPATH W="$W" P="$P" Q="$Q" RECIPES="$RECIPES" bash -c '
    exec "$W/scripts/agent-python" "$P/tools/build_texture_localization.py" \
      --source-dir "$Q" --recipes "$RECIPES" \
      --key-witness "$Q/work-next/source-key-witness.json" \
      --font "$Q/work-next/Bahnschrift-Condensed700.ttf" \
      --output "$AGENT_OUT_DIR/candidate"'
```

Просматривать `proofs/*-before-after.png` (source1×, master/BC3 CPU1×,
integer3×) и actual readback `*-ru-4x.png`; JSON fit сам по себе не доказывает
читаемость. Для пакета передаётся только clean `candidate/delivery`, не masters,
proofs, recipes, font или authoring root. Key witness остаётся обязательным;
типографика не разрешает угадывать native key/CLUT/UV.

## Полученные bounded evidence

- Новый набор: **10/10** с private env; существующий `test_texture_authoring.py`:
  **5 passed, 1 optional delivery test skipped**. Без game/GPU/fullsuite/build.
- Сравнение со встроенным независимым legacy oracle: все styles, unknown-style
  fallback, ×1/×2/×4, multiline/zero stroke и explicit defaults побитно одинаковы.
  Все **15 реальных baseline-атласов / 80 областей** также pixel-exact.
- Проверены настоящий JSON→`build()`→master/DDS/proof/report, все пять новых
  полей, строгий reject, alignment/padding, положительный/отрицательный tracking,
  сохранение формы glyphs/advances без image stretching, minimum failure,
  неизменность canonical `ru`, outside-rect pixels, BC3 header/raw alpha/zero edges.
  Дополнительный bounded tight-rect probe: **450/450** raster-вариантов двух
  установленных fonts (×1/×2/×4, три align, tracking−2…2) без clipping/refusal.
  У сохранённого specimen raw alpha0..128, max BC3 alpha error **7**, нулевые
  alpha edges сохранены.
- Просмотрены production-rendered «Атака», «Справка», «Й AV fi» с установленным
  condensed font: читаемы на CPU1×, без обрезки; буква Й с полной надстрочной
  частью. Читаемость здесь — static specimen, **не игровая приёмка**.
- Компактные witnesses находятся в owned receipt
  `logs/agent-runs/at1-label-typography-ec3720776248486c8b77b846b392280c/kept/out/`:
  `typography-proof.png`, `typography-4x.png`, `typography-witness.json`.
  Baseline packs, recipes, source imagery и fonts не перезаписаны.

## Явные ограничения

Ненулевой tracking поддерживает только некомбинированные Latin/Cyrillic/Greek
буквы, числа, standalone punctuation/symbols и пробелы; `\n` разделяет строки.
Combining marks, RTL/cursive/contextual scripts, CJK, control/ZWJ sequences
отвергаются в этом режиме, а не разбиваются молча. Для shaping оставить tracking0
и использовать whole-run Pillow/font; наличие glyph coverage и качество shaping
этим инструментом не сертифицируются, автоматического font fallback нет.

Нет gradient/glow/shadow/vertical text, bitmap squeeze, automatic wrap, ellipsis,
word chopping, font installation/instancing, painted-background inpainting или
редактирования оригиналов. Source без transparent erase colour явно отвергается.
Raw GS alpha>128 не принимается. Уже существовавшие native format/key/CLUT/mip
ограничения остаются; source-upload proof не означает actual draw-state match,
90-minute coverage, GPU acceptance либо принятие всех80надписей в игре.
