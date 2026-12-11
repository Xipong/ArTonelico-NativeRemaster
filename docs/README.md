# Документация проекта

| Задача | Документ |
|---|---|
| Найти владельца состояния | [Карта кода](PROJECT_MAP.md) |
| Запустить и настроить игру | [Руководство игрока](player/README.md) |
| Собрать и передать комплект | [Windows](../SOURCE-BUILD.md), [SOURCE и PLAYER](build/portable-package.md), [CI](build/windows-runtime-ci.md) |
| Изменить игровое исполнение | [Пайплайн](build/native-only-pipeline.md), [VU0](runtime/vu0.md), [Оценка переноса VU0/VU1](runtime/native-vu-assessment.md), [AOT-диагностика](runtime/aot-diagnostics.md), [IOP и файлы](runtime/native-file-io.md) |
| Изменить графику или интерполяцию | [Владельцы рендера](rendering/native-render-ownership.md), [тайминг и показ](rendering/presentation/presentation-timing.md) |
| Проверить регрессию или время кадра | [Компоненты и AOT](testing/portable-validation.md), [PLAYER](testing/native-player-baseline.md) |
| Изменить ввод, HUD или текст | [События](input/core/native-input-events.md), [мышь](input/core/native-pointer-ui.md), [UI](ui/ui-authoring.md), [диалоги](../localization/EDITABLE_DIALOGUE.md), [текстуры](localization/editing-texture-labels.md), [бой](localization/native-battle-captions.md) |
| Подготовить ресурсы или звук | [Импорт](content/resources/component-data-format.md), [пакеты](content/resources/native-resource-manifests.md), [DDS](content/textures/hd-art-authoring.md), [аудио](audio/README.md), [музыка](audio/authoring/music-pack-source-authoring.md) |
| Проверить готовность релиза | [Направление проекта](../PROJECT_DIRECTION.md), [условия выпуска](RELEASE_SCOPE.md) |

Требования к изменениям в [AGENTS.md](../AGENTS.md). Результаты отдельных прогонов храните в PR вместе с ревизией и командами.
