# Диагностика происхождения материала позднего кадра

## Текущий контракт

Нативный scanout не доказывает отсутствия packed CLUT/raster consumers.
Число decode не равно числу материалов. Прежде чем удалять writer,
свяжите исходный ресурс и его живой lease с каждым читателем, версией
palette и эффективным sampler/texture. Доказательство не получается из
фиксированного TBP/CBP, имени боя или номера кадра.

| За что ещё отвечает старый тракт | Где наблюдать |
| --- | --- |
| Загрузка исходного материала и время жизни | `0x10A3A8 → pre_tim`, `0x10D520 → foreign_tim`: декомпрессор `0x103AA4` передаёт длину, named/FP-код — image descriptor, до GIF. Сброс `0x10C5D8` и release `0x10D0B0` снимают lease. У HiP/Tex2d отдельный автор. |
| Семантика палитры | `gs.cpp::load_clut` сохраняет `CLD/CBP0/CBP1`; физический `gpu.cpp::load_clut` шириной 16/256 наследует остальную часть 512-entry slot. Тип исходного draw не отменяет запись: прямой цвет сам CLUT не читает, но следующий indexed draw может взять неперезаписанные entries. |
| Версия packed-источника | `queue_pre` заказывает чтение после предыдущих upload/copy/draw. `id_clut` и `g_hd` отражают версии и известные биты; `CBP`, `CSA` и номер slot не заменяют ни источник из архива, ни ревизию читателя. |
| Реальные читатели | `emit_decodes` → `gs.wgsl::decode` читает исходные texels и latched CLUT; `kRaster` с in-place sampling и нативный shader `hwdraw.wgsl::texel_axes` также читают CLUT. Устаревший `kRaster` отдельно владеет packed color/depth для последующих Z/DATE/ALPHA/mask, local-copy, feedback и резервного пути показа. Native scene на Present сама по себе эти зависимости не снимает. |

У `effect_author::Image` неизменяемый RGBA и поколение владельца;
`textured_effect_source::decode_tim2_bilinear_material` доступен как
декодер исходного TIM2 T8. Сам факт декодирования не заменяет reader.
Ветка `at1_battle_particle_binding::author_rotated` на source 0x1626E8
принимает четыре вершины, tint, fog, индекс рецепта и аутентифицированный
ресурс; это не разрешение пропустить остальные эффекты. Отдельный
packed consumer может требовать CLUT writer даже при native scene.
Source binding/lease, effective sampler, прозрачность, Z и blend,
неизменяемые изображения/range и порядок пакетов сохраняются.

## Воспроизведение диагностики

Инструменты для private exact-source build, не штатный PLAYER:
из отдельного checkout, с новым каталогом `$AGENT_OUT_DIR`.

```sh
python -B tools/instrument_material_origin_census.py . > "$AGENT_OUT_DIR/material-census.patch"
git apply --check "$AGENT_OUT_DIR/material-census.patch"
```

Применить только в отдельном приватном checkout с
`upstream/runtime/runtime/include/at1_material_origin_census.hpp`;
новый `source_tree_binding.py snapshot`, затем
`build_windows.py --source-binding … --qualify-authored-effects`.
Запуск от cold boot, не state-load или GPU benchmark. В окружение
самого Windows PLAYER: `AT1_MATERIAL_CENSUS=FIRST:LAST`,
`AT1_RENDER_TAIL_TRACE=FIRST:LAST` и
`AT1_MATERIAL_CENSUS_FILE=<absolute-new-Windows-output>`. Сохранить
native.log и sidecar вместе. Это частный диагностический build,
не SOURCE/PLAYER export.

Контракт вывода:

