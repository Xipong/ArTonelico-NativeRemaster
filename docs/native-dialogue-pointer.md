# Dialogue pointer: обычный named/tail balloon и native lifetime

## Доставлено и граница поддержки

`native/at1_dialogue_pointer.hpp/.cpp` и `tools/instrument_dialogue_pointer_units.py` дают прямые source-bound AOT hooks. LMB внутри **фактически нарисованного основного nine-patch body** добавляет `0x2000` только к результату native input-read **`0x13ebcc`**. Global pressed word, RAM, VM result и original native branches не переписываются. RMB и координаты снаружи — no-op.

Допущен обычный settled **style 0**, descriptor `0x58efe0`, template `0x4177b0`, одна живая текущая slot. Обычные имя и хвост **теперь не запрещают** основной body: их native records проверяются, но выступающие части не расширяют hit rectangle. Это покрывает обычную форму named/tail, видимую на сохранённом кадре с `ライナー / 親父ー!!`; screenshot служит распознаванию формы, **не источником bbox или RAM-значений**. Оригинальный no-name/no-tail путь сохранён.

По-прежнему отказываются другие styles/descriptors, несколько живых slots (не доказано перекрытие/input ownership), анимация/closing, отрицательный name ID, tail вне original switch 0…7, чужие/несогласованные optional records, дополнительный непустой text-label, изменённый scale и off-screen/clipped body. Нет text-rectangle/viewport/global-confirm fallback. Arbitrary custom frame variants не объявлены поддержанными.

Runtime/host/CMake/main/system/build_windows/choice/crafting/widescreen файлы не изменены. Новый lifetime ledger находится только в существующем dialogue module; mailbox и общий modal arbiter остаются владельцу runtime.

## Source binding и основной body

Exact ELF SHA-256:
`2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`.
Private witness: `/home/xipong/agent-work-main/builds/ArTonelicoNative/private/retail-files/SLPS_256.04`, `generated/retail-2f0a3fe2-text-ascii`. Новый import/декомпиляция не нужны; использованы существующие EE-aware AOT units и original instruction words. Приватные slices не сохраняются в project source.

| Boundary | Source evidence и реализованный контракт |
|---|---|
| Input owner | `B=0xc3fb98`, 5 slots stride=480; signed16 `B+2400` выбирает именно текущую slot в `0x13eb98…13ebc4`. Требуются input-enable `B+2410==1`, `B+2402==0`, `B+2415==0`, живая slot, `slot+19==0`, `slot+28==100`. Другие четыре slots должны иметь activity `-1`. |
| Main primitive | Record 0 template `0x4177b0`: data `0x410dd0`, type 14, origin offsets 0/0, enabled. Он не заменяется name/tail records 1…7. |
| Named layout | `0x13fea0…13ff78`: при name !=0 **перед final seam** origin y уменьшается на 24, height увеличивается на 24 и при необходимости доводится до 78. Name-frame record 1 включается и получает width `final_w-7`; record 2 получает index `name_id-1` при settled state. Поэтому прежнее требование `final_y=slot+52+3` было неверным: slot coordinates записаны раньше name adjustment. |
| Tail setup | `0x13f7bc…13f9dc`: сначала выключает records 3…7, затем original table `0x98a2b0` включает для tail 2/3/4/5/6 соответственно record 7/5/6/3/4; 0/1/7 не включают хвост. Типы/указатели и итоговый enable pattern проверяются. Хвост изменяет свои records, не размеры record 0. |
| Final capture | PRE **`0x1401e0`**: `r17=slot+16`, `r15=descriptor`, `r6/r7` — уже конечный origin с offsets/anchor/name/shake; `sp+16/+20` — конечные w/h. Не восстанавливать их из text origin или pre-name slot coordinates. |
| Draw completion | Original call `0x1401e4 → 0x119060`; capture становится publishable только после original return в **`0x1401ec`**. Guest stack pointer в snapshot не остаётся. |
| Nine-patch endpoints | Actual type-14 producer `0x11700c…117154` и corner placement `0x120e4c…120ef4` рисуют девять tiles 24×24 по `0x410dd0`. Их основной half-open bbox — **`[x,x+w) × [y,y+h)`**. Background `0x410e84`, native offsets −7/−7, лежит внутри: `(x+7,y+7,w−14,h−14)`. Геометрические поля source sprites проверяются. |
| Excluded decoration | Name/tail records не объединяются с body bbox. Это не alpha-mask hit test. Попадание в выступающий хвост вне body не подтверждает текст; header внутри того же main frame является частью body. Отдельный name text-label record 8 по-прежнему должен быть disabled либо пустым с правильным native kind. |
| Consumer | Только inline load **`0x13ebcc`** (`8defea30`) из `[0xadea30]`; следующий original ANDI (`31ef6000`, mask `0x6000`), branch/delay/budget/calls остаются исходными. |
| Typing/advance | Native fast-forward `0x132510`, CP932 count `0x1326a0` и readiness `0x13e480` остаются исполнителями. Typing click лишь завершает набор; отдельный следующий click после новой draw/presentation проходит original progress/sound branch. |

