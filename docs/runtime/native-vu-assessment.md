# Нативные владельцы вычислений VU

Граница переноса определяется наблюдаемой семантикой игры и реальными потребителями, а не наличием инструкций PS2. Нативный рендер не зависит от исполняемого VU1.

| Участок | Текущая реализация |
|---|---|
| VU0 macro | EE AOT вызывает C++/SIMD helpers из [ps2/vu.hpp](../../upstream/runtime/runtime/include/ps2/vu.hpp); сохраняются наблюдаемые численные результаты и состояние. |
| VU0 micro | [Компиляция и точное исполнение](vu0.md) обслуживают ключи microprogram; неизвестные ключи исполняются интерпретатором. Это существующий исполнитель, а не требование сохранить его архитектуру. |
| VU1 | HiP передаёт геометрию, позы, материалы и камеры нативной сцене; прежние VU1 execution/transport inputs отвергаются. [Графические владельцы](../rendering/native-render-ownership.md). |
| Projected effects | [Projected source](../../upstream/runtime/runtime/include/at1_projected_source.hpp) вычисляет проекцию нативно, публикует исходную геометрию для выбора времени и камеры. |
| Ribbon и animated strips | [Ribbon](../../upstream/runtime/runtime/include/at1_ribbon_source.hpp) и [animated strips](../../upstream/runtime/runtime/include/at1_animated_strip_source.hpp) сохраняют исходные точки, поколения и порядок публикаций. |
| Dynamic Blend | [Dynamic Blend](../../upstream/runtime/runtime/include/at1_dynamic_blend.hpp) напрямую вычисляет обратную базу и строки геометрии, а не исполняет исходную цепочку VU0-регистров. |

Подробнее: [геометрия эффектов](../rendering/native-effect-geometry.md), [ресурсы моделей](../rendering/scene/model-resource-lifetime.md), [пайплайн PLAYER](../build/native-only-pipeline.md).

Следующие изменения оцениваются по исчезнувшим вычислениям, передачам и ожиданиям, точности и сквозной стоимости. Сохранять или переписывать весь векторный блок ради самого блока не требуется. Наличие интерпретатора не доказывает, что его можно удалить без проверки реально достижимых входов.

[Исторический аудит VU от 11 декабря 2026 года](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/d6e4f57dc7a054a4ce762c84323a60d6bdb192b9/docs/runtime/native-vu-assessment.md) содержит статический анализ retail, точные адреса, сравнительные проверки и команды для его ревизии. Кандидаты того аудита не являются текущим планом работ.
