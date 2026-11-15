# Coordinate pointer → native UI: доказанное покрытие и границы

## Что реализовано

`native/at1_pointer.hpp/.cpp` — независимый C++20 bridge **только для обычных EVD choices `0x18bdd0` с неотрицательной группой**. Координата определяет конкретную native строку; hover/down меняет её native focus, release над той же строкой выдаёт scoped confirm-intent. Это не глобальное `LMB → confirm`, не обход VM и не крафт текущего рецепта.

**Обычные dialogue balloons, главное меню, inventory/crafting, battle, title, источники choices `-1/-2` в этот bridge не допускаются.** Для них ниже оставлены конкретные source-кандидаты. Игрового/Windows/SDL acceptance здесь нет; первый бой и отсутствие позднего crafting save не позволяют честно заявить проверку крафта.

ELF повторно проверен: `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`, `private/retail-files/SLPS_256.04`. Private paths далее относительно `/home/xipong/agent-work-main/builds/ArTonelicoNative/private/`. Использованы существующие `generated/retail-2f0a3fe2-text-ascii/unit_0005.cpp`, `unit_0006.cpp`, `unit_0007.cpp`, `unit_000F.cpp`, `unit_0010.cpp`, `unit_0022.cpp`, `unit_0023.cpp`, `unit_006F.cpp`, `unit_0085.cpp`; новые REA/Ghidra импорты не создавались. Байт-адреса относятся только к этому ELF; его file-backed VA → offset: `VA-0xff000`. Приватный исходный код/ресурсы в проект не скопированы.

## 1. EVD choices: замкнутый native путь

Обозначения: `D=a0` в `0x18bdd0`, `M=D+0x53f0` (21488), `Q=M+28`.

| Факт | Source evidence |
|---|---|
| Источник строк группы | `0x18be3c…18be88`: `D+16+group*40`, указатели до NUL; источник `-1/-2` иной. Строгий bridge допускает 1…9 строк и NUL в десятой позиции, а не исходный потенциальный scan до 20. |
| Menu init | `0x18beb4…18becc → 0x2bebb8`: `M`, template `0x73b2e0`, count, четыре 8-byte customization records/строку, storage `D+0x5828`, начальный ordinal 0. |
| Семантика строки | `0x18bf6c…18bfcc`: item stride 32; первая запись `{h16 spriteIndex=3,h16 command=3,u32 originalString}`; следующие три задают widths frame sprites 0,1,2. `0x18bf90` (`adcf0004`) сохраняет именно исходный pointer. Для обычных групп native mapping `D+0x5aa8+2*i=i`. |
| Жизнь выбора | `D+1110` становится 1 при создании (`0x18c020…18c034`), обнуляется на confirm/cancel (`0x18c044…18c0a8`). Повторный вызов при уже активном выборе **не** новая генерация. |
| Layout | `0x2bebb8`: template=`[M]`, x=`M+4`, y=`M+8`, count=`M+12`, commands/row=`M+16`, storage=`M+24`; selector bitmap `Q[0…1023]`, rows=`Q+1024=M+1052`, cols=`Q+1026=M+1054`, current x=`M+1056`, **current y=`M+1058`**. |
| Focus/confirm bitmap | `0x11efbc…11f230` использует bit 0 как selectable; `0x11e878…11e8b8` отдельно проверяет **bit 1** при confirm. Не равнять «показан» и «можно выполнить». |
| Native confirm | `0x2bec40` при завершённом animation вызывает `0x11e830(Q)`. Внутри `Q+1036 & 0x100` — enabled, `&0x200` — confirm route. Pressed-edge word `[0xadea30] & 0x2000` инициирует confirm; current cell вычисляется из настоящих x/y. Return 1 означает native accepted selection. |
| Настоящий результат | `0x18c03c…18c0a8`: только при original return=1 считывает **`D+0x5aa8 + 2*ldS16(M+1058)`**. Ни host ordinal, ни fabricated success вместо этого пути не нужны. VM branch после `0x194648` остаётся оригинальным. |

