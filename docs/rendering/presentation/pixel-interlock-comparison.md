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
