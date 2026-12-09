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

| Задача | Документ |
|---|---|
| Найти владельца, адаптер и тест | [Карта кода](docs/PROJECT_MAP.md) |
| Собрать Windows PLAYER | [Сборка](SOURCE-BUILD.md) |
| Проверить исходники, AOT и пиксели | [Проверки компонентов](docs/testing/portable-validation.md) |
| Прогнать игровой маршрут | [QA PLAYER](docs/testing/native-player-baseline.md) |
| Экспортировать исходники или игру | [SOURCE и PLAYER](docs/build/portable-package.md) |
| Править интерфейс, локализацию, арт или звук | [Документация](docs/README.md) |

EE AOT и VU0 исполняют игровую логику. Типизированная сцена удерживает
геометрию, материалы и изображения в Vulkan. Рендерер выбирает визуальное
время независимо от игрового тика. [Пайплайн](docs/build/native-only-pipeline.md) ·
[Владельцы графики](docs/rendering/native-render-ownership.md).

Git checkout содержит часть ресурсов из [перечня](game-data/README.md).
Для передачи исходников без retail ELF, generated C++ и игровых/переводных
паков экспортируйте [Contributor SOURCE](docs/build/portable-package.md#contributor-source-без-игры).

[Направление проекта](PROJECT_DIRECTION.md) · [Условия выпуска](docs/RELEASE_SCOPE.md) ·
[Лицензии](NOTICES.md)
