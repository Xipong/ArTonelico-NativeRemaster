# Battle mouse: Attack → drawn enemy → original confirm / command receipt

## V16g: исправлен реальный SPR-domain отказ геометрии

Actual V16f/JP/FHD4×/HD capture 27999..28001, normal clock, новая карта, private desktop без OS input: 372 trace rows, complete session_end footer. Из 186 rows с точным body-caller стеком `127ab0 → 1db93c → 1d582c` 135 содержат candidate 176-byte packet, advanced writer и скопированные projected X/Y. **Все 135 находятся в EE scratchpad `0x70000000..0x70003fff`**, writer slot `0xade9c0`. Для actor `0x1611c40` есть 57 таких records с ненулевым alpha и vertices внутри viewport; отдельный исходный state28000 связывает этот actor с enemy ID0/side1. Это подтверждает релевантность memory-domain, но не уникальную привязку пикселей/времени между двумя прогонами. Остальные 51 body rows не имеют candidate packet и не могут создавать hit area. Это прямое BATTLE evidence, не перенос предположения из story renderer.

`Bridge::body_draw` раньше требовал весь packet в RAM и потому отказывал этим emitted bodies. V16g использует общий read-only `sprite_packet_memory` с diagnostic reader: exact 112/176 bytes в 32MiB RAM либо 16KiB SPR, без wrap/cross-domain чтения. Для two-vertex branch больше не требуется лишних 64 bytes после фактического packet. Coordinator передаёт настоящий `PS2_SPR`; отсутствие scratch-span остаётся отказом, не fallback на посторонний RAM.

Тест на исходном retail actor/sprite producer с SPR output сначала воспроизвёл прежний отказ (`missing body must not reuse prior snapshot`). После ремонта production target producer, source packet boundaries, Linux/native Windows trace observer, command/target/coordinator/kernel прошли **9 pytest cases**. Затем расширен и отдельно пройден coordinator case: SPR geometry → successful present ACK → typed pointer → настоящий target setter → native committed enemy202/count1. Это CPU fixture с контролируемым focus, не физическая мышиная приёмка. Реальные RAM/SPR end boundaries, truncated spans, zero/unknown/wrapping domains проверены; старые owner/stack/source/projection/alpha/focus/input-priority/staleness guards сохранены.

Actual capture: `logs/agent-runs/at-battle-packet-domain-a27e92cf906840549617b4efeb106540/kept/out/battle-packet-evidence.zip`. Source исправлен; Windows V16g полностью собран заново (178 game units, без cache reuse), поскольку изменён public header. Historical V16.4-dev2 остаётся неизменным и этого ремонта не содержит. Mouse Attack→target→effect требует своей отдельной живой приёмки.


## Реальная controller-only атака: отдельная от мышиной приёмки

V16e/JP/FHD4×/HD, private non-input desktop, normal clock,28800frames, новая тестовая карта, exit0. Исходные56импульсов заканчивались27900:circle:6; прежнее увеличение frame limit до42000 само по себе tape не продлевало. Circle/Cross mapping менять не требовалось: original target consumer принимает новый pressed0x2000, а setup очищает предыдущий edge.

Один добавленный **28200:circle:12**, после него никаких дополнительных кнопок:
- 28000: B=0x1531d60,turn2,targetID0/count1,committed_count0,enemyHP150000.
- 28200: actual native writes IDs/count по015FEC28/015FEC38 сreturn1d1584.
- 28204: committed_ids[0],committed_count1.
- 28400: enemyHP149953,turn1; contributors132/308/396=0, allocation та же.
- 28799: состояние HP/turn сохраняется. Снижение47HP вычислено по source fields, не по screenshot или одному resource300.

Четыре production reports сделаны через существующее read-only `PS2_TEST_KEYS=<frame>:report`, без OS input/focus/desktop changes, state loads или observer RAM writes. Canonical `windows_battle_probe.py::inspect_state` проверил state version11/Cpu1456/end tag и прочитал allocation/target/HP. 17report files485056306B сохранялись только compressed; пользовательские карты/config не использовались. Это живые target commit + damage + next-turn evidence **эмулируемого контроллера**, не native mouse delivery/hit-testing или полная кампания. Mouse acceptance остаётся отдельной.

