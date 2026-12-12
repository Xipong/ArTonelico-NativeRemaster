# Сравнение стоимости исполнения сцены

Текущие владельцы: [рендер](../native-render-ownership.md), [ресурсы](../scene/native-image-resources.md), [время жизни](../scene/native-resource-lifetimes.md), [тайминг и показ](presentation-timing.md).

Для проверки численной выборки, готовых вершин, фактического спроса на GPU-ресурсы и владения глубиной используйте [компонентные проверки](../../testing/portable-validation.md) и `tests/rendering/presentation/run_native_motion_prefix_vulkan.py`. Для сквозного измерения — [маршрут PLAYER](../../testing/native-player-baseline.md). Учитываются полная стоимость подготовки, копирования, отправки и показа, а не отдельный счётчик.

[Историческое сравнение на фиксированных ревизиях](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/d6e4f57dc7a054a4ce762c84323a60d6bdb192b9/docs/rendering/presentation/scene-execution-cost.md) сохраняет workloads, измерения, команды и ограничения PR. Оно не является текущим main baseline или FPS-тестом пользовательского GPU.
