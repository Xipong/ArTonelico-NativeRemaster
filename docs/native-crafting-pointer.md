# Главное меню → native crafting entry: доказанный scope и recipe blocker

## Результат

`native/at1_crafting_pointer.hpp/.cpp` реализует координатный **выбор настоящей строки main-menu**, в том числе `グラスメルク` (action ID **14**), а не «LMB = confirm текущего рецепта». Поддержаны только реальные builder modes **0, 1, 2**, settled single-column template `0x417c30`. В режиме 0 crafting entry отсутствует по исходному builder; в 1/2 его наличие обусловлено исходным byte `0xd06070`.

**Выбор рецептов НЕ включён. `Consumer::recipe` всегда отвергается без RAM-записи.** Ни scrolling, ни ingredient eligibility рецептов не подменяются EVD layout. Ни recipe ID, ни result, ни inventory, ни VM outcome модуль не меняет. Runtime/SDL/Windows/CMake/instrumenter и существующие pointer modules не редактировались; интеграция/реальная игра остаются у parent owner.

Exact retail ELF: SHA256 `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`, `private/retail-files/SLPS_256.04`. Private root: `/home/xipong/agent-work-main/builds/ArTonelicoNative/private`. Все source references ниже — фактические существующие `generated/retail-2f0a3fe2-text-ascii/unit_006F.cpp`, `unit_0007.cpp`, `unit_0010.cpp`, `unit_0084.cpp`, `unit_0085.cpp`, `unit_0086.cpp`. VA→file offset для проверенных file-backed данных: `VA-0xff000`. Proprietary source/assets в проект не скопированы.

## 1. Замкнутый main-menu consumer

Обозначение **N** — stack owner `0x2bf4ec`, **не EVD descriptor**.

| Доказанный факт | Native source |
|---|---|
| Lifetime | `0x2bf4ec` выделяет 44848 bytes guest stack; N=current sp, сохраняет N в r18. Для аргументов 0/1/2 вызывает `0x2bf064(N,mode)`, возврат `0x2bf544`. Для action IDs≥4 — dispatcher, не новый список. |
| Список | `0x2bf048` добавляет ID в `N+1080+2*count`, count=`N+1116`. Mode0: `4,[5],6,8,9,7,10,11`; mode1: `17,[14],[15],16,12,13`; mode2: `[14],[15],16,12,13`. Скобки — условные исходные additions. |
| Crafting admission | `0x2bf13c…154` добавляет 14 только при `s8[0xd06070]!=0`. Bridge повторно сверяет этот byte с представленным списком и не добавляет недостающий action. Условия optional5/15 повторно не исполняются: принимается уже построенный native список с точным порядком и настоящим selector bitmap. |
| Item provenance | `0x2bf19c → 0x2bebb8(N,0x417c30,count,1,N+1120,0)`. Records stride8: `{s16 sprite=3,s16 command=3,u32 title}`. `0x2bf1d0…218` читает title из `0x890b40+ID*8-32`. Все 14 исходных pointer values сверяются с exact retail. ID14→`0xa29410` (`グラスメルク`). |
| Focus | Native draw `0x2bed34` и selector `0x11e830` используют настоящую y-cell **s16[N+1058]** при x=0. Это единственная разрешённая RAM-запись bridge. |
| Meaningful selection | Только original return=1: `0x2bf5b0…5dc` читает **actionID=s16[N+1080+2*s16[N+1058]]**, играет исходный sound и вызывает original `0x2bf4ec(actionID)`. Host ordinal не заменяет actionID. |
| Native guard/cancel | Bitmap `N+28+ordinal`: bit0 selectable, bit1 confirmable. `N+1064 &0x100` enabled, `&0x200` confirm route, `&0x400` cancel. Original `0x11e830` возвращает 1/2/3 соответственно accepted/cancel/disabled-confirm. Bridge не присваивает ни один return. |
| Native cleanup | Cancel return2 идёт через `0x2bf608→0x2bf6ac`: original `0x108588`, `0x12a6a0`, `0x12b0ac`, восстановление saved registers/44848-byte stack. Pointer cancel лишь снимает mouse arm; native cancel/cleanup остаются исходными. |