Evidence: `logs/agent-runs/at-v16e-controller-attack-8910e5584a964bd8a9132d66745ba27b/kept/out/controller-evidence.zip`. Компактные observations и реальные кадры: `logs/agent-runs/at-controller-observations-1daf6ccc118843a0a99f5ec16bd5c51d/kept/out/`. Source-grounded tape/CPU witness: `at-pad-plan-1afc15cab7d14e2783b9406f1f49898d` и `at-pad-source-51dec0f174f9437b94968d6a6b5ea99f`.


## Текущий контракт и интеграционная граница

`native/at1_battle_pointer.hpp/.cpp`, `native/at1_desktop_pointer.cpp` и pinned instrumenter реализуют **Attack0 → native target stage6 → клик по реально нарисованному enemy-body → original target setter / confirm / commit**. Bridge не пишет guest RAM, target IDs, HP или battle result. Он выдаёт запрос на оригинальный setter и один scoped operand; исходные consumers продолжают обычную игру.

**Production source integration выполнена:** checked kernel adapter `set_battle_target_pointer_focus` реализован и зарегистрирован третьим callback в `host/main.cpp`. При null callback target click по-прежнему безопасно refused до записи. Fresh AOT/source bindings и полная Windows сборка выполняются parent; до реального игрового прогона это не доказательство завершённой атаки/урона. Child не запускал игру/OS-мышь.

Поддержан обычный **single living enemy Attack, target kind0 / mode0**, до 8 целей и 128 emitted частей тела на collection. Group/self/dead/special kinds и альтернативный 3D renderer остаются исходному keyboard/controller. Не объявлять это mouse-поддержкой всех battle commands. Unknown battle stage блокирует нижние story/dialogue surfaces.

Binding: actual retail ELF SHA256 `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`, size9974324; read-only original generated source — `builds/ArTonelicoNative/private/generated/retail-2f0a3fe2-text-ascii`. Retail code/assets не копируются в public source.

## Исходные owners и consumers

**B** = battle allocation `[0x863dd0]`; **A** = current-turn actor; **W=B+0xc4e80**; **T=B+0xcce70**.

| Owner / seam | Source-bound facts |
|---|---|
| Actor / turn | `0x1d2800 → 0x1e7588` читает ID `[B+0xcd224]`; actor = `B+0xdfee0+35904*slot`, slot0..22; active byte+35817, ID+36, player side+32=0. |
| Command list | Native builder `0x1d04c8`: byte[A+588+ID] presence, byte[A+578+ID] eligibility; W+1440 count, W+1444+2*ordinal IDs; source W+1136+32*ordinal=`0x4a3468+96*ID`; flags3 enabled/1 disabled. Проверяется полный sorted native list, bitmap и source tables. |
| Command focus/confirm | Оригинальный `0x2baa74(W,ordinal)` меняет W+1068 И вызывает rebuild `0x2b9c0c`. PRE `0x2b9df4` → `0x11e830(W+40)`, READ `0x11e870`, ra=`0x2b9dfc`. Только исходный selector1 вызывает `0x2baa44` и consumer пишет A+598/+606. Нет fabricated selector return. |
| Attack target request | Actual command switch table `[0xa23db8]=0x1dfd88`, weapon resource `0x1841bc`, descriptor/kind lookup → `0x1dffa4 → 0x1d12a4 → 0x1cf7b4(6)`. Kind/mode хранятся в B+0x1a8000+6340/+6342. |
| Target lists | `0x1e1b5c → 0x1e1cf8`: native eligibility `0x1d632c`, native actor iterator `0x1d3968`, native coordinate sorting. T+84/+86 counts, T+4/+44 ID arrays, T+0/+2 selected ordinals; это НЕ actor-slot ordinal. Bridge сверяет обе перестановки, unique IDs, active slot/side/visibility и living flags +35792/+35793, +35815=0. |
| Target focus | Оригинальный leaf **`0x1e268c(T,targetID)`**, unit_0038 entry319, ищет ID в ОБЕИХ arrays и ставит оба ordinals. Нельзя записать один T+0 или принять host ordinal за slot/ID. |
| Target input | `0x1d14bc → 0x1e2704(T)`, ra=`0x1d14f8`; READ **`0x1e2710`**. Только первый confirm operand получает scoped0x2000 после настоящего setter. Native cancel/навигация/return values не меняются. |
| Target commit | Native input1 → `0x1d1530…0x1d1584 → 0x1e2214 → 0x1e2448`: выбранный ID записывается T+88, count T+104 увеличивается. После commit bridge перестаёт допускать target surface. |
| Normal Attack consumer | Native execution switch `[0xa23e9c]=0x1e17c8` → weapon lookup → **`0x1f3b84`** читает original committed target через `0x1e2468/0x1d385c` → **`0x1f3c08`** пишет normal command resource A+600, mode A+604 и получает реальный target actor. CPU witness останавливается после этой native command receipt, не симулирует animation/HP damage. |

