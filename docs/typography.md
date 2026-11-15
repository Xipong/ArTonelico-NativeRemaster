# Типографика русского native-порта

## Выбор и статус

**Основной русский текст — M PLUS Rounded 1c Medium, 500. Дополнительный книжный акцент / альтернативный русский текст — PT Serif Caption Regular, 400. Японский, Hymmnos, кнопки и исходные TIM2 по умолчанию не заменять.**

Доставлены неизменённые TTF, лицензии, [профили](../assets/fonts/profiles.json), [рендерер исторических образцов](../tools/render_font_specimen.py) и [проверки](../tests/test_font_specimen.py). Основной профиль **подключён к native dialogue**: в настоящей первой сцене прошли короткая реплика с нормальной пунктуацией и длинный русский текст на пять строк с переносами по словам, `Ё`, цифрами и Latin. Японское имя осталось исходным. PT Serif Caption остаётся альтернативой, показанной в отдельных образцах; её игровой кадр здесь не заявляется.

## На что смотрели в оригинале

Изучены реальные японские кадры, не образцы из каталога шрифтов:

- `private/evidence/retail-gameplay/last-frame.png`: диалог Лайнера `親父ー！！` и подпись `ライナー`, внутренний кадр 640×448.
- `private/evidence/retail-first-scene/contact.png`: уведомление о карте памяти, заставка, главное меню и пролог.
- Новый `private/evidence/external-gs/boot/last-frame.png`: фактический родительский EE-AOT + PCSX2 GS boot, японское уведомление `このメモリーカード（ＰＳ２）はフォーマットされていません。`. На нём ровные светлые штрихи на тёмной полупрозрачной панели, без явного повреждения букв. Это свидетельство исходного японского стиля, **не проверка новых русских шрифтов**.

Основной японский набор — **Gothic / sans**, умеренно плотный, почти равномерные штрихи, квадратная ячейка, мягкие окончания, не контрастная Mincho-антиква. У имени в диалоге отдельное тяжёлое оранжево-белое оформление. Фэнтезийность несут рамки, орнамент, знак игры и отдельные Latin/Hymmnos-атласы; превращать весь диалог в декоративную антикву оригинал не требует.

Дополнительно действительно прочитан встроенный в bound retail ELF FontList и его **24×24 / 4-bpp** банк, а не только `font.fp`. В частном contact sheet стоят его настоящие японские тайлы. Из уже извлечённых `FO_HGGBP.tm2` и `HYM_U.tm2` показаны ограниченные превью: low-nibble-first, первая CLUT, PS2 alpha ×2. Это справка по характеру рисунка, не новая универсальная спецификация TIM2 и не патч атласов. Исходные адреса и ограничения — [native-text-hooks.md](native-text-hooks.md), раздел 6.

## Три реально отрисованных кандидата

Сравнение сделано **с фиксированным advance образца 24 px**, а не с незаметно включённой пропорциональной вёрсткой. Это шаг тестового изображения, **не утверждение об экранном native advance**: в игре он задаётся независимо полем `T+22`, по умолчанию dialogue setup выбирает 22 px. Точные единицы и две отдельные точки measure/draw разобраны в [native-text-metrics.md](native-text-metrics.md). Все три семейства имеют 66 русских букв, включая `Ёё`; это проверено по cmap и непустым различным растеризованным тайлам.

| Семейство / начертание | em / baseline в тайле | Наблюдение на 24×24 и 1280×800 | Решение |
|---|---|---|---|
| **M PLUS Rounded 1c Medium**, 500 | **20 / 19** | Чистые открытые формы, мягкие окончания без игрушечной декоративности; русский и собственный японский образец выглядят одной системой. Кириллические `Дд`, `Йй`, `Ёё`, `Щщ` различимы. Ближе всего к исходному Gothic. | Основной русский body; японский всё равно оставить оригинальным. |
| **PT Serif Caption Regular**, 400 | **22 / 20** | Более книжный, явные устойчивые засечки и широкие просветы. В маленьком образце менее изящный, но устойчивее Lora; на большом тёмном поле добавляет уместный фэнтезийный акцент. Не совпадает с японским Gothic. | Сохранён как дополнительный заголовочный / serif-body профиль, не включать автоматически во все диалоги. |
| **Lora Medium**, variable `wght=500`, версия 3.008 | **20 / 19** | Настоящий образец сравнен. Плавнее и литературнее, но мелкие контрастные засечки и более сложный рисунок при 4 bpp уступают Caption по устойчивости; с оригинальным Gothic менее цельно. | Не поставлять третье семейство. Его файл был временным, остались изображение и hash. |