### Geometry: post-draw bbox, не screenshot

Общий main-menu draw `0x2bf680` вызывает `0x2bec78`, return **`0x2bf688`**. Внутри `0x2bec78 → 0x11e040` получены signed16 inclusive bounds в draw stack+0/2/4/6. Capture выполняется **PRE `L_002BEE10`**, когда r16=N, r29=N−96 и `[r29+88]==0x2bf688`.

Bridge принимает только реально снятый bbox `{0,0,190,25}` inclusive и повторно проверяет mutable guest template: три настоящих frame sprites `0x412270/0x4122c0/0x412220`, type25, widths190, heights25/25/23; text sprite `0x411100`, offset10,2, type15, terminator. Это тот же доказанный type25 bbox consumer, но **другой** main-menu template и отдельный admission.

Builder `0x2bf218…228` задаёт `(x,y)=(34,50)`. Original `0x2bedc0…df4`: `rowY=cvt_w_s((N.y+ordinal*pitch)*f32[N+1076])`, `pitch=bottom-top+1=26`, x=N.x. Допущена только opacity128 и exact f32=1.0, rows=count/cols1, x-cell0, count≤8. Итоговый half-open rect: **[34,225) × [50+26*i,76+26*i)**; это native frame bounding rectangle, не alpha-mask. Вся разрешённая форма целиком внутри 640×448. Нет guessed clipping/scroll fallback; opening/closing/reused template отвергаются.

## 2. API и обязательные hook/lifetime условия

```cpp
#include "at1_crafting_pointer.hpp"
namespace cp = ps2::at1_crafting_pointer;
cp::Bridge bridge(actual_computed_boot_elf_sha256);
cp::Binding live{N, generation, original_mode, cp::Consumer::main_menu, true};
cp::Snapshot drawn;
// PRE L_002BEE10: preserve original r16/r29 BEFORE register restore.
bridge.capture(ram, live, {0x2bee10,r16,r29,presented_frame}, viewport, drawn);
// Publish immutable COPY only when corresponding native frame was presented.
// PRE L_0011E830, from actual main-menu 0x2bec40 call:
auto action = bridge.handle(event, presented_snapshot, live, ram,
                            {0x11e830,a0,r29,r31});
// Execute ORIGINAL selector; action is NOT its return value.
```

Input admission также проверяет **sp=N−16**, **ra=0x2bec6c**, **[sp]=0x2bf5b0**, a0=N+28. Чужой shared selector/crafting callback не может пройти лишь по совпавшему template. Original AOT содержит direct calls/intra-unit branches, поэтому dispatcher-only instrumentation недостаточна: hook ставить в реальный `L_0011E830` и `L_002BEE10`, а не только в global dispatch.