Command opening не считается ready: W countdown12/phase1 должен завершиться original `0x13ce60/0x13d1d8` до countdown0/phase0, scale100/100, alpha128, W+13=1; selector flags&0x300=0x300, raw phase W+1464==W+1468. Closing/animation refused.

## Native widescreen target stage

The same single-living-enemy Attack target now accepts clicks in 16:9 only
after successful presentation with a matching source viewport. Enemy body
packets retain original GS coordinates; the click reverses the native scene
projection `x_display = 0.75 * x_source + 80` using the shared normalized
source viewport. Pillarboxed fallback images cannot admit wide target clicks.
The wide Attack sword uses the same inverse only on the uncolored original
triangle strip: PRE `12d134` must be the return from `1120b8`, not a cull
exit (which can also leave a vertex counter at four). The packet writer
clobbers r13, so actual successful return also fixes missing uncolored sword
hits at 4:3 without changing its other admitted paths. The original producer
copies all four projected XYZ values verbatim into the strip whose GIFtag
comes from `94b580`, with no alternate HUD placement in this call chain.
A successful matching native scene ACK is still required. Native caption
replacement, colored sword and wide ring scrolling are not admitted. This
does not change battle rules, setters, command results, HP or global pad input.

## Реальная geometry

### Attack sword / label

`0x1cf1ac → 0x2ba8e8 → 0x2ba528` проецирует ring origin в W+1104/+1108; `0x2ba288` выбирает настоящий Attack item. PRE `0x12d134`, r16=primitive, читает завершённые GS XYZ `primitive+144+16*i`, после original projection. X/16−1728, Y/16−1824; hit-test — два triangle-strip triangles, не общий AABB сцены.

Icon stack = PRE2ba288.sp−640; primitive==icon_stack, draw_sp+144==icon_stack; saved-ra `[draw_sp+64]=0x12de68`, +104=`0x12ddec`, +128=`0x2ba488`. Legacy projection counters: r13=4 (uncolored), r10=4 (colored). The completed uncolored packet return is stronger: a final-vertex cull can leave r13=4, and the emitted packet writer clobbers it. Partial/offscreen capture never reuses old geometry.

Label появляется ПОСЛЕ ring draw_end. PRE `0x2ba510`, r17=W, `[sp+24]=0x1cf1d0`, после actual `0x119060`; только selected Attack0. Exact source type25 template `0x4a3978`, width135/height29, source0x49df10, command glyph template0x49de30 и native origin `(W+1104−196,W+1108−26)`. Collection seal — label seam, НЕ `0x2ba8b8`.

### Enemy body — без guessed sprite centres

* Collection begin **PRE `0x1ced54`**, a0=B; seal **PRE `0x1cf648`**, r23=B — actual whole battle draw.
* Actual deferred actor draw **PRE `0x1d573c`**, a1=actor. Bridge связывает pointer с конкретным eligible target ID/ordinal staged native list, а не с половиной экрана.
* Actual body renderer **PRE `0x1db800`**, a1=actor+28064, sp=actor_entry_sp−96. Shadow `0x1d59e8` и чужие attachments этим путём не принимаются.
* **PRE `0x128728`** — tail original multipart sprite renderer, после native VU projection/culling и записи GS packet. r20=actor+28080, r12=packet, r16=packet writer. Sprite SP=actor_entry_sp−496; saved-ra at SP+296=`0x127ab0`, +352=`0x1db93c`, +384=`0x1d582c`.
* Cull достигает того же tail БЕЗ emitted packet: обязательно проверяются advanced writer==packet+176 (четыре vertices) либо +112 (native GS two-vertex sprite), nonzero emitted alpha и byte-equal copied projected X/Y из SP+128+16*i в packet+64+32*i. Four-vertex path использует actual strip; two-vertex GS sprite — его actual rect, не inferred actor size.
* Multipart части сохраняются отдельно. Разные targets, перекрывающиеся под click, считаются ambiguous и refused. Частично/offscreen/degenerate часть не создаёт hit area. Overflow отменяет collection, не обрезает её до якобы полного успешного снимка.

