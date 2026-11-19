# Настоящие 16:9: Japanese retail, доказанная проекция и граница готовности

> Историческое исследование прежнего projection core. В текущей ветке записи
> widescreen в регистры камеры и clipping-константы удалены; проекцией отправленной
> геометрии управляет native renderer. Актуальный контракт и неперенесённые ранние
> проверки видимости описаны в [native-widescreen.md](native-widescreen.md).
> Результаты старого PLAYER ниже не являются проверкой нового пути.

## Проверка на Windows: сюжетная сцена, ролик и первый бой

В PLAYER `ffd23bc7b` камера работает в 16:9, но это ещё не верно для всего интерфейса. Два запуска с пустыми пользовательскими каталогами, одинаковым вводом и 118 установленными компонентами дошли до первого боя без ISO. Ниже — снимки конечного буфера окна 2560×1440 при масштабе рендера 100%, не снимки до вывода. В каждом режиме исполнено 28 002 игровых кадра без отказов вывода.

| Кадр | Результат 4:3 против 16:9 |
|---|---|
| 8400, 14400: разговор в зале | По бокам видна дополнительная архитектура. Медиана корреляции яркости текстурированных участков в исходном масштабе — 0,998 на обоих кадрах; при простом растяжении 4:3 — 0,067 и −0,050. |
| 22000: заставка | На обоих запусках область вывода — 1920×1440 с полями по 320 px. Конечные кадры совпали пиксель в пиксель. |
| 26000, 27999: арена и бой | Арена расширяется по горизонтали: корреляция участков при сохранении масштаба — 0,960 и 0,988; при растяжении — 0,071 и 0,026. Это результат для игрового мира, не для всех спрайтов HUD. |
| 27999: панель HP/MP | Панель растянута: при неизменной высоте расстояние между двумя контрастными вертикальными границами выросло с 300 до 400 px. Внутренняя часть панели совпадает с эталоном гораздо лучше после обратного сжатия по X (0,984 против 0,195 без коррекции). |

Отдельный дефект — нижняя правая стрелка продолжения диалога: на лесном кадре 9000 цветная часть занимает 72×115 px в 4:3 и 96×115 px в 16:9, правый отступ — 90 и 120 px. Это не маркер взаимодействия над персонажем и не [шкала встреч](encounter-gauge-widescreen.md). Для регрессии сравнивайте эти элементы по отдельности. Частоту и качество звука по этим ускоренным прогонам со снимками не оцениваем.

## Исходное исследование проекции (до интеграции)

**Найден именно японский community-патч, и его два пути проекции подтверждены на собственном retail ELF.** Подготовлен отдельный `native/at1_widescreen.hpp/.cpp`: 3D Hor+ (`X × 0.75`), аналогичная коррекция scene/camera 2D-матрицы и два коэффициента боковых battle-плоскостей. Это не переименование DAR и не масштабирование готового кадра.

**Это подготовленный projection core, НЕ готовое полное «нормальное 16:9».** Он не подключён к runtime/launcher. HUD, портреты, меню, FMV и полноэкранная 2D-иллюстрация требуют отдельной проверки/классификации слоёв; их автоматическое центрирование здесь не придумано. До неё нельзя заменять штатное 4:3 этим режимом по умолчанию. Wider-view не создаёт рисунок/геометрию за авторской границей сцены.

В этой задаче изменены только новые module/test/doc файлы. Ни `runtime-desktop-v2`, ни frozen `runtime-port`, `main`, CMake, launcher, instrumenter, private generated units, ISO/ELF/RPK не изменялись. Полная игра, платные web-маршруты, новые SDK не запускались/не использовались.

## 1. Авторитетный источник и идентичность

