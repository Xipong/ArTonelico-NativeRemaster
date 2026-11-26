# Проверка повторного использования HSE-проекции

Изменение основано на `main` `1d14e52005ab5dca01cbc75725ea3b28665548a6`.
Проверка ниже выполнена 26 ноября 2026 года; это компонентная проверка
контракта, а не замер FPS или приёмка кампании в Windows PLAYER.

## Изменение в живом пути

`Projector` проверяет и загружает матрицу один раз на волну. Общая wave
recipe и композиция mode 5 используют эту подготовку для всех полос.
`stage_mode5` также передаёт результаты принятого native автора в исходное
продолжение: удостоверенный вертикальный leaf повторно использует точные
VU-регистры. Старый арифметический блок выполняется при несовпадении
источника. Остальные инструкции, budget, allocator и state-записи GIF
сохраняют прежнего владельца.

Отдельный sprite mode 5 не получает допуск вертикальной полосы. Набор
принимаемых HSE-материалов и режимов не расширен. Новый последовательный
`project_quad` покрывает порядок четырёх геометрических проекций и раннее
отсечение; новые игровые семейства к нему пока не подключены.

## Выполненные проверки

На Linux, Clang 22.1.8 и повторно Clang 19.1.7, с включёнными assertions
и ASan/UBSan:

```sh
python -m pytest -q \
  tests/test_effect_projection.py::test_effect_projection_cpu \
  tests/test_effect_recipe.py::test_mode17_recipe \
  tests/test_effect_recipe.py::test_mode5_recipe \
  tests/test_effect_recipe.py::test_mode5_projection_reuse_boundary
```

**4 passed.** Проверяются точные результаты 2048 полос, состояние каждого
VU-lane, четыре разных глубины, остановка на каждом возможном отсечённом
угле и восстановление после ошибочного входа. Runtime fixture сравнивает
весь CPU, включая незатронутые поля, и отказывает чужим caller/owner,
оси, sprite, layout, матрице и вершине; отдельно проверяет оба wrapper
continuation и восстановление после yield.

Повторный запуск целых `test_effect_recipe.py` и `test_effect_projection.py`
дал **4 passed, 8 skipped**: пропущены пять retail-проверок, исходный
projector oracle и два частных capture. В локальном executor LeakSanitizer
не работает под ptrace, поэтому задано `ASAN_OPTIONS=detect_leaks=0`;
проверки адресов и undefined behavior остаются включены.

Отрицательный контроль с прежним `at1_effect_graph_cut.hpp` и тем же
runtime fixture завершается на assertion успешного mode-5 reuse. Таким
образом, тест различает новый исполняемый маршрут и прежний отказ.

## Проверки с исходным ELF и предел результата

`test_mode5_continuation_retail` расширен сравнением исходного AOT-вызова
с сохранённой проекцией и без неё, изменённой матрицей/вершиной и yield.
Он требует совпадения CPU/budget, RAM вне заменённых kicks, полного
результата GIF и числа повторно использованных вершин. Он и новый
runtime fixture входят в `test_effect_recipe.py` в job `native-aot` файла
`.github/workflows/rendering-components.yml`. Туда также включён
`test_effect_projection.py`, чей oracle получает свежий `AT1_GENERATED`.

Локально расширенная retail-проверка не выполнена: сырой ELF/AOT в этой
среде недоступен. Её результат должен быть получен в `native-aot`, где
есть исходный `game-data/boot.elf`. Компонентный PASS не заменяет эту
проверку и визуальное сравнение двух эффектов в обычном Windows PLAYER.

Для modes 0/6/7 и layered `0x17E110` остаются source-precision composer,
TEXA/direct-HSE, собственные ABI продолжений и проверка побочных записей.
Хеши тел и таблица адресов не восстанавливают отсутствующие алгоритмы;
поэтому допуск этих семейств не включён. Подробный контракт дальнейшего
переноса находится в [инвентаризации HSE](../rendering/hse/effect-mode-inventory.md),
а рабочий маршрут — в [описании mode 5](../rendering/hse/native-mode5.md).