Непосредственная запись `M+1058` доказана только для этой single-column closure: draw выделяет ту же строку, confirm читает ту же cell, EVD consumer возвращает её mapping. Это **не** разрешение писать currentRow у любого menu. `0x11f31c` также содержит scrolling normalization для других selector consumers; bridge не присваивает чужой scroll/current/result.

## 2. Hit geometry — реальный native bounding box, не screenshot guess

Native draw `0x2bec78` вызывает `0x11e040(sp,[M])`, получая signed-halfword **inclusive** bounds `{left,top,right,bottom}` в `sp+0/+2/+4/+6`. Это настоящий frame-template bound consumer. `0x11da14` получает первый primitive rect, `0x11ded4` объединяет последующие. Для template type 25 (`table[25]` по `0x970418 → 0x11dc80`) правый предел `x+width`, нижний `y+height` inclusive. Обычный type 0 использует другую формулу с `-1`; универсальную формулу по всем типам из этого выводить нельзя.

Далее `0x2bed34` делает `pitch=bottom-top+1`. В `0x2bedc0…2bedf4`:

```text
rowY = cvt_w_s((M.y + rowIndex*pitch) * float(M+1076))
rowX = M.x
0x119060(render, [M], rowX, rowY)
```

`0x119060` переводит экранные pixels в GS fixed coordinates: `(x+1728)<<4`, `(y+1824)<<4`. **1728/1824 не host offset**: при mouse mapping их прибавлять нельзя. Нативный UI framebuffer — **640×448**, а не 640×480 и не размер HD backbuffer.

Capture hook — **перед первой инструкцией `L_002BEE10`**, после законченного draw всех строк, до восстановления `r16`. Передать `menu=r16`, `stack=r29`, `pc=0x2bee10`, presentation frame ID. Bridge немедленно копирует bbox; guest stack pointer не хранится для последующего ввода.

Admission узкий:

* `D+1110==1`, template=`0x73b2e0`, storage=`D+0x5828`, commands/row=4;
* single column, rows=count, current x=0, valid current y; group внутри native count и <20;
* opacity byte `M+1070==128`, animation **exact f32=1.0** в `M+1076`;
* inclusive native bbox `{0,0,width,25}`, то есть half-open height/pitch=26; dimensions и primitive pointers настоящих трёх frame sprites (`0x412270/0x4122c0/0x412220`), text sprite (`0x411100`), customization records и их исходные строки проверяются;
* каждая строка полностью внутри 640×448. Нет автоматического clipping/scroll/пропуска строк;
* native source pointer и ordinal mapping совпадают с EVD-группой. Любая неподдержанная/изменённая форма → отказ, не guessed fallback.

Полученный hit rect — native frame **bounding box** (включая декоративные/прозрачные части), не pixel-alpha shape. Его width/height не оценены по японским буквам. Stale initial-template bbox, opening/closing animation и изменившийся shared template отвергаются.

## 3. API интеграции владельцу host/runtime

Существующие window/keymap/GPU/runtime/CMake/instrumenter/launcher не менялись.

```cpp
using namespace ps2::at1_pointer;
Bridge pointer(actual_computed_boot_elf_sha256);
// Host transport: use the actual DesktopAdapter shown below.
// Public semantic Bridge itself owns no competing input queue.
// EE at original 0x11e830, a0==snapshot.menu+28:
Action action = pointer.handle(event, presented, live_binding, ram, a0);
// original native selector must still execute; Action::confirm is NOT its return value.
```

**Transport contract:** public semantic `Event` содержит только primary motion/down/up/cancel; right mouse button не преобразовывать в primary. Очередь принадлежит существующему host `PointerBridge` (16 атомарных activate/cancel commands), новая конкурирующая очередь не создана. `Bridge` сам по себе EE-thread-owned, не thread-safe. `Snapshot` публиковать host как immutable copy; не читать/менять guest RAM из SDL callback. При потере focus/окна/presentation — очистить host context/queue, вызвать pointer.cancel и удалить published snapshot.