## Lifecycle, ACK и input

Coordinator использует один существующий transport и bounded submitted mailbox / три immutable ACKed battle snapshots. `collection_token=EEframe+1`; `Environment.now` — текущий EE clock. Возраст≤2 принимается, age3 refused. `PointerCommand.frame` — event clock, `presented_frame` — точный image ID. Click T после ACK T+1 потребляет T; unknown/retired ID никогда не заменяется latest. Только checked actual successful surface presentation создаёт ACK. Skipped image нельзя ACK как показанный. Current viewport/focus/modal проверяются заново в consumer.

`same_identity_surface` меняет publisher epoch при owner/mapping/flags/viewport drift, но не из-за обычной pulse geometry; `same_surface` сравнивает полную down/up geometry. No draw/ACK → no surface. Handoff сначала revoke старый publisher/queue. Native pressed/held words имеют приоритет ДО setter; global `[0xadea30]` не изменяется.

* Command entry PRE1d04c8 даёт setup token; ready PRE1d0698 проверяет stage4 caller/stack/actor и выдаёт monotonic nonzero generation. Command return PRE1d07f0 снимает pending на каждом evaluation, включая −1; не-−1 retires stage.
* Target entry PRE1d12e4 отзывает старую поверхность и даёт token только stage6 setup: r16=B/r17=6/ra1cf830, `[entry_sp+40]=0x1d12d8`. Target ready PRE1d149c: r18=B, sp=entry_sp−48, `[sp+40]=1cf830`, `[sp+88]=1d12d8`; independently resolves unique active current actor. Новая generation, не воскресший command owner.
* Target return PRE1d15c8 снимает pending всегда; result−1 сохраняет generation, result0/1 retires target owner. Cancel остаётся original path. Не resurrect command из target return.
* **Actor reset PRE1d5104**, a0=actor slot, отзывает live battle binding даже при повторном использовании того же адреса/ID. Новый real setup нужен для нового допуска. Owner/current-turn drift, reset/load/focus/modal/viewport/overflow/failure тоже убирают intent и ACK surface.

## Parent-owned checked target setter

Подключить `Hooks.target_focus` к `kernel::set_battle_target_pointer_focus`; null — fail-closed. Allowlist: continuation **0x1e2704**, target **0x1e268c**, unit_0038 **entry319**, a0=T, a1=actual targetID. Reserve **256**, не общий/global budget. Original leaf не имеет nested calls/stack frame, обходит максимум8+8 entries; reserve покрывает обычные generated safepoints.

Повторить kernel guard существующего battle command setter: actual g_cpu/EE thread/current running slot, wait/wait_id, no active guest/handler/recipe/text call, no pending reschedule/alarm/interrupt, original COP0 mode, no halt/unwind, actual remaining budget≥256. Проверить B/T, current-turn actor/Attack0/kind0, оба native lists/current ordinals и ID membership, gp0xa7ea70, stack bounds/непересечение B. На PRE1e2704 a0=T, r20=B, ra1d14f8; `[sp+40]=1cf874`, `[sp+88]=1d12d8`. Authenticate весь original leaf 0x1e268c..0x1e2704, не один opcode.

Вызвать original AOT под существующим `g_battle_call` guard. Сохранить full Cpu (включая PC/SP/RA, upper lanes/FCR/VU), slot/wait identity и budget; после настоящего return восстановить Cpu кроме charged budget. Проверить unchanged owner/list bytes, оба выбранных ID, slot/wait/COP0/SP, no unwind/halt, положительное bounded списание. **Никакого refill, scheduler pumping, interrupt mask, forged return или RAM rollback.** Partial/yield/trap остаётся fatal/unwind по существующему kernel pattern; coordinator revoke в catch, без следующего pending pulse.