- `kind=asset` — проверенные до GIF caller и descriptor, готовые декомпрессированные байты, EE frame, SHA-256, offset, size. Захват активен с загрузки игры до конца окна: ресурс может быть загружен до начала окна. Повтор одинаковой последней версии для того же descriptor не дублируется; это каталог кандидатов, **не журнал lease**. До 2 MiB на ресурс, 96 MiB в файле, 4096 ревизий; `gap=` или `stored=0` означает неполноту. Для изменяемых палитр, сформированных после TIM-парсера, и других загрузчиков совпадение может отсутствовать.
- `kind=submit` привязывает `serial` к штатному source marker; `kind=command` сохраняет порядок, включая покрытые (`active=0`) и другие возможные writers. `kind=clut` берёт реальный input/output slot и диапазон из команды **после** cover rewrite. `kind=decode` берёт фактический setup и slot каждого запроса из scalar/batched параметров. Сначала сверить физические итоги с `at1-tail-work` этого же serial, потом соединить decode с `kind=reader` по `(serial, setup, slot)` и CLUT цепь по порядку, не по соседним строкам. При выходе за охваченную историю slot остаётся unknown.
- `kind=reader` — настроенный raster setup, не доказательство видимых пикселей или самостоятельное подтверждение исполнения. Для ограниченного числа disjoint indexed decode наблюдается хеш полного исходного RGBA из **существующего** CPU shadow с latched CLUT; это `rgba-shadow-only`, не GPU readback, не raw index/CLUT ID и не lineage. В частности, совпадение RGBA не разрешает удалить load и может скрывать неиспользованные или одинаковые entries. Неизвестные биты, override, захлёст, mip/region и истощение бюджета не подменяются идентичностью asset. Нативные-only читатели вне этого списка должны быть проверены отдельно.

Для связывания reader с автором (не по адресу VRAM):

```sh
python -B tools/instrument_pipe_material_census.py . --late-reader > "$AGENT_OUT_DIR/late-owner.patch"
git apply --check "$AGENT_OUT_DIR/late-owner.patch"
```

Повторно обновить snapshot и собрать `--qualify-authored-effects`.
`AT1_LATE_MATERIAL_OWNER=FIRST:LAST[,FIRST:LAST]` ограничивает
owner-bind window; с полным census тоже задать его две переменные.
`marker` — предыдущий EE/render marker, не submit serial. Join
делать на одном запуске и реальном порядке; `owner=unknown` —
действительный TEX0 без установленного владельца. Не доказывает
lifetime detached buffer, VU-copy и изменения latched palette;
никакой CLUT/raster не снимается.

Из полученных архивов, без запуска игры:

```sh
python -B tools/summarize_material_origin_census.py "$PROBE_ZIP" "$MATERIAL_BIN" --source "$SOURCE" --cbp "$CBP_HEX"
```

Оригиналы `kind=asset/command/submit/clut/reader` и raw bytes сохраняйте
как одно evidence set. `tools/instrument_late_material_owner.py`
разрешает verified ELF/AOT instructions, descriptor и виртуальный
packed reader; проверяйте отсутствие gap, независимые palette/color и
source identity. Диагностический patch и захват не являются source
пакетом PLAYER. Для соседних exact-source захватов и тайминга —
[методика сравнения](../../testing/native-player-baseline.md).

## Открытая граница

Неперенесённый compatibility reader остаётся владельцем необходимых
packed writes/CLUT, пока не доказана его замена; синхронный
qualification-only particle hook с receipt не считается штатным motion
producer. Для переноса необходим точный ordered ownership, а не
расширение лимита private tape.


## Компонентная проверка

- `tests/test_battle_particle_source.py` и
  `tests/test_late_particle_ingress.py` — аутентифицированные source,
  исходная геометрия, GIF/Motion ingress; qualification не production.
- `tests/run_direct_material_wgpu.py --eff2-data <installed-component-root>`
  — реальные материал/decoded-cache проверки с retail-входами;
  `tests/run_decode_batch_wgpu.py` — batched decode против scalar.
  `--reference-only` запускает лишь baseline scalar fixture.
  Отсутствие retail-входов не является PASS source проверки.
