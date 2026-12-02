# Документация проекта

Здесь хранятся действующие инструкции и контракты. История отдельных попыток,
замеров и исправлений находится в соответствующих PR и Git history. Документ
описывает ожидаемое поведение; факт проверки конкретной ревизии должен иметь
собственный результат прогона.

## Найти нужную задачу

| Что нужно сделать | Документ |
|---|---|
| Начать правку и найти владельца | [AGENTS.md](../AGENTS.md), [карта проекта](PROJECT_MAP.md), `python tools/locate.py QUERY` |
| Запустить игру и изменить настройки | [Руководство игрока](player/README.md) |
| Подготовить Windows-сборку | [SOURCE-BUILD.md](../SOURCE-BUILD.md), [Windows CI](build/windows-runtime-ci.md) |
| Передать исходники или упаковать PLAYER | [SOURCE и PLAYER](build/portable-package.md) |
| Понять границы нативного исполнения | [Пайплайн и runtime](build/native-only-pipeline.md) |
| Исследовать runtime и AOT | [VU0](runtime/vu0.md), [пассивный capture AOT](runtime/aot-diagnostics.md), [IOP и файлы](runtime/native-file-io.md) |
| Изменить графику или интерполяцию | [Владение графикой](rendering/native-render-ownership.md), [планирование показа](rendering/presentation/presentation-timing.md) |
| Проверить сцену, время кадра или регрессию | [Компоненты и AOT](testing/portable-validation.md), [PLAYER](testing/native-player-baseline.md) |
| Изменить игровой ввод | [События и привязки](input/core/native-input-events.md), [мышь и показанный кадр](input/core/native-pointer-ui.md) |
| Изменить HUD и расположение текста | [Авторинг UI](ui/ui-authoring.md) |
| Изменить диалоги или переведённые надписи | [Диалоги](../localization/EDITABLE_DIALOGUE.md), [текстуры](localization/editing-texture-labels.md), [бой](localization/native-battle-captions.md) |
| Подготовить исходные компоненты или арт | [Импорт](content/resources/component-data-format.md), [ресурсные пакеты](content/resources/native-resource-manifests.md), [DDS](content/textures/hd-art-authoring.md) |
| Изменить звук или музыкальный пак | [Аудио](audio/README.md), [авторинг музыки](audio/authoring/music-pack-source-authoring.md) |
| Проверить готовность релиза | [Направление проекта](../PROJECT_DIRECTION.md), [условия выпуска](RELEASE_SCOPE.md) |

## Где хранить новое знание

- Владельцев исходников, потребителей и ближайшие тесты меняйте в
  `config/code-owners.json`; `docs/PROJECT_MAP.md` генерирует `tools/locate.py`.
- Стабильный контракт обновляйте у его подсистемы. Перед созданием документа
  проверьте, нет ли уже описания той же границы.
- Повторяемую регрессию сохраняйте в тесте. Результат конкретного билда,
  trace, capture или benchmark приложите к PR; бинарные артефакты и retail
  данные храните вне Git.
- После перемещения файла обновляйте ссылки и код упаковки. Из корня
  выполните `python tools/locate.py --check` и `python tools/check_docs.py`.
