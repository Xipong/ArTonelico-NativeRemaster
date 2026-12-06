# Карта Ar tonelico Native Remaster

| Подсистема | Где начинается работа |
|---|---|
| Запуск и настройки | [Вход Windows](../native/port_launcher.cpp) выбирает установку, язык и настройки. [Host](../upstream/runtime/host/main.cpp) запускает игровую сессию |
| Игровая логика | [EE-транслятор](../upstream/runtime/recomp/main.cpp), [порядок преобразований](../tools/build_windows.py), [запуск и сохранение состояния](../upstream/runtime/runtime/src/system.cpp) |
| Публикация мира и время | [Публикация состояния](../upstream/runtime/runtime/src/render/renderer.cpp), [часы визуальной сцены](../upstream/runtime/host/visual_clock.hpp), [контракт показа](rendering/presentation/presentation-timing.md) |
| Рендеринг | [Запись сцены](../upstream/runtime/runtime/src/render/gpu/hwdraw.cpp), [подготовка изображения](../upstream/runtime/runtime/src/render/gpu/gpu.cpp), [очередь Vulkan](../upstream/runtime/engine/vulkan/src/commands/queue.rs), [вывод и восстановление swapchain](../upstream/runtime/runtime/src/render/gpu/surface_worker.hpp) |
| Ресурсы | [Импорт установленных компонентов](../tools/build_component_data.py), [игровой доступ к файлам](runtime/native-file-io.md) |
| Управление и интерфейс | [Окно SDL](../upstream/runtime/host/window.cpp), [события ввода](input/core/native-input-events.md), [разметка интерфейса](ui/ui-authoring.md) |
| Текст и звук | [Редактирование реплик](../localization/EDITABLE_DIALOGUE.md), [текстурные надписи](localization/editing-texture-labels.md), [звуковые подсистемы](audio/README.md) |
| Проверка и поставка | [Компоненты и AOT](testing/portable-validation.md), [Windows PLAYER](testing/native-player-baseline.md), [упаковка](build/portable-package.md) |