## Instrumentation / source binding

Production target-kernel proof: `tests/test_battle_desktop_pointer.py` теперь использует настоящий adapter вместо target stub. Original `unit_0038 entry319` исполняется через controlled dispatcher: counts1/2/8, прямые/обратные lists, оба ordinals, полное Cpu restore; наблюдалось22…120 списанных budget units при reserve256.45 mutation-free preflight controls и18 fatal partial/yield/trap controls прошли. Full leaf120bytes FNV64=`c57c554724c91081`; source: предоставленный ELF. Focused test PASS,10.01s. Evidence: `logs/agent-runs/at-target-kernel-8ab5389c30ef4e0ea89984ba119686f7/kept/out/proof.txt`. Это production preflight/original-leaf proof, не реальный игровой click/animation/HP.

Fresh transform запускается после pointer/dialogue/recipe до downstream UI transforms:

```text
scripts/agent-python projects/ArTonelicoNative/tools/instrument_battle_pointer_units.py \
  --input <fresh-upstream-AOT> --output <fresh-private-AOT> \
  --elf builds/ArTonelicoNative/private/retail-files/SLPS_256.04
```

Pinned complete units теперь 0007/000A/000B/0033/0034/0035/0036/0038/006E; actual hooks — непосредственно в native labels, не dispatcher-only. Unit0007 shared selector composition сохраняет exact inverse/raw/V14/desktop/recipe authentication; arbitrary SHA, drift и reinstrumentation refused. Target scoped read меняет только первый confirm operand внутри1e2704, не native cancel/navigation reads. Receipt перечисляет новые seams/required target setter. Parent обновляет source inventories/build bindings; private generated inputs/frozen releases не редактировать.

## Focused evidence

На замороженном source: **4/4 PASS** указанным ниже focused запуском (19.50s); Linux Clang C++20, warnings-as-errors. Existing private runtime mirrors обновлены только для `at1_battle_pointer.hpp/.cpp` и `at1_desktop_pointer.hpp/.cpp` по уже существующим `runtime/include`/`runtime/src`. Kernel/main/build/generated AOT child не менял; parent должен обновить callback и fresh transformed generation.

```text
/home/xipong/agent-work-main/scripts/agent-storage run --task at-battle-slice -- \
  /home/xipong/agent-work-main/scripts/agent-python -m pytest -q \
  tests/test_native_battle_pointer.py tests/test_native_battle_target_pointer.py \
  tests/test_battle_desktop_pointer.py
```

Original-consumer target test исполняет native list builder/sorting/eligibility/actor resolvers, actual transformed actor/body renderer, VU projection и actual emitted four-vertex GS packet, original target setter, exact confirm operand, target evaluator/query/commit; затем original normal-Attack dispatch/consumer пишет native command receipt **actor77 + clicked enemy202 (не ранее выбранный201) + weapon resource99/mode0**. Переходы в незадействованные branches, omitted fallthroughs и неожиданные dependencies trap. Receipt boundary явно останавливает дальнейшую animation/HP/GPU, а не выдаёт их за выполненные.

Coordinator regression использует production coordinator/transport/command kernel, submitted/present ACK и original target setter/evaluator. Проверены exact image T после disjoint T+1, stale age3, native keyboard target priority и slot reuse. **Target kernel callback здесь controlled original-leaf fixture, НЕ production target-kernel preflight evidence.** Для самого body producer отдельный witness выше исполняет original renderer; coordinator fixture подаёт post-projection producer seam bytes. Старые Attack/kernel/budget/ABI/fatal cases сохранены, общий budget не менялся.

Без GPU/реального окна: sound/GS-state submission, command matrix endpoints старого Attack witness, weapon descriptor values, часть pre-execution helpers и downstream animation/HP — explicit fixture boundaries. Four-vertex enemy body проверен полным original producer; two-vertex admission реализован, отдельный full-producer witness не выполнен. Реальный target kernel adapter, Windows build, rendered pixels/OS mouse и normal attack завершение в игре — parent acceptance, не заявленный child PASS.
