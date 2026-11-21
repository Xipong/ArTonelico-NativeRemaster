# Запуск шейдеров WGPU

[Инициализация в `gpu.cpp`](../../../upstream/runtime/runtime/src/gs/gpu/gpu.cpp): сначала выбираются устройство и поверхность, затем создаются pipeline. Не путайте выбор backend с настройкой качества или с результатом компиляции. Для Windows PLAYER принудительный QA-выбор — `--qa-gpu-backend vulkan` или `--qa-gpu-backend dx12` вместе с `--frames N` (1..36000).

- При пустом/отсутствующем `PS2_GPU_BACKEND` Windows runtime пробует Vulkan → DX12 на аппаратных адаптерах, затем программный раунд; на других native OS выбирается Primary, в браузере WebGPU. Явные `vulkan`, `dx12`/`d3d12` (без учёта регистра ASCII) требуют совпадения фактического `WGPUAdapterInfo.backendType`. Неизвестное значение, `auto`, список, пробелы или недоступный явно запрошенный backend — ошибка, а не переход на другой API или CPU GS.
- `PS2_GPU_FALLBACK` и `PS2_GPU_LOW_POWER` проверяются **по наличию**. Для аппаратного сравнения удалите их, не задавайте `0`. DX12 может использовать `dxcompiler.dll` и `dxil.dll` рядом с EXE. `PS2_DX12_COMPILER=fxc` выбирает FXC, `=dxc` запрашивает DXC; при отказе возможен объявленный переход на FXC. Проверяйте строку реального компилятора. Vulkan использует SPIR-V и не нуждается в DXC.
- Plain и mip могут компилироваться параллельно; игра ждёт обоих. При включённых mipmaps отсутствие mip pipeline, ошибка validation/OOM даже с ненулевым handle или отказ plain pipeline не разрешают запуск с пониженным качеством. `PS2_MIPMAP=0` выключает mip и worker для отдельного эксперимента; для приёмки оставьте переменную незаданной. `result=ok` в `[shader-startup]` относится к handle, не заменяет итог проверки error scope. Не складывайте времена параллельных стадий.
- У закреплённого `wgpu-native` v29.0.1.1 нет публичного C API для создания, сериализации и присоединения pipeline cache. Feature enum не означает cache hit. Драйверный кэш не принадлежит приложению; не стирайте его для сравнения. [Версия SDK](../../../tests/vendor/wgpu-native/manifest.json).

## Проверка изменения

Команды ниже выполняются из корня проекта внутри `agent-storage run` с `AGENT_OUT_DIR`; для CPU fixtures пути к checkout runtime и SDK можно задать через `AT1_RUNTIME_ROOT` и `AT1_WGPU_ROOT`.

```sh
python -m pytest -q tests/test_shader_startup.py
AT1_SHADER_STARTUP_SANITIZE=1 CXX=g++ python -m pytest -q tests/test_shader_startup.py
python tests/run_shader_startup_wgpu.py --backend vulkan --require-dual-source --work-dir "$AGENT_OUT_DIR/shader-validation"
python tests/run_texture_style_wgpu.py --work-dir "$AGENT_OUT_DIR/sampler-validation"
```

Используйте среду с закреплённым `wgpu` (историческая связка Python `wgpu==0.33.0` и SDK 29.0.1.1). CPU fixture подменяет C API и проверяет ветки отказа/cleanup. Offscreen runner сравнивает версию с манифестом, компилирует shipping WGSL, проверяет layout/entry points, mip, canvas, single/dual и presentation; JSON содержит adapter и хеши исходников. Держите `native/at1_hd_sampling.wgsl` согласованным со встроенным sampler; тест различает BC3 и RGBA8, nearest и bilinear, RGB и alpha (контроль nearest BC3 — `0x000000ff`). Успех на llvmpipe — не Windows PLAYER.

Для сравнения с историческим startup-контролем: RX 6800 XT, обычный painter, internal 4×, DX12/FXC против Vulkan в отдельных холодных процессах, затем повтор с прогретым драйвером. Оставьте одинаковыми WGSL, trust/FMA, `PS2_SCALE`, `PS2_SHARP_2D`, `PS2_TILE`, потоки, окно, ввод и captures. Запишите API/GPU/compiler, module/plain/mip ms, время до первого кадра и disc, отдельно steady-state. Сравните FMV, меню, первую сцену и бой, включая края, палитру и blend; нужен отдельный потребитель mip. Ноль mip draws в прологе не проверяет уровни. [Журналы, версии, исходная матрица и результаты](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/shader-startup.md) относятся к указанным в них сборкам.
