# Исследование Windows Vulkan

Исходная ревизия проекта `268c1354aa4dfd7b1efa086c5ccc49091cf4a83e`. Конфигурация Ryzen 7 5700X, Radeon RX 6800 XT, Vulkan и 240 Гц. Основные сравнения используют QHD 100% и оригинальные кадры с выключенной интерполяцией. Вторичные прогоны используют 125%.

[Ревизии исходников](revisions.md) сохраняют ветки опытов, диагностические варианты и интеграционные сборки. В `measurements/` лежат сводные таблицы сравнений. `tools/` содержит исходники измерителей, ленты ввода, анализаторы и прототипы скриптов. Скрипты сохраняют зависимости лаборатории от SDK, локальных PLAYER и архива QA-карт. Путь `AT1-lab` обозначает корень локальных материалов. Для запуска укажите собственные пути и используйте штатные `tools/build_windows.py` и `tools/probe_portable.py` проекта.

| Дополнительный локальный патч | Базовая ревизия |
| --- | --- |
| [compiler-canonical-path](patches/compiler-canonical-path.patch) | `2feb72e6251615a11c149cb110e3f54d7a5345a8` |
| [wgpu-ab-lockfile](patches/wgpu-ab-lockfile.patch) | `268c1354aa4dfd7b1efa086c5ccc49091cf4a83e` |
| [runtime-ab-lockfile](patches/runtime-ab-lockfile.patch) | `60853220f47661c5ab5e8dd455e1be17dc8e9d21` |
| [interlock-validation-build](patches/interlock-validation-build.patch) | `9c5f04de6c2b97d5c24c76a75d963bc6155bba80` |
| [field-cull-negative-fixture](patches/field-cull-negative-fixture.patch) | `268c1354aa4dfd7b1efa086c5ccc49091cf4a83e` |
| [wgpu-30.0.2-deferred-acquire](patches/wgpu-30.0.2-deferred-acquire.patch) | `2b38d994b38dd001157d31fd3321111103a8dd80` |

Патчи применяются к указанным деревьям через `git apply --unidiff-zero`. Для Vulkan acquire используется репозиторий [gfx-rs/wgpu](https://github.com/gfx-rs/wgpu/tree/v30.0.2), экспериментальный коммит `5e5981c813e265496f0608273ef3d08c90d9ef16`. В нём ожидание fence вынесено из критической секции acquire с сохранением ожидания перед повторным использованием и освобождением. Пара на Windows зафиксировала выигрыш во времени CPU и ухудшение фактического показа.

В архив включены исходники и обработанные измерения. Полные ETL, захваты GPU, образы дисков, AOT, PLAYER и тестовые карты остаются во внешнем хранилище лаборатории.
