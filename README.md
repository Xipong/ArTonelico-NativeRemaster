# Ar tonelico Native Remaster

Нативный порт **Ar tonelico: Melody of Elemia** для Windows x64 на основе
японской версии `SLPS-25604`. PLAYER использует SDL2 и Vulkan 1.3+.

## Запуск

Распакуйте PLAYER целиком. Подготовьте полный `game-data/` одноразовым импортом
своего диска и откройте `ArTonelico.exe`. Настройки доступны в **Options → PC
Settings** на титуле и **System → PC Settings** в игре. Японский язык включён
по умолчанию. Установленный русский пролог выбирается через `--language ru-opening`.

```powershell
.\ArTonelico.exe
.\ArTonelico.exe --profile desktop-qhd --render-percent 100
```

[Импорт данных](docs/content/resources/component-data-format.md) ·
[Руководство игрока](docs/player/README.md) · [Steam Deck и Proton](docs/player/steam-deck.md)

## Исходники

EE AOT и VU0 исполняют игру. Vulkan-рендерер использует собственные ресурсы сцены и выбирает визуальное время независимо от игрового тика. [Карта кода](docs/PROJECT_MAP.md) · [Нативный пайплайн](docs/build/native-only-pipeline.md)

[Сборка Windows](SOURCE-BUILD.md) · [Проверки компонентов](docs/testing/portable-validation.md) · [Документация](docs/README.md)

В checkout входит часть [игровых данных](game-data/README.md). Для передачи исходников без retail ELF, generated C++ и игровых пакетов соберите [Contributor SOURCE](docs/build/portable-package.md#contributor-source-без-игры).

[Направление проекта](PROJECT_DIRECTION.md) · [Условия выпуска](docs/RELEASE_SCOPE.md) ·
[Лицензии](NOTICES.md)

## Shared runtime access

The engine is pinned to a private `Xipong/PS2NativeRuntime` Git submodule. Owners and authorized collaborators can initialize it with `git submodule update --init`; source builds require repository access. A prebuilt PLAYER does not require GitHub access.

CI checks out the parent repository with its normal workflow token, then fetches only the pinned runtime commit using `PS2_RUNTIME_READ_TOKEN`. Configure that Actions secret with a fine-grained GitHub credential restricted to `Xipong/PS2NativeRuntime` and repository Contents: read. No credentials are persisted or passed to the build. Fork PRs do not get this secret and cannot run private-runtime checks. Never publish source bundles containing the private runtime from a public repository.
