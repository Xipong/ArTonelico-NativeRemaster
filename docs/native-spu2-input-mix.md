# Активный native ADMA PCM gain/mix

## Что исполняется

В `upstream/runtime/runtime/src/iop/spu2.cpp` production `tick()` теперь вызывает
`render_inputs()`: четыре stereo PCM frame обрабатываются SSE2 за итерацию вместо
четырёх вызовов scalar `render_input()`. Это **активный mixer consumer**, не новый
неиспользуемый decoder, трасса или второй music sink. До изменения этот участок
тоже был C++ hardware compatibility; здесь не заявляется устранение guest ADX
драйвера или перенос всего audio backend из IOP.

Source-owned путь сохраняется:

```
guest driver/libsd -> SPU2 registers + DMA 4/7
  -> spu2::dma -> feed_input -> Core::input
  -> scheduled tick -> render_inputs -> dry/wet buses
  -> existing reverb/master/clamp -> g_sink -> host audio
```

Существующий standalone `native_adx::Decoder` по-прежнему не подключён. Подмена
ADX command/status layer не обоснована восстановленными контрактами: старый trace
содержит только GetStat; отсутствует полное соответствие start/stop/pause/loop,
статусов и реально потреблённых samples. Подробные источники и границы — в
[native-audio-file-seam.md](native-audio-file-seam.md).

## Ограниченный контракт

- SIMD применяется только при наличии compile-time SSE2, минимум четырёх frames,
  непрерывном участке входного кольца и отсутствии потенциального IRQ в этих
  четырёх входных словах. x64 target уже гарантирует SSE2; нового ISA/runtime
  dependency или флага сборки не требуется.
- Проверяются **оба** core: IRQA другого core также может указывать в читаемое
  кольцо. Если возможен IRQ, остаток batch обрабатывает исходный scalar consumer,
  сохраняя точный frame, порядок IRQ и видимые в этот момент cursor/count. Такой
  fallback также покрывает кольцевую границу, короткий tail и платформы без SSE2.
- Signed input и signed BVOL перемножаются в полном s32, затем выполняется прежний
  arithmetic `>>15`. Low/high части SSE2 product реконструируются до shift;
  округление и преждевременная s16 saturation не добавлены. В частности,
  `-32768 * -32768 >> 15 == +32768` остаётся в wide mix bus до прежних clamp.
- Dry/wet channel masks, исходные raw input rings, input cursor/count и порядок
  относительно reverb/master не меняются. ADMA ownership, feed/refill, queue,
  `dma_stop`, DMA completion и SPU RAM writes остаются прежними.
- На tick остаются **32 frames / 768 IOP cycles на sample / 48 kHz**. Presentation
  FPS, host queue и wall clock в этот путь не вводятся; PCM не дублируется.
- Нет нового состояния, cache, чтения assets или полей serializer. Существующие
  RAM/history trailer, Voice POD, transfers и tick scheduling сериализуются как
  раньше. Сохранённые данные читаются тем же кодом. Не исправляются и не выдаются
  за проверенные прежние whole-backend ограничения reverb/state.
- Новых retail executable addresses/opaque constants нет: batch, кольцо, IRQ и
  fixed-point gain следуют существующей production реализации SPU2. Новая ширина
  четыре stereo frames определяется восемью s16 lanes SSE2.

## Минимальная проверка sprint, не консолидированная QA

`tests/native_spu2_input_cpu.cpp` включает actual production TU и сравнивает новый
consumer с сохранённым scalar `render_input()` на 100 коротких input spans. Затем
публичные `write/dma/tick/set_sink/state` проходят synthetic scheduler/IOP-memory
fixture. Никаких игры, SDL/device, desktop, original asset writes или save/config
writes; state — только в памяти fixture.

Покрыты signed gain extremes, положительный headroom +32768, ненулевые wide buses,
раздельные wet masks, оба core, пустой/короткий input, невыравненный cursor и
кольцевая граница, IRQ обоих core с наблюдением cursor/count, byte-equal state,
pending DMA, mirrored IOP input, restore продолжения PCM/events и остановка DMA.

Запуск через owned temporary storage:

```sh
W=/home/xipong/agent-work-main
cd "$W/projects/ArTonelico-NativeRemaster"
$W/scripts/agent-storage run --task at1-adma-mix --keep out/spu2-input.json -- \
  $W/scripts/agent-python -B -m pytest -p no:cacheprovider -q -s tests/test_native_spu2_input.py
# Минимальный UBSan contract: тот же вызов с AT1_SPU2_INPUT_SANITIZE=1.
# Compile-time portable branch: тот же вызов с CXX='c++ -U__SSE2__'.
```

Полученная evidence:

- GCC C++20 `-O2 -Wall -Wextra -Werror`: **407/407** tiny contract checks.
- Тот же contract с UBSan и `-fno-sanitize-recover=all`: **407/407**, без diagnostics.
- Compile-time scalar fallback (`-U__SSE2__`, на том же x64 host): **407/407**.
  Это проверка portable ветки, не ARM/другая аппаратная платформа.
- Существующий focused production SPU2 sink case (`test_audio_cpu.py -k 'linux
  and spu2'`): **12/12**, включая 48 voices/reverb, exact ADMA PCM и sample clock.
- Остальные suites **не запускались**. Windows/full build и интеграцию выполняет
  parent. Дополнительные CMake/build changes не нужны: новый код находится в уже
  собираемом `spu2.cpp`.

Компактные receipts: `logs/agent-runs/at1-adma-mix-beaf30529cd04d578b68981996ad91d7`,
`at1-adma-mix-ubsan-1adda4db80684f429260c0b4e880df64`,
`at1-adma-mix-sink-f39f377b4b974084b7db9adec6f67ddd`,
`at1-adma-mix-scalar-e9b76123eaf74d21a823b156dcfebd0f` под workspace root.

Не выполнены: listening fidelity, live song/voice start-stop-loop-pause, quickload
в игре, SFD/FMВ, AV-sync, целевая Windows сборка и измерение ускорения. Производительность
не измерялась и численное ускорение не заявляется. Whole ADX driver, sequencer/synth,
DMA/interrupt backend, IPU/FMV и AV ownership всё ещё требуют отдельного восстановления
и consolidated QA; эта операция их не обходит.