Файлы не модифицированы и не subset-нуты. Сохранены **ровно два выбранных TTF**, суммарно **3 832 216 байт**. Нет зависимости от установленного Arial и нет системной установки шрифтов.

### Существенное ограничение внешнего вида

В старых образцах видно разреженное письмо с фиксированным шагом 24 px. **Текущий native proportional-путь исправляет это настоящими GDI advances в обеих ветках measure/draw и переносами по пиксельной ширине**, а не сжатием PNG. Atlas 24×24 не равен экранному шагу: native D задаётся `T+22`. Контракт — [native-text-metrics.md](native-text-metrics.md) и [адаптер](native-russian-adapter.md).

## Точные параметры для native-владельца

Канонический контракт — `assets/fonts/profiles.json`; пути в нём относительно корня поставки проекта.

| Поле | Основной body | Альтернатива |
|---|---|---|
| File | `assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf` | `assets/fonts/ptserifcaption/PT_Serif-Caption-Web-Regular.ttf` |
| **Точное имя GDI / name ID 1** | **`Rounded Mplus 1c Medium`** | **`PT Serif Caption`** |
| Typographic family / ID 16 | `Rounded Mplus 1c` | отсутствует; использовать ID 1 |
| Full name / ID 4 | `Rounded Mplus 1c Medium` | `PT Serif Caption` |
| Weight | `500` | `400` |
| GDI character em / `lfHeight` | `20` / **`-20`** | `22` / **`-22`** |
| Baseline от верхнего края тайла | **`19`** | **`20`** |
| GDI фактический ink union, right/bottom exclusive | `[3, 0, 21, 24]` | `[0, 0, 24, 24]` |

**Google Fonts display name `M PLUS Rounded 1c` не совпадает с именем внутри поставляемого TTF.** `CreateFontW(..., L"M PLUS Rounded 1c")` нельзя считать успешным выбором этой гарнитуры. Проверять точный `GetTextFaceW`, weight и наличие glyph indices, отказывать при substitution.

Рекомендуемый consumer: прочитать проверенные bundled bytes, зарегистрировать через **`AddFontMemResourceEx`**, удерживать буфер до завершения работы и вызвать `RemoveFontMemResourceEx` при закрытии. Это действительно прошло на Windows без HWND. В этой среде `AddFontResourceExW(FR_PRIVATE)` для WSL UNC-пути вернул 0; memory registration тех же bytes прошла. Это ограничение наблюдавшегося пути, а не утверждение, что file-registration не работает с локальными Windows-путями.

Использовать `DEFAULT_CHARSET`, `ANTIALIASED_QUALITY`, `GGO_GRAY8_BITMAP | GGO_GLYPH_INDEX`. Размещение: `x=(24-blackBoxWidth)/2`, **`y=explicitBaseline-gmptGlyphOrigin.y`**. 0..64 grayscale → `(v*15+32)/64`, младший nibble — левый пиксель. `tmAscent` здесь **22 / 23**, это **не** baseline тайла. Перенос старой Arial-политики `min(22, tmAscent)` неверен для этих файлов.

При первом em=22 / baseline=20 Mplus реально отказал на `Й`: верх уходил в y=-1. Размеры профиля уменьшены после измерения, а не после принудительного crop. На выбранных параметрах обе гарнитуры прошли все 66 букв в FreeType **и** Windows GDI. При этом часть ink касается верхнего/нижнего края; у Caption встречается ширина 24. **Не добавлять stroke/outline внутрь тайла**: запаса нет. Для такого эффекта нужен меньший em и новая проверка. Не двигать только `Ёё`: baseline должен оставаться общим.

Эти параметры используются реальным FontConfig. Bundled bytes, точный face, baseline, cold-boot lifetime и private memory registration подключены. Исходные Japanese/Hymmnos/icon banks не перезаписываются; наличие японских glyphs в Mplus не означает замену оригинала.

