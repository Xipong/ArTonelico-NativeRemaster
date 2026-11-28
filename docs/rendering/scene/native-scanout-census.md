# Выбор scanout, владельцы и диагностика отказа

## Текущий контракт

1. **Порядок и выбор.** `gs.cpp::post_present`/`kPresent` фиксируют frame/aspect/`DisplayRegs`; `gs.cpp::present` декодирует именно выбранный circuit в `DisplaySource`. `gpu.cpp::present` сначала `flush_all()`, затем `seal_pc_scene`; `hw::scene_position`/`scene_encode` ставят `SceneSeal` после нужных writers и перед следующими. Текущая независимая `ordered native 4:3` ветка `seal_pc_scene` использует `g_dense_classic_to_seal` и копию в `g_scene_pixels` в `submit`; она дополняет рабочий `hw::scene_picture`, а не заменяет его. Проверить две банки до расширения этой ветки: ссылка на pool/`Gen::id` идентифицирует память, не содержимое. Передавать seal конкретного поколения с layout, epoch, projection/extent и порядковой границей. Если A ещё показывается, а B частично написан, сохранять A и незавершённый B (с живой Z). Копия A должна идти до записи, меняющей A, даже если тот же buffer повторно используется. Не объявлять B готовым по первому batch; следующий read после clear→partial→write→flip должен брать именно новую версию.
2. **Aspect отдельно от содержания.** `aspect_override == 1` в вызове `seal_pc_scene` сейчас служит также `non_movie_source`; `hw::scene_picture` использует его для sprite/canvas-only и широкого долгого retention. True classic triangle path уже работает; для классической sprite/canvas сцены нужен свой положительный признак полноты и non-movie, не снять проверку глобально. Сохранить правильное центрированное 4:3, queued projection, следующую extent при Preview/Keep/Cancel и отказ при несовпадении projection. Overlay, half-fields, смещения, ясность film disposition требуют своего доказательства; первый GS field после progressive native не смешивать с невыписанным previous field. Не выдавать `kDisplay`→копию как native re-rasterization.
3. **Промежуточные ресурсы.** Версия чтения — точные VRAM/page/lane, CLUT slot или immutable плотная поверхность в данной позиции, а не TBP или frame id. Учесть transport, depth и CLUT side effects. Простой native target можно seal без `kDisplay`; это не означает, что kRaster/transfer можно пропустить для другого гостевого читателя. Для migrated writer — одна авторитетная запись и упорядоченный export только нужных packed lanes/coverage для реальных CLUT/texture/CPU/local-copy читателей. Не воспроизводить пририсованную сцену вторым рендерером ради отчётности и не обобщать CT16 на любую неизвестную feedback/read-write пару.
4. **Не менять владельца показа.** `encode_picture`/UI получают неизменяемый sealed color + параметры и source token; cap/drop/worker/present ACK, capture и pointer берут тот же token/фактический fitted. `present_again` — blit-only, без потребления следующего GS всплеска, смены deinterlace history и без нового ACK. Отказ на новом источнике возвращает его **текущую** canonical картинку, не последний успешный native кадр и не чёрный кадр. Mixed source dispositions обозначать в аудите отдельно от swap success.

### CT24 System и запись страниц

`gpu.cpp` передаёт действительные upload operands в
`hwdraw.cpp::scene_writer`. `scene_ct24_upload` / `scene_upload_rebase` /
`scene_mirror_upload` поддерживают оба расположения CT24 16×16
patch: 640 pitch, DBP=0/Y=448 физически соответствует DBP=0x1180/Y=0.
Только RGB24 lanes изменяются; high-byte, реальные Z/alias overlaps,
порядок читателей и поколение банка сохраняются. Не смешивать upload и
local-copy: `kCopyRead → kCopyWrite` фиксирует версию источника между
двумя операциями. `draw_native_ui` вычисляет реально записываемые
страницы после scissor, а не по исходному прямоугольнику.

Нативная 4:3 dense ветка и wide bank owner имеют разные условия полноты.
Отсутствующий proof приводит к текущему canonical source, не к
удержанному неподходящему изображению; истинный 4:3, FMV и fade не
считаются дефектом wide сами по себе. У завершённого RGB и рабочей Z
разные lifetime; не отзывайте цвет только потому, что следующая
цель начинает использовать ту же глубину.

### Вихрь при входе в бой

Вихрь — игровой эффект: CT24 copy из другого банка, затем две CT16S
треугольные проходки со своим ordered source. `scene_bank_copy.hpp`
допускает эквивалентные карты координат и точные 1× taps только для
живого disjoint цвета. Native apron сохраняет свою RGB-пробу каждой
стороны и ослабляет её только после доказательства полной аффинной
CT16S пары с одинаковым материалом/состоянием. Не расширяет
исходную область, уже покрытый квад или Y; чужая запись, ранний submit,
неполная пара отказывают. Штатные packed writers нужны живым
гостевым читателям.
`tests/run_native_bank_clear_wgpu.py` проверяет центр, изменившиеся
боковые пробы и отдельные отрицательные случаи.

<a id="ct16-наблюдавшийся-producer-не-допуск-по-номеру-кадра"></a>
### CT16: граница производителя

CT16 не CT16S. `[0,256)×[0,256)` CT16 scratch (pitch 256) содержит
различные halfwords, исходное swizzle и независимый color/depth.
Нельзя доказать версию материала одним адресом и даже совпадающими
draw bytes. CLUT load остаётся побочным эффектом и у прямого CT16
читателя. Допуск вычисляется по фактическому writer и reader, покрытию,
реальным VRAM/page/lane и поколениям, не по номеру кадра.
См. [vram-coherence.md](vram-coherence.md).

## Как проверить

- В одинаковых изолированных запусках на том же вводе соберите непрерывный
  `--scene-audit FIRST,LAST` и `--present-frame` соседних источников.
  `tools/summarize_pc_scene_audit.py` с `--require-complete` проверяет
  диапазон; `--require-native-wide 3200x1800->2560x1440+0,0` применим
  только к окну, которое действительно должно быть wide QHD/125%.
- Первый отказ: фактический writer/reader, bank, footprints, CLUT/lane
  revisions, clear, layout, source и fitted; отдельное исчезновение
  слоя при wide frame ведёт к [geometry owner](../widescreen/native-scene-side-clip.md).
- Проверки: `tests/test_pc_scene_sprite_owner.py`,
  `tests/test_pc_scene_ct24_batch.py`, `tests/test_pc_scene_portrait_atomic.py`,
  `tests/run_native_bank_clear_wgpu.py`,
  `tests/run_fmv_whole_frame_wgpu.py --record 35` с локальными
  retail-входами. Проверяйте hold-A/build-B/flip, invalidating alias,
  resize, partial/no-op writes, real read-after-write.
- Маршруты: титул → Новая игра, System Preview/Keep/Cancel и Back,
  переходы FMV, бой и выход на поле, обычная 16:9 и истинная 4:3.
  Сопоставляйте точные pixels и input ACK. Выполняйте timing без
  scene audit/readback [отдельно](../presentation/presentation-timing.md).

## Открытая граница

Неподдержанные interlaced/feedback/layout могут законно выбрать GS
ингресс. Удалять его до закрытия реальных consumers нельзя.
Не объявляйте отдельную canonical route закрытой по среднему census.