**Viewport contract:** владелец presentation передаёт exact displayed content rectangle в тех же единицах, что mouse x/y (SDL logical coordinates либо drawable pixels, но не смесь). Mapping `(host-left)/width*640`, `(host-top)/height*448`; letterbox/pillarbox — miss. Increment `Viewport.revision` на resize/DPI/crop/transform. Сам bridge не угадывает aspect, DPI, widescreen crop или content rectangle по размеру окна. Если renderer меняет UI coordinate domain, нужен новый явный mapping/consumer proof, не подстановка 854 вместо 640.

**Lifetime:** родитель наблюдает `0x18bdd0` и создаёт generation только когда native реально начинает новый список (`D+1110==0` перед setup), а не на каждом повторном entry. Связать D/group с тем же parser/event descriptor lifetime. На close/cancel/reload/free/reuse, другой модальный UI, state-load/warm reset и потере кадра инвалидировать binding и presentation. Адрес D сам по себе lifetime не доказывает. Без live Binding с тем же generation `handle` ничего не делает. Bind constructor сравнивает supplied digest с exact hash; **он не хеширует ELF сам** — это обязанность существующего boot owner.

**Action/mutation:** на EE `handle` повторно проверяет live native layout, strings/mapping, active flags, animation, template и geometry против presented snapshot; не читает старый stack. Единственная разрешённая RAM-запись — halfword **`M+1058`**, выбранный координатой item. Mouse-up подтверждает только armed item с тем же object generation и viewport revision; down/up могут относиться к разным представленным frame IDs, но каждый event должен совпасть со своим актуальным snapshot. Outside/stale/disabled/mismatch не подтверждают прежний выбор. `capture=false` очищает out, чтобы старый clickable snapshot не пережил отказ.

**Native confirm handoff:** `pressed_mask=0x2000` означает одно scoped чтение confirm **только текущим `0x11e830(Q)`**. Не OR-ить этот bit в global input на целый кадр; не менять VM/result, не возвращать 1 из native function за неё. Parent может дать targeted virtual input read внутри этого selector call либо иной эквивалентный instruction hook. Если временно сохраняется/меняется global word, это требует отдельного unwind/yield-safe scope и отсутствия других consumers; такой transport здесь **не реализован/не проверен**. Не накладывать одновременно controller navigation/confirm на эту же selector evaluation. После original accepted/cancel return закрыть binding как выше; не выполнять остаток очереди на уже закрытом menu. Дубликат up никогда не выдаёт второй confirm.

### Готовый adapter к фактическому SDL transport

После завершения SDL owner добавлены **`native/at1_pointer_desktop.hpp/.cpp`**. Они прямо включают его настоящий **`host/desktop_pointer.hpp`**, не копию API. Parent include: `#include "at1_pointer_desktop.hpp"`; для `.cpp` добавить include directory `private/runtime-desktop-v2/host` и оба project-native `.cpp` в свою сборку. Host/window/header не редактировались.

```cpp
DesktopAdapter pointer(actual_computed_boot_elf_sha256, desktop_input::pointer_bridge());
// EE frame collection:
pointer.begin_frame();
// PRE L_002BEE10; сохранить текущие r16/r29, пока native stack ещё жив:
pointer.observe_choice_draw(ram, live_evd_binding, {0x2bee10, r16, r29, frame});
// После предъявления соответствующего кадра, при владении этим modal surface:
pointer.publish_presented(frame);
// PRE L_0011E830; a0 — конкретный native selector:
auto action = pointer.drain_selector(host_frame, live_evd_binding, ram, a0);
// Затем original selector, с action.pressed_mask только в scoped native input read.
```

`host_frame`/`frame` должны использовать ту же шкалу, что фактический host input owner. Adapter публикует **только `SurfaceKind::menu`**, с `can_advance=false, can_cancel=false`. Для menu реальный `PointerBridge::click` всё равно помещает LMB `activate` в очередь и возвращает `buttons=0`; глобального confirm не возникает. `.take(frame,surface_generation,command)` даёт normalized coordinates **0…65535**. Adapter использует half-open normalizing divisor **65536**, то есть `x/65536*640`, `y/65536*448`, а не 65535 и не desktop pixels. Fitted viewport/black bars уже обработаны host owner.