* `generation` и `active` — обязательный внешний live owner contract. Сам N — переиспользуемый guest stack, не lifetime. Создать generation после настоящего setup return `0x2bf544`; не создавать на каждом repeated draw/input. При original accepted return1 снять active **до** recursive submenu `0x2bf5d4`; при закрытии/cancel/reset/state-load/unwind/remove-owner также снять active, снять arm и убрать publication/queue. После возвращения из nested modal, если исходный loop действительно продолжен, дать **новую** generation перед повторной публикацией. Не bump на каждом `0x2bf610`: туда приходит и обычная frame-итерация; родитель должен помнить конкретный suspended→resumed transition.
* `capture=false` обнуляет out. Отсутствие draw/presentation, focus loss, ownership handoff — убрать snapshot/transport commands, вызвать `cancel()`. Адрес, frame counter или неизменные bytes сами по себе не позволяют объявить owner живым. Никакой гость RAM из SDL callback: capture/handle работают только на EE thread.
* `Viewport` — exact displayed content rectangle в тех же host units, что event. Native domain **640×448**; letterbox miss. На resize/DPI/crop/transform менять revision. `frame` event должен совпадать с соответствующим актуальным представленным snapshot. Bridge не получает текущий host frame сам и не определяет freshness очереди за host owner.
* Motion/down ставят только `N+1058`; up подтверждает исключительно ту же armed строку, generation, viewport и **полный source/geometry/eligibility список**, даже если down/up пришли в разных presented frames. Filter/remapping/guard changes между down/up не могут подтвердить другой action той же ordinal. Miss/stale/disabled/mismatch — без RAM-записи, arm сбрасывается; duplicate up не даёт второй confirm.
* `pressed_mask=0x2000` — одно scoped native input read **этого** selector evaluation. Не OR-ить в глобальный pad на кадр, не возвращать 1 за native функцию, не запускать dispatcher/craft из bridge. Parent обязан исключить competing controller navigation/confirm в этом же evaluation и сохранить unwind/yield semantics input hook. Native RMB/cancel injection здесь не реализован.
* Host logical `activate` можно обработать как down+up после нормального capture/live admission; это не глобальный LMB. Этот модуль не создаёт второй transport queue/SDL publisher. Для фактического `desktop_pointer.hpp` normalized coordinates масштабировать divisor **65536**, UI640×448. Runtime/host adapter остаётся у parent.
* SHA supplied constructor должен быть **реально вычислен boot owner по загруженному ELF**, не взят из config. Constructor лишь сравнивает digest; RAM item/template/table/guard checks выполняются заново capture и handle.

## 3. Настоящий crafting entry и сохранённый outcome

Original action14 switch: `0xa294cc[14-4]==0x2bf40c`, original jal word `0x0c0c5d2d` → **`0x3174b4`** → **`0x31741c`**.

`0x31741c` выделяет aligned16 owner **R**, size `0x2f630`, регистрирует kind12 через `0x13cb48` с callbacks **`0x312904,0x312b90,0x312c28,0x312c48`**, вызывает **`0x3172bc(R)`**, затем original free `0x1003c0(R)`. `0x3172bc` выполняет исходные stages и возвращает s16 по **R+0x28000+29984**. Wrapper `0x3174b4`:

* result!=-1 → `0x148e20`, затем **original `0x196030(result)`**, return1;
* result==-1 → `0x148e20`, `0x149100`, return0.

Ни в entry bridge, ни в тесте нет fake «craft completed». Private wrapper witness управляет return UI-loop как **явной тестовой внешней границей**, проверяет настоящий wrapper/free/order и spies на original consumer endpoint. Он **не исполняет actual `0x196030` и не доказывает создание предмета**.

## 4. Recipe trace: что восстановлено и почему write запрещён

Здесь **R** — именно allocation из `0x31741c`, **L=R+2400**, **G=L+16**. Следующие поля выведены из реальных consumers, не перенесены из EVD:

