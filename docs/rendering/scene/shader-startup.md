# Запуск шейдеров Vulkan

[Сохранение подготовленной работы](retained-render-work.md) связывает общие
shader/layout declarations, descriptor admission и состояние command buffer
с их временем жизни, счётчиками и воспроизводимыми проверками.

[display/device.cpp](../../../upstream/runtime/runtime/src/render/gpu/display/device.cpp) выбирает устройство и поверхность. Требования Vulkan и расширения описаны в [сборке](../../../SOURCE-BUILD.md#сборка-vulkan-renderer), точный допуск находится в [device.rs](../../../upstream/runtime/engine/vulkan/src/device.rs). PS2_GPU_LOW_POWER запрашивает энергоэффективный адаптер. AT1_TEST_SOFTWARE_ADAPTER разрешает CPU-адаптер в headless fixtures.

## Загрузка до первого кадра

Обычный холодный Windows PLAYER допускает установку в частном владельце параллельно с инициализацией Vulkan, после настройки SDL. Публикация установки и её atlas происходит на SDL-владельце до старта потоков EE/графики. Ошибка допуска не запускает игру. `AT1_BOOT_PROFILE=1`: `mount-begin` → `mount-prepared` измеряет частный допуск, `mount-ready` — его публикацию после Vulkan; не суммировать эти перекрывающиеся интервалы. Точные диагностики, replay и state restore сохраняют прежнюю последовательность.

| Что готовится | Где искать время и контракт |
|---|---|
| Установка и RPK | [Layout::open](../../../native/at1_game_data_layout.cpp) проверяет закреплённые пути и каждый файл. Windows переиспользует до 32 открытых каталогов. Независимые проверки RPK используют четыре lane для локального диска и восемь для UNC. Публикация ждёт все результаты и сохраняет порядок ошибок. Журнал [game-data] RPK admission включает весь допуск |
| ELF и строки | [Host](../../../upstream/runtime/host/main.cpp) читает розничный ELF до boot. После load_elf подготовка локального текста идёт параллельно с инициализацией графики. Повторный EVD использует хеш только после побайтовой сверки, диапазоны реплик проверяются отдельно |
| Текстуры локализации | До выбора адаптера начинается чтение. Рендерер ждёт готовность перед допуском потребителей. [DDS-ридер](../../../upstream/runtime/runtime/src/render/gpu/at1_dds_file.hpp) читает базовый уровень прямо в его буфер. PLAYER использует locale.at1dds (AT1DDS01) с одним открытым файлом. Экспорт сверяет справочник и SHA-256 членов. Отдельные DDS остаются входом авторинга |
| Шейдеры | Cargo компилирует GLSL, оптимизирует SPIR-V, запускает spirv-val и сверяет descriptor metadata. Готовые программы встраиваются в библиотеку. Maintenance5 допускает inline SPIR-V, остальные устройства используют переиспользуемые VkShaderModule. [Создание pipeline](../../../upstream/runtime/engine/vulkan/src/pipeline.rs) |

### Программы Vulkan и значения материалов

scene_init параллельно строит конечный набор программ из допустимых семантических состояний. Ключ включает shader entry points, layout, форматы attachment и контракт прямого или indirect vertex input. Независимые fragment families чередуются, чтобы несколько lane не ждали одну и ту же shader library. На CPU до 8 логических потоков сохраняется прежний максимум в 4 lane; на более крупных системах используется до половины логических потоков, максимум 8. Диагностический `AT1_NATIVE_PROGRAM_LANES=1..16` позволяет сравнить 4/8 на одном драйвере и одном seed. [native-programs] показывает число программ, фактическое число lane, wall-time до готовности и сумму/максимум длительности вызовов создания отдельных программ. Сумма не является CPU-time и может включать ожидание общей driver library/cache.

Материал держит готовую программу и задаёт push constants, blend, coverage, depth compare/write и color mask. Vulkan 1.3 обеспечивает динамическую настройку глубины. Полный extended_dynamic_state3 позволяет задавать цветовое смешивание динамически. В остальных случаях точные режимы используют integer composition. Ordered fragment interlock выбирается по поддержке независимо. Снимки предыдущего цвета принадлежат конкретным потребителям.

Canvas, UV compute, Field, Map, capture и resample готовят программы до первой сцены. Blit, HUD и оконное меню строят варианты для форматов исходной поверхности и выбирают готовый вариант после её восстановления. Reflection проверяет layout владельца и отмечает используемые bindings. Отказ обязательной программы останавливает запуск до публикации сцены.

### Pipeline cache нативного устройства

AT1_VK_PIPELINE_CACHE выбирает работу с native-vulkan-pipeline-cache.bin в текущем user-data.

| Режим | При старте | При успешном завершении |
|---|---|---|
| record | Пустой кэш | Записывает атомарной заменой |
| replay | Загружает совместимый кэш | Сохраняет входной файл как есть |
| persist (по умолчанию) | Загружает совместимый кэш | Записывает новый кэш |
| off | Кэш отключён | Кэш отключён |

[Файл PLAYER](../../../upstream/runtime/runtime/src/render/gpu/vulkan_pipeline_cache.hpp) проверяет версию, длину и SHA-256, [драйверный blob](../../../upstream/runtime/engine/vulkan/src/pipeline_cache.rs) связан с устройством и версией драйвера. При повреждении или несовместимости запуск использует пустой кэш. AT1_VK_GPU_PROFILE=1 отключает этот кэш.

Для A/B используйте один EXE и одинаковые настройки. Сейте кэш через record, копируйте его только в профили replay. Снимите read_ms, verified_bytes, initial_blob_bytes, create_ms, [native-programs] и первое успешное изображение. Эти поля показывают загрузку и передачу blob. Попадания отдельных pipeline измеряет драйвер. Состояние внутреннего кэша драйвера учитывайте отдельно.

## Проверка изменения

Подготовьте [рабочие каталоги](../../../SOURCE-BUILD.md#рабочие-каталоги) и SDK текущего checkout.

```sh
export AT1_LINUX_VULKAN_ROOT="$AGENT_OUT_DIR/vulkan-sdk"
python tools/build_vulkan.py --sdk "$AT1_LINUX_VULKAN_ROOT"
python tests/rendering/vulkan/run_vulkan_pipeline.py \
  --library "$AT1_LINUX_VULKAN_ROOT/lib/libat1_vulkan.so" --work-dir "$AGENT_OUT_DIR/vulkan-pixels" --vulkan-cache
```

| Что проверить | Сценарий |
|---|---|
| Полная подготовка и обязательный отказ | [Варианты native-program-*](../../../tests/rendering/presentation/run_native_motion_prefix_vulkan.py) проверяют blend, depth, цветовые маски, появление новых программ после старта и отказ инициализации |
| Движение и растеризация | Варианты native-pc-transitions, native-pc-translation, native-pc-materials. Дополнительно [пиксели материалов сцены](../../../tests/rendering/materials/test_engine_scene_material_vulkan.py) и [цвет с целой глубиной](../../../tests/run_scene_texture_seal_vulkan.py) |
| Пересоздание поверхности, blit и оконный UI | [HUD](../../../tests/run_native_hud_window_vulkan.py) проверяет RGBA8 → BGRA8 → RGBA8 и device loss. [Blit](../../../tests/run_native_blit_linux.py) · [Window UI](../../../tests/run_window_ui_vulkan.py) |
| DDS и выборка | [Texture style](../../../tests/run_texture_style_vulkan.py) сравнивает BC3, RGBA8, BGRA8 для арены и резидентного буфера. [BC decode](../../../tests/run_scene_bc_vulkan.py) сверяет BC1/2/3 и RGBA8 с независимым декодером. В отчётах указан адаптер |

В PLAYER проведите холодный и прогретый запуск на том же вводе, разрешении, языке, арте и аудио. Сравните допуск установки, подготовку pipeline, первую показанную картинку и время стабильного кадра отдельными границами. Пройдите FMV, меню, поле и бой. Для проверки mip выберите использующий его материал. Захват и трассировку выполняйте отдельным прогоном.
