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

## Лаунчер альфы

Если рядом с `ArTonelico.exe` есть **`Elemia.exe`**, откройте его для выбора языка и независимого обновления движка и лаунчера. Для игры сеть не нужна. Прямой запуск PLAYER по-прежнему работает. [Установка и сборка Elemia](launcher/UPDATES.md).

## Исходники

EE AOT и VU0 исполняют игру. Vulkan-рендерер использует собственные ресурсы сцены и выбирает визуальное время независимо от игрового тика. [Карта кода](docs/PROJECT_MAP.md) · [Нативный пайплайн](docs/build/native-only-pipeline.md)

[Сборка Windows](SOURCE-BUILD.md) · [Проверки компонентов](docs/testing/portable-validation.md) · [Документация](docs/README.md)

В checkout входит часть [игровых данных](game-data/README.md). Для передачи исходников без retail ELF, generated C++ и игровых пакетов соберите [Contributor SOURCE](docs/build/portable-package.md#contributor-source-без-игры).

[Направление проекта](PROJECT_DIRECTION.md) · [Условия выпуска](docs/RELEASE_SCOPE.md) ·
[Лицензии](NOTICES.md)

## Сборка с TKTE

Для [сборки из исходников](SOURCE-BUILD.md) нужен открытый движок [TurboKurwaTwinEngine](https://github.com/Xipong/TurboKurwaTwinEngine) (TKTE). Из корня проекта выполните:

```sh
git submodule sync -- upstream/runtime/core
git submodule update --init -- upstream/runtime/core
```

Git и CI используют одну и ту же закреплённую версию движка. Личный токен не нужен. Для запуска готового PLAYER этот шаг можно пропустить.