## Пунктуация, пробелы, строки

Unicode overlay переводчика остаётся каноническим. Текущий V2 compiler отправляет 95 printable ASCII в собственный strict-CP932 PUA-диапазон `F040…F09F` (без `F07F`), не пересекающийся с 2279 original FontList pairs. Native GDI рисует их тем же bundled шрифтом: пробел, Latin, цифры и пунктуация получают реальные advances. Original fullwidth glyphs/cache остаются исходными. Для общего virtual-domain pen используется inset1 texel без увеличения advances; это сохраняет отрицательный bearing `j` без crop.

Для текущих story dialogues U+2026 дополнительно получает private F0A0 и Western period-baseline placement при неизменном GDI advance; original8163, choice/UI и legacy fullwidth сохраняются. См. [native-ru-presentation.md](native-ru-presentation.md). Это additive scalar, не расширение ASCII95 API.

Ниже сохранена **историческая fullwidth-карта образцов**, воспроизводимая через `--legacy-fullwidth-ascii`, а не текущий default:

- ASCII space → `U+3000` (CP932 `8140`), **24 px**, действительно пустой исходный тайл. Это не half-space; NBSP/thin-space и запрет переноса этим не реализованы.
- `.,!? :;` → соответствующие fullwidth `．，！？　：；`; скобки / квадратные скобки / slash → `（）［］／`. Каждая конечная единица — два байта CP932 и реальный glyph исходного bank 0.
- `…` → исходный `U+2026` (`8163`); дефис / en dash / em dash → исходный `U+2015` `―` (`815c`). Это явно оговорённая потеря различия форм, не нормализация исходного перевода.
- `«»` → исходные `“”` (`8167` / `8168`), `„` → `“`. В настоящем CP932 `«»` и em dash напрямую не кодируются; одних glyphs в TTF для такого consumer недостаточно.
- Цифры `0..9` → исходные fullwidth `０..９`. Существующие японские символы и opaque controls не нормализовать через NFKC.
- Одинарные ASCII bytes не посылать в legacy parser как обычный русский текст: они пересекаются с языком команд. Новые строки остаются typed control runs с исходной семантикой, не сырым LF и не случайно набранным ASCII `CR`.

Glyphs исторической карты сверены с FontList. В старых образцах пунктуация действительно принадлежит исходному банку; в текущем игровом V2 кадре ASCII-пунктуация принадлежит Mplus. U+2028 явно превращается в проверенный native CR; сырые LF/CR переводчика и однобайтовые ASCII-команды не инжектируются.

Репрезентативные строки образца, **не утверждённый перевод сценария**:

```text
JA, actual: 親父ー！！ / ライナー
JA, source text: だめだ、開かない。 / 完全に封鎖されてる。
RU, specimen: Папа! Ты слышишь?
RU, specimen: Дверь заперта.
RU, stress: Ёж, йод — всё тут.
RU, stress: «Ёж, йод… всё!» / ЁёйДдЩщ
```

## Источники, версии, права

Дистрибутив — официальный `google/fonts`, pin **`29b4ec6df2522a8aee279414b78a07910b065874`**. Скачивались отдельные TTF и лицензии, не репозиторий/SDK. Указанный pin — происхождение файлов дистрибутива, не заявление о воспроизводимой сборке гарнитуры из дизайнерских исходников.