Вместо ошибочного pre-name origin equality используется настоящий final draw endpoint. Все первые 64 bytes slot (включая coordinates/effect state), text pointer, w/h и live guards повторно проверяются перед input. GS bias 1728/1824 не является mouse offset. Helper хеширует полный ELF/PT_LOAD и complete affected units; module дополнительно сверяет resident selected instruction/data words. Это не хеширование всей RAM на каждом click.

## Реальные lifetime seams: реализованы, не требуются выдуманные epochs

Setup **`0x13ed88`** выбирает существующий slot по type/key, свободный slot либо старший rank; затем вызывает `0x131a8c(slot+64)`. **`L_0013EFF8`** всегда выполняет activity store выбранного нового сообщения после text init — в том числе при reuse той же slot с тем же указателем строки. Этот hook не расположен в `13f2e8`: text/localization observer там может yield/resume, а birth не должен считаться повторно по одному возобновлению copy seam.

Instrumenter вставляет read-only callbacks непосредственно перед следующими original operations:

| Site | Original word | Slot argument / смысл |
|---|---|---|
| PRE `13e4c0` | `27bdffc0` | pool init/reset, аргумент 0; инвалидировать все native generations |
| PRE `13eff8` | `a6300000` | `r17`, real message birth/reuse перед activity store |
| STORE `13eb64` | `a5fe0000` | `r15`, освобождение завершившего close не-current slot |
| STORE `13ec2c` | `a6340000` | `r17`, освобождение current slot после close |
| STORE `13ee40` | `a5ee0000` | `r15`, массовая очистка slots внутри setup |
| STORE `13f560` | `a1cf0013` | `r14`, совпавшие type/key → `slot+19=2` |
| STORE `13f5b8` | `a1cf0013` | `r14`, совпавший rank → close |
| STORE `13f620` | `a1cf0013` | `r14`, older-rank close |
| STORE `13f668` | `a1ca0013` | `r14`, close всех живых slots |

Callbacks у stores встроены **внутрь фактически исполняемой statement**, включая branch/call/return delay slots. Неудачный поиск в close function ничего не инвалидирует. Original store/branch/registers/budget не меняются.

API `native_lifetime(ram, pc, slot)` проверяет известный site, actual resident word и exact slot alignment. Birth монотонно увеличивает session serial и сохраняет его для выбранной slot; close/free возвращают её generation в 0. Pool reset обнуляет live ledger, **не serial**, поэтому следующий birth не повторяет старую generation. Переполнение serial отказывает. Unsupported PC — no-op; известный повреждённый seam/slot инвалидирует ledger. `native_generation(slot)` возвращает 0 до доказанного birth и после retire. Draw/input **обязательно сверяют Context.generation с этим ledger**: ненулевое число от родителя без native birth не открывает click.