| Частично восстановленный contract | Source |
|---|---|
| Current filtered ordinal | `s16[R+3504] == s16[G+1088]`. `0x3132e8…3328` берёт его, читает **s16[R+22816+2*ordinal] == s16[L+20416+2*ordinal]**, сохраняет выбранный item ID в **R+0x28000+28810**. Это не `N+1058`! |
| Scroll / render copy | Common list `0x142294` читает **s16[G+1092]**, копирует в **u32[G+2144]**, current-visible highlight вычисляет `G+1088 − G+2144`. `0x142338` рисует visible row i как full/filtered ordinal **i+G+2144**, проверяя `< G+24`. `0x142f00` setter меняет current, вызывает native `0x11f31c`, обновляет scroll cache/highlights. Простая запись одного current halfword недостаточна. |
| Real source list | `0x312ec8/0x313100` выбирают filters и вызывают **`0x31bf00(L,flags,filter,mode)`**; он вызывает **`0x31b8e8`**, передаёт source-generated customization storage L+2304 в `0x142ca8(G,...)`; итоговый count **s16[L+21550]**. Таблица actual IDs L+20416 отделена от per-row eligibility L+21552. Filter table dispatch, optional sentinel566 и predicates `0x31b238/0x31b298/0x31b4e0` не равны исходным recipe IDs по ordinal. |
| Native eligibility, не только «видно» | `0x31bf44` передаёт L+21552+2*i в **`0x142ee4(G,i,value)`**; тот ставит selector cell **1 при value=0**, **3 при value!=0**. Bit1 запрещает confirm независимо от bit0. Predicate `0x31b238` вызывает `0x18a94c` до добавления; `0x31b298` содержит свои flags/filter branches. |
| Ingredient-specific stages | **`0x31357c`** читает selected ID (R+0x28000+28810), вызывает **`0x18895c`**, разбирает до четырёх ingredient IDs descriptor+2+2*i, вычисляет native mode/status и availability (в т.ч. `0x31aca0`). **`0x313b00`** ветвится по **R+0x28000+29974**, проходит original stage transitions/cleanup, а не просто confirm selected item. |
| Другой render consumer | Callback **`0x312c48`** рисует **L через `0x31adf4→0x142730→0x142338`**. Там template/customization/visible-row offsets и animation state другого scrolling widget. Shared `0x2bec78` в том же callback рисует иные дочерние controls, а не доказывает bbox списка L. |

**Точный оставшийся blocker:** ещё не замкнут **пост-render bbox каждой видимой строки `0x142338` после текущих template/customization/animation/scroll offsets → тот же G/native selector evaluation `0x142294` → ingredient/status guards и original accepted recipe stage**. Не доказаны весь filter/sentinel набор, допустимые active stage/owner states и сохранение scroll/cache при координатном setter. Поэтому даже известные current/mapping fields **не дают права на recipe write**. Для продолжения исследовать actual `0x142338` geometry endpoints, `0x31b8e8` filter consumers и `0x31357c/0x313b00`; не использовать готовый main-menu bbox или EVD helper. Полный 5-часовой game run/late save для source trace не требуется; реальные probes/acceptance принадлежат parent.

## 5. Проверка

```text
/home/xipong/agent-work-main/scripts/agent-storage run --task at-craft-pointer -- \
  /home/xipong/agent-work-main/scripts/agent-python tests/test_native_crafting_pointer.py
```

**Выполнено: 2/2 PASS, Linux C++20 Clang, -Wall -Wextra -Werror.**

* Public contract: coordinate выбирает ID14 вместо прежнего ID17; hover/focus не confirm; down/up, cross-frame, duplicate/repeated input, cancel; viewport/letterbox/NaN и half-open boundaries; disabled/selectable-only; generation/active/mode/selector/caller/stack/RAM bounds; guard/template/source/mapping changes; recipe/unknown consumer отказ; mode0/1/2 и optional craft/install combinations, в том числе ID14 в row0 после изменения списка. Для отказов проверяется RAM equality.
* Exact-private witness: полный ELF SHA256, original instruction words, title pointers/CP932 и template dimensions; компилируются **фактические AOT slices** `0x11e830` confirm/disabled/cancel, `0x2bf5b0` mapping/recursive dispatch endpoint и `0x2bf6ac` cleanup/unwind, `0x2bedc0` row-origin arithmetic, action14 entry и `0x31741c/0x3174b4` allocation/register/free/result wrapper. Реальный selector принимает координатно выбранную row1, original main consumer передаёт **ID14**, не прежний17; native disabled возвращает3; original cancel2 проходит cleanup и восстанавливает stack; controlled UI returns -1/37 проходят раздельные native cleanup/result branches.

Неисполняемые AOT edges — explicit traps; renderer/sound/allocator/UI-loop/result consumer — явно названные test boundaries. Private slices/binaries создаются только в owned temporary output и удаляются storage wrapper. Отсутствие private retail/AOT даёт **явный SKIP**, не game PASS. Тест не доказывает GS pixels, SDL mapping, Windows build, recipe crafting или реальную игровую доступность поздних stages. Эти acceptance checks и source exporter не выполнялись/не редактировались.