- [Mplus TTF](https://raw.githubusercontent.com/google/fonts/29b4ec6df2522a8aee279414b78a07910b065874/ofl/mplusrounded1c/MPLUSRounded1c-Medium.ttf), встроенная версия **1.060**. SHA-256 `8c4bf1b2b3ec7eb1956b0603197a95dafa5981e4b17053f7948d149ecc37972d`.
- [PT Serif Caption TTF](https://raw.githubusercontent.com/google/fonts/29b4ec6df2522a8aee279414b78a07910b065874/ofl/ptserifcaption/PT_Serif-Caption-Web-Regular.ttf), **1.000W OFL**. SHA-256 `d17d47f44e840eee017f839b27dff3c94c7afe7743eff308d4bd11f7018b69af`.
- [Lora comparison-only TTF](https://raw.githubusercontent.com/google/fonts/29b4ec6df2522a8aee279414b78a07910b065874/ofl/lora/Lora%5Bwght%5D.ttf), **3.008**, ось `wght=500`; SHA-256 `822a6621ccbe8d97d20ac88c1c41f5615c9c2c202eaa75f272cd452aac6475a7`. Файл не оставлен в поставке.

Оба выбранных файла — **SIL OFL 1.1**, допускающая bundling с игрой при сохранении notices/license; шрифт отдельно не продавать. PT license скачана из [того же pinned upstream](https://raw.githubusercontent.com/google/fonts/29b4ec6df2522a8aee279414b78a07910b065874/ofl/ptserifcaption/OFL.txt). У Mplus в текущей папке GitHub отдельной OFL нет; её полный текст взят из [официального Google Fonts download manifest](https://fonts.google.com/download/list?family=M%20PLUS%20Rounded%201c). Manifest не включал copyright notice, поэтому точный встроенный `Copyright 2016 The Rounded M+ Project Authors.` сохранён отдельно в `NOTICE.txt`. Лицензия не придумана по чужому похожему семейству. Хеши license files есть в JSON. Поставлять TTF **вместе с** `OFL.txt`, Mplus `NOTICE.txt` и `profiles.json`.

## Образцы и доказательства

Все изображения, содержащие оригинальные glyphs/кадры, — **только private**, не redistributable assets:

```text
/home/xipong/agent-work-main/builds/ArTonelicoNative/private/typography/selected/
  contact.png                         # 1280×1640: actual source + 3 candidates + primary Deck-like view
  deck-1.png, deck-2.png, deck-3.png    # отдельные 1280×800 static composites, все три кандидата
  original-bank.png                   # реальные 24×24 glyphs из ELF, исходный размер
  metrics.json                        # FreeType bounds / версии / hashes всех трёх
  gdi-receipt.json                    # actual Windows, source/font/tile hashes и bounds
  mplus-rounded-medium-gdi-66.png      # фактические GDI tiles, 2× nearest
  pt-serif-caption-gdi-66.png
```

Финальный contact sheet и оба actual-GDI образца просмотрены через vision. `Ёё`, кратки `Йй`, нижние элементы `ДдЦцЩщ` читаются; выхода за тайл в измерениях нет. Background source сохраняет 640×448 aspect при fit в 1280×800. Предлагаемый текст показан отдельно с **равномерным 1.75×** масштабом, без горизонтального «улучшения» ширины. Панель в образце иллюстративная, не воспроизведённый native dialogue layout.

**9/9 тестов PASS**, включая настоящий Windows executable без окна: 66/66 различных непустых unclipped tiles у каждого выбранного файла, exact face/weight, отказ при подставном face, 4-bpp, file/license hashes, original-bank punctuation и regression отказа на oversized `Й`. Проверялись именно private bundled bytes через memory registration, не установленная гарнитура и не mock GDI.

Из любого cwd; нужны уже имеющиеся shared Pillow/fontTools и LLVM-MinGW:

```sh
WINDOWS_CXX=/home/xipong/agent-work-main/toolchains/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe \
/home/xipong/agent-work-main/scripts/agent-storage run --task at1-font-tests \
  --keep out/font-specimen/gdi-receipt.json \
  --keep out/font-specimen/mplus-rounded-medium-gdi-66.png \
  --keep out/font-specimen/pt-serif-caption-gdi-66.png -- \
  env -u PYTHONPATH /home/xipong/agent-work-main/scripts/agent-python \
  /home/xipong/agent-work-main/projects/ArTonelicoNative/tests/test_font_specimen.py
```

`render_font_specimen.py --help` описывает три `--font 'LABEL|TTF|EM|BASELINE|WEIGHT'` и bound private inputs; вывод писать в **новую** private-папку. Он не скачивает и не устанавливает шрифты, не запускает игру.

**Не проверено этой работой:** подключение новых шрифтов в actual game, cache upload, expanded-message wrapping, choices/battle routing, typewriter/save-state, Wine/Proton и настоящий Steam Deck. Для Deck файлы уже пригодны к поставке без Windows Arial, но Proton-поведение GDI и фактическая читаемость на устройстве требуют родительской приёмки. Эта работа не запускала игру или окно.