Ни digest текста, ни адрес slot/string, ни draw/frame/timer не создают поколения. При любом birth удаляются старые публикация/очередь/context; close/free текущей slot также немедленно их удаляют. Закрытие другой slot не присваивает ей current input ownership.

## Минимальное подключение родителю

Добавить `.cpp` и include directory реального `runtime-desktop-v2/host`; применить `instrument(input, fresh_output, elf)` после text instrumentation. Helper уже вставляет **все** draw/input/lifetime callbacks, вручную дублировать их в runtime не надо.

```cpp
#include "at1_dialogue_pointer.hpp"
#include "desktop_pointer.hpp"
using namespace ps2::at1_dialogue_pointer;
auto &dialogue = session();

// Cold boot: digest вычислен по реально загруженному ELF.
dialogue.bind_boot(actual_computed_elf_sha256);
dialogue.attach(&desktop_input::pointer_bridge());

// EE owner перед draw и снова до consumer, если ownership изменился:
Context live{active_slot, dialogue.native_generation(active_slot),
             exclusive_modal_epoch, fitted_viewport_revision,
             dialogue_owns_modal_surface};
dialogue.set_context(live);
dialogue.begin_frame(host_frame_id);
// Прямые AOT hooks соберут окончательный draw и native lifetime events.

// EE при submit: скопировать готовый draw в СВОЙ frame mailbox.
// Не хранить pointer completed() через begin_frame/другой native hook.
if (const auto *draw = dialogue.completed())
    submitted_dialogue = *draw; // immutable copy, с его исходным frame ID

// Render owner только отправляет actual ACK в mailbox. Затем EE:
dialogue.publish_presented(ram, acknowledged_old_snapshot, current_ee_frame);
```

`Bridge` и ledger — **EE-thread-owned**. Render owner должен вернуть фактический presentation ack через принадлежащий родителю mailbox; нельзя обращаться к bridge/RAM с render/SDL thread. Overload `publish_presented(ram, submitted, current_ee_frame)` принимает **буквальную неизменённую копию `completed()` именно acknowledged frame**, даже если EE уже собирает следующий кадр; проверяет native lifetime, current context/geometry и freshness ≤2 относительно **текущего EE frame**, а не открытого capture token EE+1. Например, ACK100 при EE102 ещё действителен, даже если собирается103; при EE103 он уже устарел. Не собирать Snapshot вручную и не подменять его newest draw/current frame ID. Duplicate/out-of-order ACK не публикует capture повторно после принятого click. Старый `publish_presented(frame)` остаётся для синхронного текущего capture. Публиковать по одному pre-draw нельзя.

Остаются обязанности родителя: exclusive modal arbitration, согласованная frame-ID шкала, actual presentation/viewport revisions и cold-boot/cancel барьеры. До передачи dialogue → choice/menu/crafting вызвать `deactivate()`, затем другой owner публикует surface. Для обратной передачи сначала деактивировать предыдущего owner. `set_context` обновлять перед draw **и consumer**; callbacks сами очищают context на birth текущего нового сообщения, новый context требует только getter выше. Не выполнять старого publisher после передачи transport.

Transport использует **`SurfaceKind::menu`, can_advance=false, can_cancel=false**: actual `dialogue` kind даёт global confirm по всему viewport и здесь запрещён. Координаты 0…65535 преобразуются точными integer cross-products по **`x/65536*640`, `y/65536*448`**. Letterbox/RMB не дают confirm; freshness ≤2 frames плюс live checks. Resize/DPI/crop/mapping changes должны менять viewport revision. **Widescreen UI-world-X transform требует согласования с его владельцем; сейчас parent должен сохранять wide-off guard.** Capture хранит rectangle **до** common GUI warp, в native 640×448, не в выдуманном 854-domain. Если владелец renderer доказал аффинную компенсацию `x_presented = 320 + .75*(x_native-320)` для ОБОИХ endpoints и glyph/panel geometry, входному hit test нужен явный inverse `x_native = 320 + (x_presented-320)/.75`, y без изменений. Mapping/revision должны принадлежать тому же acknowledged Snapshot/viewport. Это не основание молча включить inverse в текущем модуле: нужны actual source seam и его rounding/fixed-coordinate contract; преобразование только origin без width не эквивалентно endpoint transform. Common GUI renderer/widescreen files принадлежат другому worker и здесь не менялись.

