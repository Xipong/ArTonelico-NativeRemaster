# Снимок финального drawable

Для проверки геометрии нужен **кадр, переданный в `at1HalSurfacePresent`**. Например, при QHD `--frames-dir` и `PS2_NATIVE_SNAPSHOT` (`native-last.ppm`) могут вернуть исходную текстуру 2560×1792 при фактическом drawable 2560×1440. Они не показывают финальный viewport и host overlay.

1. На изолированной карте запустите `tools/probe_portable.py` для embedded PLAYER с `--width 2560 --height 1440 --present-frame 1200 --present-frame 2400 --frames 2500`; `--press` задаёт ввод. Выбирайте номера уже открытой сцены. Проба работает на частном Win32 desktop без переключения рабочего стола пользователя; копию записанной QA-карты передавайте через `--qa-card-evidence`, не активное сохранение.
2. В `public-probe.zip` сверяйте lossless `present_*.png` и `presented_frames`: токен источника, `source_size`, viewport и размер drawable. `tools/probe_portable.py::present_capture_info` сверяет токен с запрошенным кадром. При переводе PPM → PNG сохраняется **`blit_flags` того же токена**: по нему различают варианты resolve. Запрошенный отсутствующий/повреждённый кадр означает отказ проверки, но остальные валидные кадры остаются в архиве.
3. Для прямого `ps2run --window` (включая Proton) задайте существующий приватный `PS2_PRESENT_CAPTURE_DIR` и `PS2_PRESENT_CAPTURE_FRAMES=1200,2400` (1–64 положительных десятичных номера). Для частного Windows-запуска это поля `environment` launch JSON. Публичный launcher очищает унаследованные `PS2_*`; старый runner без этой функции не может дать такое доказательство.

`upstream/runtime/runtime/src/render/gpu/present_capture.hpp` (`Capture`) копирует из той же поверхности **после** штатного blit и overlay. P6 `present_01200.ppm` создаётся без перезаписи; комментарий хранит `source_frame`, `source=widthxheight`, `viewport=x,y,width,height`, `blit_flags`. Публикация только после успешного вызова present: RGB без row padding, alpha, смены размера или crop. В кадре есть поля и постфильтр, но нет рамки ОС, курсора, композитора или физической развёртки. Нужны `CopySrc` и поддержанный 8-bit RGBA/BGRA; без них захват завершается диагностическим отказом. Писатель и анализатор должны происходить из одной ревизии.

В threaded-пути `window.cpp::capture_holds_source` останавливает потребление последующих native draw, UI и display до обычного deadline источника. Host опрашивает события, ждёт отрезками ≤4 мс. Между попытками действует предел 2 с: начатый вызов драйвера/readback не прерывается. После неудачи допускается повтор тех же пикселей до срока, без нового input ACK; hide/reset/недоступный drawable/истечение срока снимают удержание с причиной. Обычный renderer reset оставляет будущие запросы, rewind source clock отменяет запросы прежней шкалы. На выходе EE публикует хвост очереди, а render owner обрабатывает уже произведённые кадры до исчерпания очереди даже без `--snapshot`. В source-bound пути запрос всё ещё может быть вытеснен cap. Отказы снимают односабмитный диагностический лимит; успешно записанный повтор не перезаписывается. Без запроса нет readback, ожидания, файлового I/O или изменения usage поверхности.

**Время измеряйте отдельно:** тот же ввод с `--frame-timing` вместо `--present-frame` (интервалы начиная с refresh 2 и summary завершённых presents). Для атрибуции, не для эталона, ещё один запуск `--frame-timing --hitch-ms 50`. Удержание источника и readback нарушают тайминг.

## Как проверить

`tests/rendering/presentation/test_present_capture.py` проверяет lifecycle, `tests/rendering/presentation/test_gpu_present_ack.py`
— ACK, `tests/test_probe_portable.py` — упаковку захвата. Отдельный
`tests/rendering/presentation/run_present_capture_wgpu.py` использует настоящий blit и WGPU swapchain
на изолированном Win32 desktop. Ему нужны Windows/WSL interop и SDK,
объявленные в `tests/wgpu_test_support.py`, а также свежие `AGENT_OBJ_DIR` и
`AGENT_OUT_DIR` от storage runner:

```sh
agent-storage run --task at-present-dx12 \
  --keep out/present-capture.json --keep out/present-capture-dx12-qhd.png -- \
  agent-python -B tests/rendering/presentation/run_present_capture_wgpu.py --backend dx12
```

Для второго API используйте `--backend vulkan` в отдельном запуске.
Оракул сравнивает все пиксели при 2560×1440 и 641×360: 4:3, чёрные поля,
overlay в поле, отказ present/CopySrc, дедупликацию и запрет перезаписи.
Эта синтетическая fixture не покрывает ожидание игрового источника,
отмену/shutdown, Proton, пользовательский ввод или физическую развёртку;
их проверяют соответствующие lifecycle suites и PLAYER.
[Владение кадром и метрики](presentation-timing.md).
