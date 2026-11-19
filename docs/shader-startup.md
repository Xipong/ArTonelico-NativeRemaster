# Native shader startup: поддержанный Vulkan/SPIR-V маршрут

## PR5: полная проверка текущих шейдеров

В `ded7f4f` канонический `native/at1_hd_sampling.wgsl` отстал от встроенного
фрагмента `gs.wgsl` на две строки: не отделял формат DDS от флага nearest и не
учитывал этот флаг при выборе фильтра. Production-проверка источников поэтому
останавливала сборку с `canonical native HD sampling/runtime shader mismatch`.
PR5 синхронизирует канонический фрагмент с уже используемой runtime-семантикой.
Это исправление source binding, а не обнаруженная синтаксическая ошибка WGSL.

`tests/run_texture_style_wgpu.py` теперь исполняет оба источника независимо,
вместе с PC scene sampler. Старый канонический BC3 sampler при установленном
флаге nearest возвращал `0` вместо ожидаемого `0x000000ff`; встроенный sampler
возвращал правильный пиксель. После синхронизации проверяются 16 сочетаний
источника, BC3/RGBA8, nearest и GS bilinear с точным цветом и alpha.

`tests/run_shader_startup_wgpu.py` дополняет CPU fixture настоящим wgpu-native.
Он читает полные shipping-модули GS, HW scene, blit и inline overlay, использует
production ABI групп ресурсов и создаёт все стартовые compute pipelines,
отдельный mip pipeline, PC canvas, HW single/dual и оба формата presentation.
Версия native library сверяется с `tests/vendor/wgpu-native/manifest.json`.
Отсутствующая зависимость, недоступный явно выбранный backend, ошибочный WGSL
или pipeline layout завершают команду ошибкой. JSON-отчёт включает фактический
adapter/backend и SHA-256 всех входных исходников; старый отчёт не сохраняется
после неудачного повторного запуска.

```bash
python -m pip install wgpu==0.33.0
python tests/run_shader_startup_wgpu.py --backend vulkan --require-dual-source \
  --work-dir "$AGENT_OUT_DIR/shader-validation"
python tests/run_texture_style_wgpu.py --work-dir "$AGENT_OUT_DIR/sampler-validation"
```

В PR5 полная проверка прошла **23 module/pipeline cases** на **wgpu-native
29.0.1.1, Vulkan, Mesa 25.0.7 llvmpipe**. Это software Vulkan, не физическая
RX 6800 XT и не запуск Windows PLAYER. Отдельный CPU startup fixture сохранён
с `-Werror`: удалено устаревшее неиспользуемое `g_settings`, мешавшее Clang;
10 тестов проходят, основной сценарий содержит 714 assertions.

Ниже сохранён исторический отчёт реализации Vulkan startup; его старые
параметры, ограничения и результаты относятся к указанной в нём ревизии.

## Результат и границы

В изменяемом `private/runtime-desktop-v2/runtime/src/gs/gpu/gpu.cpp` Windows native painter теперь сначала пробует **Vulkan**, затем при отказе instance/adapter/device — DX12. Это кандидат на устранение долгого **FXC** startup, не заявленное измерение ускорения. Явный `PS2_GPU_BACKEND=dx12` сохраняет прежний HLSL маршрут. Default renderer launcher, external GS, host/input, CMake, WGSL и замороженный `runtime-port` не менялись.

Фактическая причина из родительского `at-native-logo-base-…/probe-evidence.zip/native.log`: AMD Radeon RX 6800 XT, **Direct3D 12 / FXC**, 9 shaders **31293 ms**, mip shader **43514 ms**, 0 mip draws. Vulkan передаёт Naga-generated SPIR-V драйверу и исключает HLSL→FXC/DXC из этого пути. Компиляция драйвером всё равно остаётся; её длительность и steady-state производительность требуют настоящего GPU. Ранее упомянутый `docs/runtime-research.md` DX12-first описывает старый default.

## Что реально умеет установленный C API

