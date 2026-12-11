# Pixel Interlock: сравнение с main

[`compare_pixel_interlock.py`](../../../tests/compare_pixel_interlock.py) собирает
один пиксельный fixture для двух неизменяемых Git-снимков и выполняет четыре
комбинации: main / candidate × `AT1_VK_PIXEL_INTERLOCK=0/1`. Для каждого
снимка требуется Vulkan SDK, собранный из тех же исходников. Runner проверяет
receipt SDK, хеширует fixture и сравнивает RGBA/D32 контрольных сцен между
всеми четырьмя комбинациями.

## Подготовка

Нужны зависимости из [SOURCE-BUILD](../../../SOURCE-BUILD.md) и рабочий Vulkan.
Сначала зафиксируйте candidate. Создайте отдельный checkout актуального main
и новые каталоги сборки вне исходников:

```sh
git fetch origin main
git worktree add --detach ../at1-main origin/main
python tools/build_vulkan.py --project ../at1-main \
  --sdk /tmp/at1-main-vulkan --target-dir /tmp/at1-main-vulkan-build
python tools/build_vulkan.py \
  --sdk /tmp/at1-candidate-vulkan --target-dir /tmp/at1-candidate-vulkan-build
python tests/compare_pixel_interlock.py \
  --baseline origin/main --candidate HEAD \
  --baseline-sdk /tmp/at1-main-vulkan \
  --candidate-sdk /tmp/at1-candidate-vulkan \
  --out /tmp/at1-interlock-comparison --timings
```

Этот runner использует Linux fixture SDK. Windows PLAYER отдельно проверяет
создание pipeline на целевом драйвере и игровой маршрут. Для аппаратного
сравнения сохраняйте одинаковые разрешение, render scale, входные ресурсы,
драйвер и настройки. Отключение Interlock не отключает ordered local read:
при наличии этой возможности renderer вправе выбрать её в обеих комбинациях.

## Что проверяется

Пиксельные случаи покрывают HiP/World signed blending, FB_ONLY, маски,
палитры и фильтрацию; Field с перекрывающимися треугольниками; дробную
импортированную глубину; переход от упорядоченной записи к обычному
hardware depth test; смену владельцев и форматов глубины. Эталон цвета и
глубины вычисляется независимо от оптимизированного прохода.
Отдельная проверка исполняет ограниченную публикацию R32 → D32 даже на
устройстве без Interlock: нулевая и максимальная Z16, дробная глубина за
пределами областей и между ними, смена исходного изображения и пустые входы.
`pipeline_outputs.cpp` дополнительно проверяет sampled-read и ранний depth
test одного read-only D32 с сохранением его значений как в одной записи,
так и между submissions. Его color-only storage fixture отдельно проверяет
полный viewport, ограниченный renderArea и зависимость между двумя проходами
без color/depth attachments. Для этой проверки не требуется Pixel Interlock.

`native-ct24-sprite-interlock` сравнивает обычные снимки destination, local
attachment и доступный storage Interlock на одинаковой смешанной стопке.
Проверяются point/bilinear sampling, wrap modes, source-over/replace/cutout/
additive, alpha 0 и больше 128, сохранение исходной destination alpha,
независимых raw Z и дробного D32, а также ограниченное исправление damage.
На реальном storage route fixture требует ненулевой draw witness, отсутствие
копий/dispatch и отсутствие color/depth attachments у прохода.

`native-source-seed-receipt` сравнивает сохранение физического seed на месте
с принудительным восстановлением. Encoder handoff, другой банк, новая
версия seed и реальная запись в shared depth должны вернуть копирование.
Отдельный Screen writer создаёт seed и затем меняет RGB внутри того же
source operation: последующее восстановление обязано применить дробное
смешивание ровно один раз. Независимый visual output продолжает загружать
свои исходные planes. Проверяются канонический D32-only seed и независимая
пара high-bit R32 / дробный D32.

В `interlock-comparison.json` записаны:

- фактический тип и идентификатор устройства, включённые возможности;
- выбранный World route и число наблюдавшихся draw с storage Interlock;
- успешные пиксельные проверки и явные сообщения о недоступном Interlock;
- число проходов, draw, копий и объём команд в двух неизменных боевых сценах;
- при `--timings`, интервалы Vulkan queue на физическом GPU для каждого
  кадра после прогрева, с чередованием порядка процессов.