Transport `activate` — одна логическая активация, **не** motion/down/up; adapter превращает её в атомарную select+confirm проверку существующего native bridge. **Desktop-hover через этот API пока отсутствует**; public `Bridge` его умеет, но SDL transport не присылает motion. Native RMB/cancel здесь явно выключен, не подменён глобальным Cross. За один drain выдаётся не более одного подтверждения. После native outcome родитель закрывает binding и не переносит остаток click queue в новый UI.

У adapter отдельный монотонный **transport epoch**, не объявляемый native lifetime. При изменении Binding, item mapping/eligibility или geometry epoch меняется, фактический `.publish` очищает старую очередь. Между неизменными кадрами действуют штатные host freshness ≤2 frames плюс повторная проверка live RAM. Нет draw/не тот presented frame/просроченный native lifetime → deactivate+clear. Перед переключением modal ownership на другой publisher родитель вызывает `deactivate()`; только затем тот публикует свою Surface. Нельзя одновременно позволить двум owners очищать/публиковать один transport.

**Важно для dialogue owner:** текущий `SurfaceKind::dialogue` в host header нажимает кнопки для **всего fitted viewport**. Проверка active dialogue context этого не исправляет. Не публиковать этот режим как доказанный panel hit-test. Нужен либо отдельный реальный panel rectangle в Surface, либо `menu + take` и native panel hit test после замыкания geometry ниже. Этот adapter `dialogue` вообще не публикует.

## 4. Dialogue: что уже доказано, что блокирует включение

Родные пять slots: `B=0xc3fb98`, stride 480, `T=slot+0x40`; text hooks/metrics описаны отдельно. `0x13e954` рисует существующие slots (slot signed halfword !=-1) по rank `slot+478` от 4 к 0, вызывая `0x13e7bc`. Поэтому «любой живой T» не равен «активный принимающий confirm dialogue».

Конкретный input consumer — `0x13eaa8`/ветка **`0x13eb98…13ec3c`**:

* текущий slot index — signed16 **`B+2400`**; выбор слота `B+index*480`;
* byte **`B+2410`** разрешает соответствующую input-ветку;
* pressed edges `[0xadea30] & 0x6000` ведут в native fast-forward/completion (`0x132510(T)`), затем проверку `0x13e480`; это не всегда «закрыть окно»;
* `slot+19!=0` пропускает текст в `0x13e864`; кадровая активность, выбранный slot и input enable нужны одновременно.

Геометрия balloon вычисляется `0x13f9e4 → 0x1401e0`, а не только из T text extent: anchor modes, margins от `0x140250`, screen-relative cases, динамический offset/shake (`slot+16`-based record), специальные frame variants, minimum height/name area, shared frame templates. **`0x13e864`** возвращает final text-origin в `sp+32/+36`, но это не полный прямоугольник окна. Внутри frame drawer перед **`L_001401E0`** доступны итоговый frame origin `r6/r7`, выбранный descriptor/table entry через `r15`, размер в `sp+16/+20`; исходный slot-related record — `r17=slot+16` (проверять принадлежность пяти slots).

Для независимого dialogue bridge ещё нужно замкнуть каждый допустимый frame variant на реально нарисованный bbox/offset и подтвердить active-slot ownership между draw и `0x13eb98`. Передавать text rectangle за balloon либо нажимать confirm по любому из пяти видимых slots нельзя. Здесь dialogue click не включён и никакой LMB fallback не скрыт за этим названием.

## 5. Главное меню и crafting: точные кандидаты, не поддержка

Main-menu builder **`0x2bf064`** создаёт native список доступных action IDs в `N+1080`, count в `N+1116` (`N` — отдельный menu owner, не EVD `M`). `0x2bf19c` вызывает тот же `0x2bebb8` с template **`0x417c30`**, commands/row=1, item storage `N+1120`. Item title выбирается по native ID через **`0x890b40 + actionID*8 - 32`** (`0x2bf1d0…2bf218`); позиция `(34,50)` задаётся `0x2bf218…2bf228`.