Проверен **wgpu-native v29.0.1.1**, уже установленный в `toolchains/ps2-native-deps/windows-x64/wgpu-native`, без обновления SDK:

- `include/webgpu/wgpu.h`: `WGPUNativeFeature_PipelineCache = 0x0003002B` (строка 601), report-counter `pipelineCaches` (1292). Комментарий: Vulkan supported, DX12/Metal unimplemented. **Это не функции создания/чтения cache.**
- В обоих headers нет pipeline-cache handle/descriptor/create/get-data/attach API.
- `objdump -p lib/wgpu_native.dll` и `nm --defined-only --extern-only lib/libwgpu_native.a`: по **228 публичных `wgpu*` C symbols**, ни одного pipeline-cache C symbol. Rust-mangled внутренние cache symbols в static library не являются поддержанным C ABI.
- [wgpu-native v29.0.1.1 `src/lib.rs`](https://github.com/gfx-rs/wgpu-native/blob/v29.0.1.1/src/lib.rs#L2038-L2077): `wgpuDeviceCreateComputePipeline` задаёт `cache: None` с `TODO(wgpu.h)`; render pipeline делает то же. Нельзя присоединить cache, даже запросив feature.
- [wgpu-hal 29.0.3 Vulkan](https://github.com/gfx-rs/wgpu/blob/v29.0.3/wgpu-hal/src/vulkan/device.rs#L634): `compile_stage` генерирует SPIR-V; `create_compute_pipeline` использует его. [DX12](https://github.com/gfx-rs/wgpu/blob/v29.0.3/wgpu-hal/src/dx12/device.rs#L2166) сначала вызывает `load_shader`, затем `CreateComputePipelineState`. Версия HAL сверена с имеющимся license Cargo.lock.

Идентичность SDK проверена SHA-256: `wgpu.h` = `873faa1c1b63d48e4d866000fc51a163e85d0f7c6c01425c687d3f12d073ff74`, static library = `0b5206ac8313a33d5f276417328ed8d077e1c0cc1b25f3a700da6dd0f284b326` (совпадают с install receipt).

**Application-owned persistent shader/pipeline cache здесь НЕ реализован.** Нет фиктивного hit, сериализации opaque handles, обращения к приватному Rust ABI, SDK fork либо неконтролируемого cache в cwd. Драйверный disk cache может существовать, но его наличие/hit/путь этим C API не контролируются. Vulkan — поддержанный backend route, не обещание persistent cache. Если позже SDK действительно предоставит cache API, его отдельная реализация должна иметь явный user-data path, ключ реальных shader bytes + constants/SCALE + backend/GPU/driver/ABI, integrity/size checks, atomic replace и отказ испорченных данных с обычной перекомпиляцией.

## Поведение и интеграционный контракт

| Поле | Контракт |
|---|---|
| `PS2_GPU_BACKEND` отсутствует/пусто | Windows: Vulkan→DX12; сначала реальные GPU, затем прежний явно отмеченный software-adapter round. Другие native OS: прежний `Primary`; browser: WebGPU. |
| `PS2_GPU_BACKEND=vulkan` | Только Vulkan, без перехода на DX12 или CPU GS. |
| `PS2_GPU_BACKEND=dx12` / `d3d12` | Только DX12, без перехода на Vulkan или CPU GS. Регистр ASCII не важен. |
| Невалидный непустой backend | Ошибка и exit failure, а не прежнее ignore/default. Whitespace/`auto`/список backend недопустимы. |
| `PS2_GPU_FALLBACK` присутствует | Прежний диагностический запрос software adapter. Только при этом разрешён CPU adapter для явно выбранного API. **Удалить**, не задавать `0`, для hardware acceptance. |
| `PS2_GPU_LOW_POWER` присутствует | Прежний low-power adapter preference; для сравнения удалить, если он не является намеренным условием. |
| `PS2_DX12_COMPILER=fxc|dxc` | Прежняя логика только на DX12. DXC ищется рядом с EXE; при его недоступности/отказе возможен **сообщённый** FXC fallback, поэтому проверять фактический compiler log. На успешном Vulkan пути DXC даже не ищется. |
| `PS2_SCALE`, `PS2_SHARP_2D`, `PS2_TILE` | Прежние валидаторы/значения/ресурсные границы, без уменьшения качества ради скорости. |
| `PS2_MIPMAP` | Default остаётся включённым. `PS2_MIPMAP=0` не запускает mip worker; это только отдельный диагностический A/B, не новый default. |
| `PS2_GS_SHADER`, `PS2_GS_SHADER_TRUSTED`, `PS2_GPU_TRUSTED`, `PS2_EXPLICIT_FMA` | Прежняя source loading/trust/FMA логика; точные bytes WGSL, overrides и bindings не изменены. Vulkan использует прежнее для Vulkan значение EXPLICIT_FMA; DXC по-прежнему использует свою существующую ветку. |

При single-backend request сверяется **реальный `WGPUAdapterInfo.backendType`**, а не только instance mask. Отказ query info/limits/device освобождает созданные ресурсы. Явный backend failure завершает процесс даже при scale 1, исключая незаметный CPU GS. В default mode до создания shaders остаётся сообщённый DX12 fallback; после ошибки shader compilation renderer не перезапускается на другом API и не продолжает с неполным набором программ.

Mipmap pipeline failure не превращается в plain raster с игнорированием mip levels. Первичные и mip-шейдеры по-прежнему компилируются параллельно, но владелец старта дожидается обоих до запуска игры. Нулевой pipeline handle или перехваченная через WebGPU error scope ошибка validation/OOM (даже с ненулевым handle) возвращаются в обработчик запуска PLAYER. При медленном mip-шейдере первый кадр может появиться позже. Ошибки уже запущенного GPU не меняют политику завершения. Тайминги и изображение на реальном GPU нужно проверить отдельно.

### Логи для parent prober

Старые строки `9 shaders compiled in … ms`, `mipmap draw program compiled in … ms`, `graphics API: …`, фактическая adapter/compiler строка сохраняются. Добавлены bounded startup records:

```text
[shader-startup] backend=vulkan compiler=native stage=module ms=…
[shader-startup] backend=vulkan compiler=native entry=raster mip=0 ms=… result=ok
[shader-startup] backend=vulkan compiler=native entry=raster mip=1 ms=… result=ok
```

`backend`: `vulkan|dx12|metal|other|webgpu`; `compiler`: `native|FXC|DXC` (`native` означает не DX HLSL compiler, **не** отсутствие driver compile); `entry`: upload/copy_read/copy_write/load_clut/display/raster/resolve/snapshot/decode; `mip`: 0/1; `ms`: wall-clock integer milliseconds. Для module record нет `entry/mip/result`. Девять plain pipelines + один mip при enabled default. Mip worker параллелен plain compile: времена нельзя складывать в общий elapsed. `result=ok` — ненулевой pipeline handle, не подтверждение отсутствия scoped errors или готовности GPU.

## Выполненные source/CPU проверки

`tests/shader_startup_cpu.cpp` включает **настоящий production `gpu.cpp`**, подменяя только C API fake functions. Ни game, ни окно, ни shader compiler/GPU library не линкуются и не запускаются. Linker GC удаляет прочие runtime paths. `tests/test_shader_startup.py` компилирует этот harness и запускает bounded cases.

- **Clang 18.1.3: PASS, 6 tests**, основной case 288 assertions: Windows/non-Windows ordering; case-insensitive explicit API; invalid values; fallback and software-adapter priority; действительные backend identity/limits/features; 7 injected instance/adapter/info/limits/device/mismatch failures с cleanup; 8 timestamp/dual-source/card combinations; plain/mip dispatch identity. Ещё 5 process refusal cases: invalid, unavailable, software-only explicit backend, missing mip, fatal validation.
- **GCC 13.3.0 + ASan/UBSan: PASS, те же 6 tests / 288 assertions**, без diagnostics.
- Clang `-std=c++20 -fsyntax-only -DPS2_GPU -ffp-contract=off` всего `gpu.cpp` с настоящими SDK headers: **PASS**. Harness отдельно компилирует весь TU после последнего изменения.
- `git diff --check`: **PASS**. Невладеемые baseline patches и `replacement_stream.hpp` сохранены.

Команды из project root:

```bash
/home/xipong/agent-work-main/scripts/agent-storage run --task at-shader-cpu -- \
  /home/xipong/agent-work-main/scripts/agent-python -m unittest discover \
  -s tests -p test_shader_startup.py -v

/home/xipong/agent-work-main/scripts/agent-storage run --task at-shader-san -- \
  env CXX=g++ AT1_SHADER_STARTUP_SANITIZE=1 \
  /home/xipong/agent-work-main/scripts/agent-python -m unittest discover \
  -s tests -p test_shader_startup.py -v
```

Runner допускает `AT1_RUNTIME_ROOT`, `AT1_WGPU_ROOT`, `CXX`; outputs только в обязательном `AGENT_OUT_DIR`. Изначальные compile failures устранены без изменения production: inherited missing-field warning подавлен локально в harness; Инъекции startup отказов проверяют null mip handle, validation и OOM с ненулевым handle, join при отказе plain pipeline, освобождение промежуточных handles и отключённый диагностический mip worker.

## Обязательный GPU acceptance у родителя

**Ни Windows build, ни игра/GPU в этом срезе не запускались. Быстрый boot и корректные pixels пока НЕ подтверждены.**

1. Пересобрать native Windows EXE из этого settled `runtime-desktop-v2`, обновить source-bound receipts обычным parent workflow. Новых sources/CMake entries нет. Для own painter удалить `PS2_GS_BACKEND` (не задавать `native`), `PS2_GS=gpu`, `PS2_GPU_HW` удалить, `PS2_SCALE=4`. Не переносить сюда external-GS HD acceptance: native HD implementation этот срез не добавляет.
2. На той же RX 6800 XT сравнить **отдельные холодные процессы** с `PS2_GPU_BACKEND=dx12` + `PS2_DX12_COMPILER=fxc` и `PS2_GPU_BACKEND=vulkan`. **Оба с PS2_MIPMAP unset**, одинаковыми shader/trust/math/filter/scale, thread/window/capture/input policies. Повторить ещё по одному процессу без стирания пользовательского/driver cache, отмечая warm driver state отдельно. Никакого глобального driver-cache/config edit.
3. В receipts сохранить фактические GPU/API/compiler, module/plain/mip startup durations, first-frame/disc boundary и полный elapsed. Vulkan должен сообщать SPIR-V route, не DX12 compiler, не software adapter; plain/mip pipelines обязаны завершиться без errors. Численный выигрыш снять из этих измерений, не подставлять старые 31 s или разницу общих elapsed за steady-state FPS.
4. Сравнить согласованные captures FMV/меню/первой сцены/боя на тех же границах; проверить GS raster differences/FMA-sensitive edges, texture sampling/CLUT/blend и отсутствие швов. Отдельно существующий GPU mipmap fixture или реальный mip consumer должен сохранять levels; ноль mip draws в intro не доказывает mip correctness. Проверить целевой scale и retained limits; higher-scale failure должен оставаться явным, без silent 1×.
5. Проверить unset backend выбирает Vulkan на этой машине и `dx12` явно возвращает прежний маршрут. Если Vulkan boot/visual/steady-state gate не пройден, **не экспортировать новый default**: parent launcher может явно оставить `PS2_GPU_BACKEND=dx12`, а кандидат сохранить для расследования. Ошибка shaders — exit failure, а не «успешный быстрый boot».

Этот patch не меняет shipped launcher defaults, не доказывает улучшение native steady-state и не устраняет работу драйверного shader compiler. Его подтверждённый результат — поддержанный SPIR-V route по default Windows policy, строгий API selection/failure contract и готовые CPU observers; GPU-эффект остаётся измеряемым parent gate.