1. [PCSX2 patches: SLPS-25604_C77C957B.pnach, закреплённая ревизия](https://raw.githubusercontent.com/PCSX2/pcsx2_patches/efd872286d9b2ae77530b82fbc56a3110caad960/patches/SLPS-25604_C77C957B.pnach). Заголовок **Ar tonelico: Melody of Elemia (J) (SLPS-25604)**, `Widescreen 16:9`, `gsaspectratio=16:9`, автор **nemesis2000 (pnach by Arapapa)**. Прочитан полный файл, не только search snippet. [GitHub history API](https://api.github.com/repos/PCSX2/pcsx2_patches/commits?path=patches/SLPS-25604_C77C957B.pnach&per_page=1) даёт эту ревизию как последнее изменение данного файла; это не утверждение о HEAD всего репозитория.
2. [Страница nemesis2000](https://nemesis2000.narod.ru/a.html) отдельно объясняет исходные/новые последовательности **SLUS-21445**. Она полезна для происхождения и смысла, но её USA-адреса НЕ перенесены на JP.
3. [Обсуждение USA 21:9, 28 июля 2026](https://forums.pcsx2.net/Thread-Release-Ar-Tonelico-Melody-of-Elemia-USA-21-9-Ultrawide-Patch): автор сообщает пустые края некоторых диалоговых сцен и ограничение авторскими фонами; это вторичный опыт **USA/21:9**, не приёмка JP/16:9. Никакие адреса оттуда здесь не используются.

Повторно измерен собственный ELF:

- private root: `/home/xipong/agent-work-main/builds/ArTonelicoNative/private/`;
- `retail-files/SLPS_256.04`, **9 974 324 bytes**;
- SHA-256 **`2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`**;
- ELF PT_LOAD: file offset `0x1000`, VMA `0x100000`, file size `9938616`, memory size `12745834`;
- следовательно, для приведённых file-backed адресов file offset = **VMA − `0xff000`**. Не применять это правило к BSS/другому ELF;
- `C77C957B` — идентификатор community PNACH; в этой задаче отдельно PCSX2 CRC не вычислялся. Допуск модуля основан на **полном SHA-256 + original RAM words**, а не на имени файла или одном serial. Английский prototype с тем же именем `SLPS_256.04` не допускается.

## 2. Все 11 community-замен, сверенные с JP retail

Это EE VMA и little-endian **word values**, не hex-byte strings.

| Адрес | Original word | PNACH word | Назначение |
|---|---|---|---|
| `0x003424b4` | `00000000` | `3c013f40` | `lui at,0x3f40`: raw float `0.75` |
| `0x003424b8` | `00000000` | `44810000` | `mtc1 at,f0` |
| `0x003424c0` | `00000000` | `4600c602` | `mul.s f24,f24,f0` |
| `0x00a77b74` | `44800000` | `44400000` | float `+1024 → +768`, side-plane coefficient |
| `0x00a77b7c` | `c4800000` | `c4400000` | float `−1024 → −768`, opposite side |
| `0x001a24e8` | `3c0e00a8` | `3c014440` | `lui at,0x4440`: raw float `768` |
| `0x001a24ec` | `25ce8814` | `44810800` | `mtc1 at,f1` |
| `0x001a24f0` | `c5c10000` | `46010042` | `mul.s f1,f0,f1` |
| `0x001a24f4` | `46010002` | `e6810090` | `swc1 f1,0x90(s4)` |
| `0x001a24f8` | `e6800090` | `3c014480` | `lui at,0x4480`: raw float `1024` |
| `0x001a24fc` | `c62000e8` | `44810800` | `mtc1 at,f1` |

Дополнительные важные witnesses: `0x3424bc = 4613ad43` (`div.s f21,f21,f19`), `0x3424c8 = 4613a503` (`div.s f20,f20,f19`), `0x3424d0 = 0c0d07da` (call `0x341f68`), `0x1a24e4 = c62000e8` (load zoom), `0x1a2500 = 46010002` (следующее original умножение Y). Два NOP в `0x3424c0/0x3424c4` нельзя перепутать с началом новой функции.

### 3D consumer, не просто найденный float

`unit_0090.cpp`, builder entry **`L_00342450`**:

- `f24` получает входной horizontal coefficient `f13`;
- `0x3424c0` уменьшает **только `f24`** в `0.75` раза;
- далее `0x341f68` строит identity матрицу без COP1-вычислений;
- `L_00342500` сохраняет `f24` в local matrix `[sp+0]`, vertical `f23` в `[sp+20]`; depth/translation остаются исходными;
- реальный VU matrix consumer **`0x341c70`** записывает итог в выходную матрицу.

В native slice test входы X=2, Y=3 дают **M00 `2 → 1.5`, M11 `3 → 3`**; остальные 15 words итоговой матрицы совпадают. Горизонтальный охват при том же clip bound расширяется **`2/1.5 = 4/3`**, вертикальный не меняется. При выводе DAR16:9 коррекция `0.75 × ((16/9)/(4/3)) = 1` сохраняет пропорции проецируемого объекта. Это доказательство проекции; не доказательство наличия ресурса за новым краем или отсутствия culling во всех сценах.

### Scene/camera 2D consumer

В **`L_001a24e0`**, `unit_0028.cpp`, `f0 = [s1+0xe8]` — динамический zoom/scale, не константное «соотношение сторон всего UI».

Original `0x1a24e8..0x1a24fc` загружает `1024` из `0xa78814`, умножает zoom, пишет X в `[s4+0x90]` и повторно загружает zoom. PNACH вместо этого пишет **`zoom × 768`**, оставляет `f0=zoom` и подготавливает `f1=1024` для следующего original `0x1a2500`. Результат:

- X `[s4+0x90]`: `zoom × 1024 → zoom × 768`;
- Y `[s4+0xa4]`: `zoom × 1024`, без изменения;
- Z `[s4+0xb8]`: `zoom × −1024`, без изменения;
- original scale-table `0xa78814/0xa78818` **не патчится глобально**.

Не заменять это на `f0 *= .75`: тогда вместе с X изменятся Y/Z либо нарушится оригинальная цепочка. Не переставлять операнды COP1 «по коммутативности»: runtime EE multiplier учитывает их порядок/flags. Модуль использует `fp::ee::mul`, не host `float`.

### Battle-side data действительно потребляется

`unit_0015.cpp`, область после **`L_00154e90`**, не неиспользуемая data-константа:

| PC | Word | Наблюдаемая связь |
|---|---|---|
| `0x154f50` | `3c0f00a7` | база `0xa70000` |
| `0x154f54` | `25ef7b74` | адрес `0xa77b74` |
| `0x154f58` | `c5e00000` | чтение float |
| `0x154f5c` | `e4800440` | запись в camera object `[a0+0x440]` |
| `0x154fd4` | `3c0f00a7` | база `0xa70000` |
| `0x154fd8` | `25ef7b7c` | адрес `0xa77b7c` |
| `0x154fdc` | `c5e00000` | чтение float |
| `0x154fe0` | `e4800450` | запись в camera object `[a0+0x450]` |

Далее original код нормализует/преобразует эти векторы. Тест исполняет actual load/store consumers и получает `+768/−768` в camera object. Это подтверждение связи data→consumer; полный battle render остаётся игровым gate.

## 3. Точный integration seam для родительского агента

**Не применять PNACH code-word writes как единственный native fix.** В static AOT host исполняет уже сгенерированные инструкции; изменение RAM по `0x3424b4` не меняет C++. Dispatch-only hook также недостаточен: прямые unit calls/local gotos обходят global dispatcher.

Модуль C++20 включает только реальные `ps2/cpu.hpp`, `ps2/fpu.hpp`, `ps2/memory.hpp`; GDI/text adapter ему не нужен. Добавить его в build и project/native include path, доступный generated translation units. Никакой runtime существующий файл здесь не изменён.

1. **Cold-boot binding, один раз на EE owner.** После успешного `load_elf`, когда PT_LOAD уже в `g_ram`, **до `ps2::boot`/любой EE-инструкции**:

   `ps2::at1_widescreen::session().bind_cold_boot(actual_loaded_elf_bytes, error)`.

   В текущем `runtime-desktop-v2/host/main.cpp` это промежуток после проверки `loaded` около811–815 и до освобождения `disc_elf`/`boot` около826–827. Для positional ELF прочитать те же actual bytes; не подставлять один путь или выдуманный digest. Модуль сам проверяет полный SHA-256 и все original RAM witnesses; только затем пишет **два data-word**. Code words в RAM остаются original для source/cache compatibility. При отказе не продолжать под видом widescreen; сообщить ошибку либо явно выбрать 4:3.

2. **3D inline hook:** в `unit_0090.cpp`, внутри `L_00342450`, **между двумя `div`**: сразу после original `f21 = div(f21,f19)` от `0x3424bc`, до `f20 = div(f20,f19)` от `0x3424c8`, вызвать:

   `ps2::at1_widescreen::session().projection_3d(c);`

   Здесь helper исполняет `lui/mtc1/mul` из трёх бывших NOP. Перенос `lui/mtc1` с b4/b8 к c0 безопасен: intervening `div` не читает `AT/F0/F24`. Первый div сохраняется; helper не трогает PC/RA/stack/budget и **не требует `return`**. Original block budget уже учитывает NOP slots, дополнительно budget не списывать. Не ставить этот callback также на `L_003424d8`: получится второе умножение.

3. **2D guarded replacement:** в `unit_0028.cpp`, `L_001a24e0`, после `r18=r20` и load `f0=[r17+232]`, вызвать `replace_2d_six_words(c)`. **При true пропустить только шесть original generated statements** от LUI r14 до повторного load f0 включительно (`0x1a24e8..0x1a24fc`). При false исполнить их без изменения. Затем в обоих случаях продолжить original `0x1a2500`, Y/Z stores и всю остальную функцию. Ни early-return из unit/function, ни изменение `c.pc` в void observer не являются этим replacement.

4. **Output DAR16:9 — только вместе с доказанными game hooks.** Старый `--widescreen` меняет лишь output geometry; новый module не делает этого самостоятельно. Родитель должен связать выбор DAR и включение game core, а не считать один аргумент реализацией проекции.

5. Пока нет сериализации host-side patch state, при `enabled()` отклонять **startup state-load, quicksave/load и warm ELF reset до RAM mutation**; cold new process остаётся поддерживаемым путём. Existing text guard не покрывает widescreen, включённый без текста. Нет hot-toggle/обратного runtime restore в этом модуле.

Есть counters `projection_3d_hits()/projection_2d_hits()` для минимального приёмочного подтверждения actual consumers. Нулевой counter не объявлять доказательством не-3D сцены: сначала проверить достижение seam/маршрут камеры.

## 4. HUD/2D/FMVs: что доказано и что НЕ сделано

- Название community-секции `2D scenes` — **не контракт для всего HUD**. Доказана конкретная camera matrix выше, не классификация каждого GS sprite.
- Не доказано, что title/menu, portraits, battle gauges, dialogue background и текст проходят эту матрицу. Поэтому модуль **не обещает корректную ширину всего UI**. В частности, прямые screen-space primitives при одном DAR16:9 могут остаться растянутыми.
- Нельзя исправить это глобальным `GS sprite X *= .75`: sprites могут быть мировыми billboard/эффектами, а HUD может содержать и другие типы primitives. Нужен реальный producer/pass identity, затем centered-safe-area transform для выбранного слоя.
- **Правильная целевая политика:** 3D/доступный scene view — Hor+; original 4:3 FMV и нерасширяемое full-screen 2D art — centered4:3 с боковыми полями; HUD — исходные пропорции и целиком в безопасной области либо разнесённые anchors после source proof. Эта политика здесь описана, **но автоматическое переключение/композитинг не реализовано**.
- Отдельный IPU decode сам по себе не доказывает «весь текущий кадр — FMV»: игра может композить movie texture и UI. Без runtime producer evidence не включать глобальное pillarbox по факту одного IPU обращения.
- Все existing JP FontList/glyph-cache/GDI virtual ASCII/Russian hooks остаются прежними. Модуль не меняет CP932, advance, glyph quad/UV, typewriter, dialogue VM, выборы и completion. Это inspection scope, не новый actual JP/GDI acceptance run.
- Пустые края authored background не заполнять выдуманной offscreen art и не скрывать проблему stretch/crop. Для таких сцен допустим явный centered4:3 fallback после их классификации.

## 5. Проверки и private provenance

Выполнено:

```text
/home/xipong/agent-work-main/scripts/agent-storage run \
  --task at-widescreen-research --keep out/widescreen-receipt.json -- \
  /home/xipong/agent-work-main/scripts/agent-python \
  /home/xipong/agent-work-main/projects/ArTonelicoNative/tests/test_widescreen.py
```

**2/2 PASS**: полный source SHA/PT_LOAD/word checks, existing C++20 compiler + real runtime headers, default-disabled byte-identical CPU, refusal без partial RAM writes, повторный bind, invalid destination до CPU mutation, по4096 raw-bit семантических случаев для обоих hooks (включая unusual EE float/FCR31), actual 3D builder→identity→VU matrix, три dynamic zoom значения для original 2D consumer, actual battle data consumers. Counters последнего прогона: **3D4097 / 2D4099**. Private slices сохранялись только во временном agent-storage и удалены вместе с executable; в source их копий нет.

Последний compact receipt:

`/home/xipong/agent-work-main/logs/agent-runs/at-widescreen-research-0a809440820e4100876629e780950979/kept/out/widescreen-receipt.json`

Исследованные private generated files (`generated/retail-2f0a3fe2-text-ascii/`):

| Unit | SHA-256 |
|---|---|
| `unit_0090.cpp` | `e8b4bb0aba3a9eb45fb597e37ed6b7d7a4d648de078ca522cb6974a094a3416f` |
| `unit_0028.cpp` | `abb3d488bd063d72309291d8f13f09873ae90608afe2aa00d7a0e539df4c12c4` |
| `unit_0015.cpp` | `dae468eb77a96afc69a7fd1f94ef6b7c83f111a2dc71bf317f309e62f72ad304` |

Runtime reference worktree: `private/runtime-desktop-v2`, base **`5d1ebbcf133cb3c31df75a294dbe38e30734c1ce`**; его existing dirty state принадлежит родителю. Test не является Windows executable/native GS acceptance, не запускает полный game loop и не доказывает visible HUD/FMVs.

## 6. Следующий минимальный игровой gate

Родитель подключает **оба inline seams + два data-word + startup/state guards**, сохраняя существующие text hooks. На одном и том же cold input replay получить4:3/16:9 A/B:

1. Одна действительно достигнутая 3D сцена/бой: ненулевой3D hit, неизменные высота/пропорции центрального объекта, видны новые края слева/справа, нет прежнего бокового исчезновения геометрии. Сохранить actual матрицу и frame ID — не сравнивать только ширину PNG.
2. One scene-camera2D hit: Y/zoom сохраняются, X охват шире; проверить authored edges и выбрать fallback, если контента нет.
3. Диалог с JP и установленным GDI-пакетом, портретами, выборами; title/menu и battle HUD: glyph/portrait пропорции, все края/anchors/скролл и отсутствие клиппинга. Если слой неверен, найти его producer seam; не ослаблять text hooks.
4. Один настоящий FMV и одна статичная полноэкранная картинка: centered4:3, не растянуты/не обрезаны. Это отдельный composition/pass gate, отсутствующий в данном core.

Если пункт3/4 ещё не выполнен, честная пользовательская формулировка — **«экспериментальный Hor+ projection core; обычный режим остаётся4:3»**, не «полная поддержка16:9».
