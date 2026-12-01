# Полный кадр на AMD: RGP и возможности framebuffer fetch

Профилируйте обычный Windows PLAYER и его нативные поверхности. Внешний
рендерер, ISO-плеер или replay графических команд не измеряют этот путь.
Для времени кадра используйте отдельный [прогон полного конвейера](../rendering/presentation/presentation-timing.md#полный-конвейер-player).

## Включение меток

Установите `AT1_HAL_GPU_PROFILE=1` **перед запуском** процесса PLAYER. Для Vulkan
HAL включит debug labels и shader debug info, затем один раз запишет
`[at1-gpu-profile]` для выбранного
адаптера. Vulkan использует `VK_EXT_debug_utils`: существующие имена проходов
попадут в инструменты, например `native field gather`, `native field direct
resolve`, `native ordered field resolve` и `native authored depth in-place`.
Без флага HAL не включает эти возможности и не запрашивает новые свойства.
На D3D12 и Metal флаг только печатает выбранный адаптер; дополнительные debug
flags не добавляются. В частности, D3D12 сохраняет обычную оптимизацию шейдеров.

Режим не включает validation, timestamp queries, readback или синхронное
ожидание кадра. Если `AT1_HAL_VALIDATION` был установлен отдельно, удалите
его перед замером; удалите также `AT1_HAL_QUEUE_TIMING` и подробные трассировки.
RGP-захват влияет на работу драйвера, поэтому его длительность не служит
обычным результатом FPS. [AMD описывает поддержку Vulkan debug markers](https://gpuopen.com/manuals/rgp_manual/user_debug_markers/).

## Захват полного кадра Виолы

Нужны RX 6800 XT с установленным AMD-драйвером и Radeon Developer Tool Suite.
Radeon Developer Service предоставляет доступ к драйверу; Radeon Developer
Panel CLI делает захват; Radeon GPU Profiler открывает полученный `.rgp`.
[Схема инструментов AMD](https://gpuopen.com/manuals/rdp_manual/).

1. Зафиксируйте SHA исходников и EXE, версию драйвера, хеш архивной QA-карты,
   маршрут ввода, разрешение окна, render percent, aspect, частоту интерполяции
   и режим Present. Используйте изолированный `--user-data`, не рабочую карту.
2. Запустите Radeon Developer Service и подключите Panel **до запуска PLAYER**.
   Для первого захвата удобно остановиться в том же месте Виолы и нажать
   Capture profile. Убедитесь по журналу PLAYER, что фактически выбран Vulkan.
3. В RGP откройте Event timing с группировкой по User Marker. Проверьте стоимость
   gather, resolve, commit, depth sync, копий и барьеров, затем занятость волн и
   интервалы без полезной работы. Сопоставьте исходный и промежуточный кадры:
   число Present не равно числу новых состояний игры.
4. Для дорогостоящего шейдера сделайте отдельный instruction trace. Сохраняйте
   `.rgp` и журнал рядом с ревизией и маршрутом вне Git.

CLI позволяет повторять захват без управления рабочим столом. Ниже PowerShell;
`$rdp`, `$player` и `$qaData` — абсолютные пути установленного CLI, проверенного
EXE и отдельного QA-каталога. Команду захвата запустите в одном терминале,
затем PLAYER — в другом:

```powershell
& $rdp --version
& $rdp --system-info
& $rdp --mode profiling --process ArTonelico --rgp-capture-mode frame `
    --rgp-auto-capture frame:1800 --output C:\AT1-QA\viola.rgp
```

```powershell
$env:AT1_HAL_GPU_PROFILE = '1'
Remove-Item Env:AT1_HAL_VALIDATION -ErrorAction SilentlyContinue
Remove-Item Env:AT1_HAL_QUEUE_TIMING -ErrorAction SilentlyContinue
& $player --user-data $qaData --gpu-backend vulkan
```

`1800` — пример номера **кадра драйвера**, не EE-тика и не обещание оказаться
в Виоле. Сначала определите нужный кадр на воспроизводимом маршруте; для
ручного входа в сцену используйте Panel. Для анализа инструкций добавьте
`--rgp-instruction-tracing` в отдельном захвате. Актуальные параметры и
ограничения приведены в [официальной справке CLI](https://gpuopen.com/manuals/rdp_manual/radeon_developer_panel_cli/).

## Что устанавливает отчёт о возможностях

HAL запрашивает свойства **своего выбранного физического Vulkan-адаптера**,
а не первого устройства в отдельной утилите. Отчёт содержит GPU, driver,
API version, доступные расширения и отдельные feature bits:

| Поле | Что оно проверяет |
|---|---|
| `dynamic_rendering` | Feature динамического render pass; расширение или core 1.3 |
| `dynamic_local_read` | Feature локального чтения; расширение или core 1.4 |
| `ordered_color` | Упорядоченное чтение/запись цветовых attachments |
| `ordered_depth`, `ordered_stencil` | Отдельные возможности depth/stencil, не выводимые из color |
| `pixel_interlock` | Pixel interlock; независим от attachment access |
| `rgba8_color_input`, `r32uint_color_input` | Поддержка изображения с одновременным COLOR_ATTACHMENT и INPUT_ATTACHMENT usage |
| `framebuffer_fetch_device_candidate` | Есть необходимые признаки для исследования color/raw-Z framebuffer fetch |
| `framebuffer_fetch_renderer` | Реализация в текущем нативном HAL; сейчас `false` |

Кандидат требует `VK_EXT_rasterization_order_attachment_access`, feature
`rasterizationOrderColorAttachmentAccess`, dynamic rendering/local read и оба
формата. Одного имени расширения или Interlock недостаточно. Положительный
результат также не доказывает скорость, корректность AFAIL или достаточность
памяти для конкретных размеров поверхности.

[Пример Khronos](https://docs.vulkan.org/samples/latest/samples/extensions/rasterization_order_attachment_access/README.html)
показывает ordering между примитивами и draw calls внутри одного rendering
scope. Для его применения потребуются input attachments, shader local reads,
состояние pipeline и layout переходы у владельца HAL. Текущий контракт HAL
и его WGSL-конвейер этого не предоставляют: объявление capability не заменяет
реализацию. Нельзя просто сэмплировать записываемую текстуру и рассчитывать
на порядок fragments.

Сначала проверяйте аппаратные признаки и полный кадр. Если эксперимент будет
реализован, сравнивайте итоговые RGBA, raw Z и hardware Z для GEQUAL, FB_ONLY,
перекрытий внутри и между draws, затем один маршрут PLAYER на том же драйвере.
Данные другого GPU или программного Vulkan не подтверждают поддержку и
выигрыш на RX 6800 XT.