Принятый click возвращает `original_word | 0x2000`, сразу удаляет publication/очередь и выдаёт не больше одного injected edge/frame. Второй queued click не может в том же consumer cycle выполнить fast-forward и advance. Исходные controller bits и native sound сохраняются.

Ключ Snapshot сохраняет состояние сообщения и фактическую позу; только восемь байт `slot+20..27` (target-anchor говорящего) нормализованы в копии. Они меняются от анимации персонажа, даже когда показанная рамка стоит на месте. Исходный путь `13fc70..13fdb4` разрешает target в текущую сглаженную позицию `+48/+52`, а `1401e0` даёт окончательные endpoints. Позиция, скорость, shake, размеры, name/tail, native generation и текст остаются обязательными проверками; движение самой рамки по-прежнему отклоняет старый ACK. Guest RAM не изменяется.

State-load/warm reset/replay не поддерживаются этим ledger автоматически: до guest mutation отменить pointer session; при новом cold boot повторно bind verified ELF. Потеря modal/presentation/viewport сама по себе не является новым сообщением и не увеличивает native generation.

## Проверка

```text
/home/xipong/agent-work-main/scripts/agent-storage run --task at-dialogue-body -- \
  /home/xipong/agent-work-main/scripts/agent-python \
  /home/xipong/agent-work-main/projects/ArTonelicoNative/tests/test_native_dialogue_pointer.py
```

**2/2 PASS**, Linux C++20, actual host header, exact private ELF/AOT:

- Full ELF/PT_LOAD/words и complete-unit pins; только `000F/0010` изменены, остальные bytes сохранены; drift/reapply/wrong ELF/existing output отказываются. Оба полных transformed units проходят `-fsyntax-only`.
- Executable выполняет actual transformed draw/read/birth/close/free/reset slices; original named layout и tail switch 0…7, две name indices, no-name setup, real type-14 producer/corner placement. У named fixture исходная h=54 превращается в final h=78, origin y=200 превращается в final y=179 с descriptor offset. Click rect совпадает с actual nine-patch endpoints; доказанная точка **в tail sprite вне body** отвергается.
- Named и no-name typing click меняет native visible counter 2→8 без progress; отдельный следующий presented click проходит original progress/sound. Global word остаётся 0; duplicate/queued click, outside/half-open edges/RMB не подтверждают.
- Full original slot-selection/text-init путь повторно выбирает тот же slot при том же source pointer; real birth serial растёт. Даже восстановленные идентичные RAM/pointers не возвращают старый queued click. Исполняются все четыре реальных close writer, unmatched close, все три free writer и pool-reset entry; serial не повторяется после pool reset. Fabricated generation без birth отвергается.
- Сохранены source/geometry/scale/short-RAM/stack/PC/address/current/consumer/other-live-slot/input/animation/stale/modal/viewport guards; добавлены named special-style, inconsistent native name records/index и other-live refusals. Actual transport проверяет, что после deactivate всегда работающий birth hook **не очищает чужой новый modal publisher** (отдельный RED→GREEN regression). Older exact submitted snapshot принимается на EE ACK следующего кадра; duplicate ACK, old-generation и moved-body snapshots отказываются.

Это **не Windows/game/GPU acceptance**. Renderer/audio replaced только endpoint captures, native slot-setup slice останавливается после birth store до дальнейшей variant setup/copy; действительная localization yield/reentry и render-thread/EE runtime mailbox не исполнялись (его публичный immutable-copy handoff проверен offline). Сохранённый реальный screenshot не выдаётся за запуск нового кода. Родителю остаётся связать build и coordinator, согласовать widescreen mapping и отдельно проверить реальную игру — без додумывания message generations.