Теперь найдена и конкретная action-цепь: loop **`0x2bf4ec`** владеет `N` на своём guest stack; после native selector return=1 **`0x2bf5b0…2bf5dc`** берёт `actionID=ldS16(N+1080+2*ldS16(N+1058))` и рекурсивно вызывает `0x2bf4ec(actionID)`. Для IDs≥4 этот wrapper вызывает dispatcher **`0x2bf2e8`**, switch через таблицу **`0xa294cc`**, индекс `actionID-4`. Это доказывает meaningful main-menu selection mapping, но не полный modal lifetime/geometry admission для нового bridge. EVD bridge проверяет другой template и случайно здесь не активируется.

**Source-bound crafting-entry кандидат:** label record для **actionID=14** по `0x890b90` указывает на CP932 `グラスメルク` по **`0xa29410`**. Добавление ID 14 в main-menu list в `0x2bf13c…2bf154` условно по byte **`0xd06070`**. Switch `0xa294cc[14-4]` равен **`0x2bf40c`**, original word `0x0c0c5d2d` вызывает **`0x3174b4`**. Тот вызывает **`0x31741c`**: allocation `0x100388`, registration `0x13cb48` с kind=12 и четырьмя callback addresses (вычисляемыми в `0x317450…317480`), затем UI loop **`0x3172bc`**, free `0x1003c0`. Wrapper `0x3174b4` различает результат `-1` и другой результат; последний передаётся исходному `0x196030`, после preparatory `0x148e20`. Не заменять этот переход фиктивным craft-success. Это точный вход из main menu и места следующего анализа, **не** доказанное поле selectedRecipe.

Crafting-specific recipe closure здесь не восстановлена. Для неё требуются: активный state/owner + builder списка рецептов, видимый→полный ordinal при scroll/filter, row hit bounds после render offsets, enabled/ingredient guards и конкретный current-selection consumer перед original confirm. Shared `0x2bebb8/0x11e830` — только framework-кандидат; нет свидетельства, что именно recipe consumer использует эти layout/fields. **Нажать LMB и craft previously selected recipe — запрещённая подмена запрошенной семантики, не fallback этого модуля.** Следующий runtime probe/поздний save и игра принадлежат родителю.

## 6. Проверка и оставшееся

Команда без окна и пользовательского ввода:

```text
/home/xipong/agent-work-main/scripts/agent-storage run --task at-pointer -- \
  /home/xipong/agent-work-main/scripts/agent-python tests/test_native_pointer.py
```

**Выполнено: 3/3 PASS** на существующем Linux Clang/C++20, включая private native witness и фактический host header; полный game/Windows run не запускался.

Три test methods:

* actual desktop transport: сборка adapter с настоящим `runtime-desktop-v2/host/desktop_pointer.hpp`; publish→click→take выбирает native row=2 без global buttons, outside-menu/RMB/duplicate drain не подтверждают, geometry epoch и native lifetime очищают старую очередь;
* public C++ contract: row geometry, hover/focus, down/up и duplicate-up, cross-frame click, letterbox/NaN, stale frame/viewport/generation, wrong selector, disabled cell, inactive/animated/list/shape/source/address failures, refusal RAM equality и cancel;
* private exact-retail witness: полный ELF SHA и selected original instruction words; компилируются **фактические AOT slices** native confirm, original EVD result mapping и row-origin arithmetic. На fixture был current=0, coordinate выбирает row=2, настоящий selector возвращает 1, настоящий EVD consumer возвращает **2**, native row-origin совпадает с hit rect. Все невыбранные native edges — explicit traps. Renderer заменён только capture endpoint для x/y; ни GS pixels, ни audio, ни полный native loop этим не проверяются.

Private slices/executables создаются только во временном owned output и удаляются wrapper. Если exact ELF/AOT отсутствуют, public test остаётся доступным, private witness — явный SKIP, не game PASS.

После интеграции нужны отдельные реальные проверки: опубликованный viewport/SDL transport; хотя бы два разных EVD options с различными original branches; hover без confirm, open/close/cancel/focus-loss и generation reuse; original Japanese/Hymnos/VM неизменны; отсутствие действий вне активного списка. Dialogue/main menu/crafting acceptance и Windows build этого модуля остаются **не выполнены**.
