# Целесообразность дальнейшего переноса VU0 и VU1

Проверено 11 декабря 2026 года на `main`
[`ac5eaaa8a439a8a3f81eb89a05f2e13b82d59d5c`](https://github.com/Xipong/ArTonelico-NativeRemaster/commit/ac5eaaa8a439a8a3f81eb89a05f2e13b82d59d5c).
Вопрос: позволит ли новая нативная реализация векторных блоков устранить работу
или зависимости других систем? Критерий решения: конкретная исчезающая работа
и её потребитель, а не количество оставшихся упоминаний PS2.

## Решение

| Участок | Что исполняется сейчас | Решение |
|---|---|---|
| VU0, macro mode | EE AOT вызывает встроенные C++/SIMD helpers, сохраняя наблюдаемую арифметику и регистры | Общая повторная реализация блока не обоснована. Для следующего выигрыша нужен перенос конкретного алгоритма и его данных к владельцу подсистемы |
| VU0, micro mode | Скомпилированные C++-программы при наличии зарегистрированного ключа; точный интерпретатор для остальных | Не заменять на предположительные игровые kernels и не удалять fallback. Не установлена исполняемая retail-нагрузка, для которой такая замена снимает межсистемную зависимость |
| VU1 | Графические авторы уже заменены нативной HiP-сценой и Vulkan-шейдерами; прежние runtime-входы отвергают выполнение | Дополнительный перенос не требуется: отдельного исполняемого VU1 уже нет |

Этот PR содержит отчёт и уточнение документации. Runtime, генераторы и формат
состояния не меняются. Решение не утверждает, что оставшиеся вычисления VU0
бесплатны или что все исходные алгоритмы оптимальны. Оно отвергает отдельный
проект «переписать векторный блок» как необходимую предпосылку дальнейшей
оптимизации. Перенос целых эффектов или игровых алгоритмов остаётся возможен.

## VU0: различать инструкции и владельца алгоритма

### Macro mode уже выполняется нативно

[`recomp/codegen.cpp`](../../upstream/runtime/recomp/codegen.cpp) генерирует
прямые вызовы `vu::add4`, `mul4`, `maddbc4` и других helpers.
[`ps2/vu.hpp`](../../upstream/runtime/runtime/include/ps2/vu.hpp) выполняет
четыре компоненты на CPU, корректирует отличия арифметики и обращается к точной
скалярной операции для исключительных значений. Анализ
`vu0_flags_dead` в [`recomp/r5900.hpp`](../../upstream/runtime/recomp/r5900.hpp)
позволяет не вычислять ненаблюдаемые текущие flags; sticky bits сохраняются.

Это уже машинный код host CPU после C++-компиляции, хотя представление данных
ещё может соответствовать исходным регистрам. Здесь нет диспетчеризации VU0
micro-инструкций. В [`cop.cpp`](../../upstream/runtime/runtime/src/cop.cpp)
`vu0_busy` возвращает `false`, `vu0_wait` ничего не ждёт. Отдельной очереди VU0,
которую можно удалить ради параллелизма рендера, на этой границе нет.

Простая подмена helpers обычными операциями `float` не равнозначна переносу
алгоритма. Для существующих потребителей имеют значение порядок операций,
округление, маски компонентов, перекрывающиеся регистры, MAC/status/clip и Q.
Новый алгоритм вправе обходиться без этих представлений, если воспроизводит
результат и побочные эффекты, читаемые его реальными потребителями.

### Micro mode уже имеет компилятор и проверку результата

[`vu_micro.cpp`](../../upstream/runtime/runtime/src/vu_micro.cpp) выбирает
функцию по ключу достижимого кода. [`vurecomp_gen.cpp`](../../upstream/runtime/recomp/vurecomp_gen.cpp)
выпускает C++ и таблицу регистрации. Изменения кода инвалидируют затронутые
страницы; неизвестная цель косвенного вызова в скомпилированной программе
вызывает восстановление состояния перед повтором.
`PS2_VU0_VERIFY=1` сверяет регистры и все 4096 байт памяти с интерпретатором,
сохраняет эталонный результат при расхождении и запрещает ошибочный ключ.
[Запись и компиляция программ](vu0.md) уже доступны.

Аудит исходного ELF и его raw AOT даёт более узкое свидетельство, чем профиль
игры:

| Проверенный статический корпус | Результат |
|---|---|
| Retail `boot.elf` | 9 974 324 байта; SHA-256 `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15` |
| Секция `.text`, адреса `[0x00100000, 0x003df560)` | 0 инструкций VCALLMS; 1 VCALLMSR: `0x0033fd44`, слово `0x4a00d839` |
| Raw C++, до native stages | 5011 вызовов `vu::` helpers и один вызов `vcallms` |
| Происхождение raw | Сверены все 183 файла квитанции, 15 исходных входов translator и хеш использованного translator |

Единственная найденная инструкция вызова VU0 находится в SDK resume helper
`0x33fd38`. Обычный
путь через `0x33fc28` сначала читает VPU_STAT через `0x33fcf8`; текущий
`cfc2(29)` возвращает ноль и этот путь не вызывает resume. Это не доказательство
невозможности любого VU0 micro-вызова: VIF0 MSCAL/MSCALF/MSCNT и иные входы
должны рассматриваться отдельно. Статический счётчик raw включает код до
нативных замен и ничего не говорит о частоте его исполнения.

В использованных локальных материалах нет записанных игровых VU0 microprograms
и профиля вызовов PLAYER. Поэтому здесь нет ни оценки CPU-доли VU0, ни вывода
«интерпретатор никогда не нужен». Добавление второго общего компилятора не
устраняет установленную работу другого владельца, а удаление fallback пока
не имеет доказательства полноты.

## Что может открыть дальнейшие оптимизации

| Кандидат | Существующая граница | Что действительно нужно изменить |
|---|---|---|
| HiP-геометрия, освещение, skinning, камеры и позы | `hip_scene`, `hip_game_pose`, `WorldDraw`, визуальные каналы и GPU shaders уже имеют нативных владельцев | Оптимизировать подготовку, выборку, зависимости и GPU-работу этих владельцев. Дополнительная реализация VU не нужна |
| Семь исходных projected authors, включая `0x156b64` | Нативные Screen draws получают готовые координаты; `projective_strip` уже владеет текстурой, готовым префиксом и продолжением после preemption | Для выборки на время вывода нужны исходная геометрия, подтверждённая привязка камеры и lifetime эффекта. Замена арифметического helper оставит тот же готовый экранный результат |
| Ribbon `0x2f2944` и animated strips | Оригинальный автор сохраняет анимацию, RNG, clipping, callbacks и сортировку; нативная публикация принимает готовые vertices | Переносить целиком состояние эффекта, его время и правила публикации. Это позволит удерживать исходную геометрию и выбирать её движение на время вывода |
| Дополнительный dynamic Blend path | Нативный Clip owner передаёт матрицу через `bind_blend_reference`; оставшийся исходный расчёт использует VU0 registers | Выделить весь используемый алгоритм с наблюдаемыми входами и потребителями. Замена одного inverse/matrix kernel уберёт передачу через регистры, но сама не создаст новую систему зависимостей |
| Удерживаемые изображения, материалы, переходы и работа Vulkan | Ресурсы, публикации, очередь и вывод уже отделены от векторных блоков | Убирать лишние загрузки, выборки, растеризацию и ожидания у существующих владельцев; переписывание VU не является условием |

Основания для строк таблицы:
[`at1_hip_game_pose.hpp`](../../upstream/runtime/runtime/include/at1_hip_game_pose.hpp),
[`at1_projected_source.hpp`](../../upstream/runtime/runtime/include/at1_projected_source.hpp),
[`at1_ribbon_source.hpp`](../../upstream/runtime/runtime/include/at1_ribbon_source.hpp),
[`at1_animated_strip_source.hpp`](../../upstream/runtime/runtime/include/at1_animated_strip_source.hpp),
[`at1_visual_state.hpp`](../../upstream/runtime/runtime/include/at1_visual_state.hpp)
и [контракты графических владельцев](../rendering/native-render-ownership.md).

Оставшиеся эффекты являются содержательным направлением отдельной работы.
Они не дают основания обещать выигрыш от общей «нативизации VU0»: изменение
backend арифметики не добавит отсутствующие семантические входы, не отменит
наблюдаемые callback boundaries и не изменит представление готовых Screen draws.
Если переносить эффект, менять нужно его источник и потребителей вместе.

## VU1: перенос уже выполнен

[`instrument_authored_effect_units.py`](../../tools/instrument_authored_effect_units.py)
удаляет исходных авторов загрузок, запусков, vertex UNPACK и списков матриц
в `RETIRED_VU1_WRITERS`. В том же production stage нативные Micro/Shape owners
заменяют построение транспортных пакетов. Соседний проектор `0x157fc8`
использует EE/VU0 и не является остатком VU1.

[`hip_scene::submission`](../../upstream/runtime/runtime/include/at1_hip_scene.hpp)
передаёт геометрию, материал, преобразования, камеру и анимацию в
`WorldModelBatch`/`WorldDraw`. [`render/source/world.cpp`](../../upstream/runtime/runtime/src/render/source/world.cpp)
публикует их графическому потребителю.
[`world_draw.cpp`](../../upstream/runtime/runtime/src/render/gpu/scene/world_draw.cpp)
и [`world_model.glsl`](../../upstream/runtime/engine/vulkan/shaders/world_model.glsl)
выполняют нативное рисование, skinning, освещение и проекцию.
В этом графическом маршруте нет вызовов исполнения VU.

Проверка старых точек входа подтверждает завершённость именно удаления слоя:

| Граница | Поведение текущего runtime |
|---|---|
| VIF1 MSCAL/MSCALF/MSCNT, MPG, UNPACK, DIRECT/DIRECTHL | Отказ до исполнения или запроса графического payload: [`vif.cpp`](../../upstream/runtime/runtime/src/vif.cpp) |
| Окно памяти VU1 со стороны CPU или DMA | Отказ: [`memory.cpp`](../../upstream/runtime/runtime/src/memory.cpp), [`dmac.cpp`](../../upstream/runtime/runtime/src/dmac.cpp). Code/data arrays есть только у VU0 |
| Чтение регистра VU1 и запуск через COP2 register 31 | Отказ: [`cop.cpp`](../../upstream/runtime/runtime/src/cop.cpp) |
| Сгенерированные программы | `vurecomp_gen` создаёт только `vu0_*` и удаляет устаревшие `vu1_*.cpp` |

Оставшиеся VIF1 control/IRQ, DMA completion и checkpoint state наблюдаемы EE.
Они не исполняют VU1 и не образуют дополнительный graphics backend. Аналогично
12 идентификаторов исходных программ и UV last-writer dependencies в HiP
задают нативные режимы и данные, которые читают следующие draws. Сами по себе
эти идентификаторы не означают исполнение старых инструкций. Их наблюдаемый
смысл описан в [контракте ресурсов модели](../rendering/scene/model-resource-lifetime.md).

## Исполненные проверки

Все результаты ниже получены на указанном базовом коммите, Linux, GCC
`14.2.0-19`. Никакая строка не является замером быстродействия игры.

| Проверка | Результат и граница доказательства |
|---|---|
| `upstream/runtime/tests/vu0_inline.cpp` | PASS: 33 вида инструкций по 160 000 входов, всего 5 280 000; 160 000 последовательностей. В 830 765 flag-setting операциях допустимо исключены flags для 581 022. Две намеренно неверные политики замечены в 120 220 и 52 013 последовательностях |
| `upstream/runtime/scripts/test_vu0_codegen.py` | PASS: полное состояние, wrap, flags, TOP/ITOP, registry, invalidation, rollback, forced interpreter, отрицательный контроль verifier и CLI. 720 прогонов косвенных вызовов завершились в compiled code; 188 неизвестных целей и 204 изменённых подпрограммы корректно прошли interpreter fallback |
| `tests/runtime/vu0_runtime_cpu.cpp` | PASS для `q`, `replacement`, `control`, `branch`, `unpack`: production VIF/VU0, 648 branch cases и 18 000 независимо рассчитанных uploads. Восемь форм VIF1 graphics commands отвергнуты без изменения VU0 |
| `tests/runtime/graphics_sync_cpu.cpp` | PASS с ASan/UBSan: raw graphics rejection, EE controls/IRQ/checkpoint, DMA completion и owned source writes. LeakSanitizer отключён настройкой существующего fixture |
| Retail projected/ribbon/animated-strip comparisons | 14 PASS с ASan/UBSan: 5 projected, 4 ribbon, 5 animated-strip cases. Подлинные извлечённые AOT-функции сравниваются с нативными source transformations: геометрия/STQ, регистры, RNG/callback order, clipping, сортировка, ресурсы и resume |

Micro-программы в дифференциальном gate синтетические. Они проверяют механизм
и его отказные пути, а не полноту всех сценариев кампании. Retail comparisons
исполняют CPU-код с контролируемыми ресурсными callbacks; они не проверяют
итоговые GPU-пиксели. Retail-статистика выше получена из подлинного ELF/raw
translation. Полный PLAYER-маршрут,
динамический профиль VU0, GPU-время RX 6800 XT, FPS и вход в бой здесь не
измерялись. В отчёте нет обещанного ускорения или вывода о доле VU0 в лаге.

### Воспроизведение

Из корня checkout, с C++20-компилятором и Python/pytest из
[руководства проверок](../testing/portable-validation.md):

```sh
CXX=g++ python3 -B upstream/runtime/scripts/test_vu0_codegen.py

g++ -std=c++20 -O2 -ffp-contract=off \
  -Iupstream/runtime/runtime/include -Iupstream/runtime/recomp \
  upstream/runtime/tests/vu0_inline.cpp upstream/runtime/recomp/r5900.cpp \
  -o /tmp/at1-vu0-inline
/tmp/at1-vu0-inline

CXX=g++ python3 -m pytest -q \
  tests/runtime/test_vu_q_branch_index.py \
  tests/runtime/test_vu_code_page_dirty.py \
  tests/runtime/test_vu_branch_history.py \
  tests/runtime/test_vif_linear_unpack.py \
  tests/runtime/test_graphics_sync.py
```

При аудите пять VIF/VU0 cases исполнены одним собранным бинарником с исходниками
и параметрами `vu0_runtime_fixture.py`; graphics sync отдельно собран из тех
же production units с ASan/UBSan. Команда pytest выше воспроизводит те же
сценарии через обычные runners.

Для retail fixtures подготовьте `AT1_ELF`, `AT1_GENERATED`, `AT1_TRANSLATOR`
и `AT1_ENTRIES` через `tests/run_portable.py --aot`:

```sh
CXX=g++ AT1_UI_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 \
  python3 -m pytest -q \
  tests/rendering/geometry/test_projected_source.py \
  tests/rendering/geometry/test_native_ribbon_source.py \
  tests/rendering/geometry/test_native_animated_strip.py
```

Для статического VCALL census используйте только допущенный retail ELF и его
секцию `.text`. Считайте вызовы в
`unit_*.cpp` до native stages, включая шаблонные формы `vu::name<...>(...)`.
Не используйте эти числа как частоту игровых операций или как состав
окончательного PLAYER.

Следующий read-only подсчёт проверяет исходный корпус и воспроизводит 5011
helper calls и единственную инструкцию VCALLMSR. Переменные окружения указывают
на подготовленные выше retail-входы:

```python
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import sys

sys.path.insert(0, 'tools')
from aot_stage import require_retail_elf

data = require_retail_elf(Path(os.environ['AT1_ELF']).read_bytes())
shoff = struct.unpack_from('<I', data, 32)[0]
stride, count, names_index = struct.unpack_from('<HHH', data, 46)
headers = [struct.unpack_from('<10I', data, shoff + i * stride) for i in range(count)]
names_header = headers[names_index]
names = data[names_header[4]:names_header[4] + names_header[5]]
for header in headers:
    if names[header[0]:].split(b'\0', 1)[0] != b'.text':
        continue
    address, offset, size = header[3:6]
    for i, (word,) in enumerate(struct.iter_unpack('<I', data[offset:offset + size])):
        if word >> 26 == 0x12 and ((word >> 21) & 31) >= 16 and (word & 63) in (0x38, 0x39):
            print(f'VU0 call: {address + 4 * i:08X} {word:08X}')

raw = Path(os.environ['AT1_GENERATED'])
receipt = json.loads((raw / 'at1-raw-ee-translation.json').read_text())
for name, expected in receipt['inputs']['sources'].items():
    assert hashlib.sha256(Path(name).read_bytes()).hexdigest() == expected, name
for name, expected in receipt['files'].items():
    assert hashlib.sha256((raw / name).read_bytes()).hexdigest() == expected, name
translator = Path(os.environ['AT1_TRANSLATOR'])
assert hashlib.sha256(translator.read_bytes()).hexdigest() == receipt['inputs']['translator']
pattern = r'\bvu::[A-Za-z_][A-Za-z0-9_]*(?:<[^>]*>)?\('
print('Raw helper calls:', sum(len(re.findall(pattern, p.read_text())) for p in raw.glob('unit_*.cpp')))
```

## Когда пересмотреть решение

Новая работа обоснована, когда обнаружена конкретная повторяемая функция с
наблюдаемыми входами/выходами и потребителем, который сможет перестать
выполнять работу после её переноса. Для micro mode нужны фактически вызванные
entry/key и одинаковые исходные состояния для сравнения. Для эффектов нужны
их семантический владелец, время, lifetime и правила callback/checkpoint.

Проверка должна сравнить одинаковый игровой маршрут или вход, показать
исчезнувшие вычисления/записи/ожидания и стоимость нового представления, а
также сохранить игровой результат. Это критерий для конкретной последующей
оптимизации, а не требование сначала переписать или сохранить устройство PS2.