Боевые сцены являются синтетическими нагрузками с процедурными текстурами.
Они не заменяют измерение Viola и переходов в PLAYER. Число Interlock draw
в каждой сцене показывает, использовала ли эта нагрузка оптимизированный
путь. Нулевое число не свидетельствует о скорости самого Interlock.
Runner проверяет это число отдельно в каждом процессе измерения: смена
маршрута между проверкой и замером завершает сравнение с ошибкой. Замеры
без storage Interlock явно помечены как обычная или local-read нагрузка.

Для целевой World-нагрузки используйте `native-map-feedback-bench` из
[GPU pass timing](gpu-pass-timing.md#fixtures). Он исполняет per-primitive
snapshot reference, доступный gather/fold и фактически выбранный ordered
путь на одинаковых mixed, equal-depth и occluded входах. Каждое исполнение
проверяет RGBA8/R32/D32 и записывает отдельные draw witnesses. Runner
сохраняет `AT1_VK_PIXEL_INTERLOCK`; значения `0` и `1` задаются отдельным
процессам. Отсутствующий gather или ordered pipeline отмечается явно.

## Программный Vulkan

Для проверок в облаке добавьте `--software-vulkan` и при необходимости
`--vulkan-icd /absolute/path/lvp_icd.json`. Пиксели и объём записанной работы
можно проверять на CPU. Runner не публикует GPU-performance для CPU или
устройства неизвестного типа, даже если передан `--timings`. Отсутствие
Interlock при запросе `1` фиксируется как `unavailable`; успешный fallback
не считается выполнением Interlock.

`AT1_VK_VALIDATION=1` и `VK_LAYER_PATH` сохраняются для проверочных запусков.
Ошибки validation завершают сравнение с ошибкой. Отчёт сохраняется также
при неуспешной сборке или пиксельной проверке, с причиной и журналами.

## Подтверждённое сокращение работы второго этапа

Сравнение выполнено между `84be9e69` (первый этап этого PR после объединения
с main `66f98611`) и renderer `90ea70e7`. Обе сборки получили одинаковый
тестовый набор, SHA-256
`9f78028c04983a646c3bbcf124f3ef952ae139ba4b9b23e4108262728270d701`.
SDK каждой сборки проверен по её собственным исходникам. Последующие
коммиты добавили тесты, документацию и подготовку CI, не меняя renderer.

`native-map-feedback-bench`, 3200×1800: три маршрута, три варианта глубины,
шесть повторений каждой комбинации. Все 54 submissions на каждой сборке
прошли пиксельные проверки; RGBA8/R32/D32-хеши всех девяти комбинаций
совпали между сборками. Счётчики работы стабильны на всех повторениях:

| Фактический маршрут | Копии, до → после | Байт копирования, до → после | Compute dispatch, до → после |
| --- | ---: | ---: | ---: |
| Snapshot reference | 18 → 15 | 309 999 640 → 240 879 640 | 0 → 0 |
| Gather/fold | 6 → 3 | 138 240 000 → 69 120 000 | 0 → 0 |
| Ordered local read | 4 → 2 | 92 160 000 → 46 080 000 | 1 → 0 |

В ordered-маршруте исчезли две обратные копии seed и лишний полный экспорт
D32 в R32 (90 000 compute workgroups). Число draw осталось равным 1,
проходов 2, включая начальную очистку fixture. Capture независимого seed
сохранён. Байт копирования означает payload команд; это не измерение
физического трафика памяти или времени GPU.

Устройство проверки: llvmpipe с ordered local read и без Pixel Interlock.
Поэтому таблица подтверждает общую оптимизацию source seed. Новый CT24
storage shader здесь проверен компиляцией, SPIR-V validation, точной
арифметикой и допуском planner; аппаратное исполнение явно пропущено.
40 запусков десяти пиксельных случаев (две сборки × `0/1`), два запуска
исходных Screen-спрайтов и четыре capability probes завершились успешно.
Ошибок Vulkan validation не обнаружено. Эта проверка не даёт FPS или
процент ускорения RX 6800 XT.
