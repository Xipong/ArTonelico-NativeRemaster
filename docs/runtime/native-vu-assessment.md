# Нативные владельцы вычислений VU

Граница переноса определяется наблюдаемой семантикой игры и реальными потребителями, а не наличием инструкций PS2. Нативный рендер не зависит от исполняемого VU1.

| Участок | Текущая реализация |
|---|---|
| VU0 macro | EE AOT вызывает C++/SIMD helpers из [ps2/vu.hpp](../../upstream/runtime/core/runtime/include/ps2/vu.hpp); сохраняются наблюдаемые численные результаты и состояние. |
| VU0 micro | [Исполнитель VU0](vu0.md) читает текущую микропрограмму из 4 КиБ памяти команд при запуске через VIF0 или VCALLMS. |
| VU1 | HiP передаёт геометрию, позы, материалы и камеры нативной сцене; прежние VU1 execution/transport inputs отвергаются. [Графические владельцы](../rendering/native-render-ownership.md). |
| Projected effects | [Projected source](../../upstream/runtime/runtime/include/at1_projected_source.hpp) вычисляет проекцию нативно, публикует исходную геометрию для выбора времени и камеры. |
| Ribbon и animated strips | [Ribbon](../../upstream/runtime/runtime/include/at1_ribbon_source.hpp) и [animated strips](../../upstream/runtime/runtime/include/at1_animated_strip_source.hpp) сохраняют исходные точки, поколения и порядок публикаций. |
| Dynamic Blend | [Dynamic Blend](../../upstream/runtime/runtime/include/at1_dynamic_blend.hpp) напрямую вычисляет обратную базу и строки геометрии, а не исполняет исходную цепочку VU0-регистров. |

## Где вычисляется положение вершин World

[HiP](../../upstream/runtime/runtime/include/at1_hip_scene.hpp) передаёт локальные координаты и параметры модели. В сборке AT [включён только VU0](../../upstream/runtime/runtime/src/vu_micro.hpp). [Адаптер VIF](../../upstream/runtime/runtime/src/vif.cpp) отклоняет попытку загрузить или запустить старую микропрограмму VU1.

Для моделей без освещения прямой вызов и объединённая отрисовка используют одну функцию `unlit_corner` в `engine/vulkan/shaders/world_model.glsl` модуля TKTE. В прямом вызове шейдер получает номер вершины через `gl_VertexIndex`. При объединении нескольких сеток [подготовка на CPU](../../upstream/runtime/runtime/src/render/gpu/scene/world_pass.hpp) записывает адреса трёх вершин и параметры материала. Оба пути вычисляют экранные координаты на GPU.

[Границы снимка](../../upstream/runtime/runtime/src/render/gpu/scene/world_projection.hpp) используют те же индексы треугольника, чтобы ограничить копирование уже отрисованной области. Для сохранения игры [исходные значения UV](../../upstream/runtime/runtime/include/at1_world_uv_endpoint.hpp) должны быть доступны и после освобождения геометрии. При изменении позы между кадрами [рендер](../../upstream/runtime/runtime/src/render/gpu/scene/bindings.cpp) пересчитывает зависимые значения на GPU.

Подробнее: [геометрия эффектов](../rendering/native-effect-geometry.md), [ресурсы моделей](../rendering/scene/model-resource-lifetime.md), [пайплайн PLAYER](../build/native-only-pipeline.md).

Следующие изменения оцениваются по исчезнувшим вычислениям, передачам и ожиданиям, точности и сквозной стоимости. Сохранять или переписывать весь векторный блок ради самого блока не требуется. Наличие интерпретатора не доказывает, что его можно удалить без проверки реально достижимых входов.

[Исторический аудит VU от 11 декабря 2026 года](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/d6e4f57dc7a054a4ce762c84323a60d6bdb192b9/docs/runtime/native-vu-assessment.md) содержит статический анализ retail, точные адреса, сравнительные проверки и команды для его ревизии. Кандидаты того аудита не являются текущим планом работ.
