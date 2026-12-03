# Ar tonelico Native Remaster

Нативная Windows x64-версия **Ar tonelico: Melody of Elemia** на основе
японской retail-версии `SLPS-25604`. Единственный игровой executable —
**`ArTonelico.exe`**, со встроенной проверкой запуска, SDL2 и Vulkan.

## Запуск

Распакуйте целую папку PLAYER и откройте `ArTonelico.exe`. Рядом нужен полный
`game-data/`: `boot.elf`, `disc.at1layout` и перечисленные в индексе компоненты.
ISO и `disc.at1pak` — входы [одноразового импорта](docs/content/resources/component-data-format.md).
Во время игры читаются установленные файлы.

Настройки находятся в **Options → PC Settings** на титульном экране и
**System → PC Settings** в игре. Японский язык выбран по умолчанию;
`--language ru-opening` включает установленную частичную русскую локализацию.
HD-арт и музыкальный пак необязательны. Русские надписи подключаются отдельно
от пользовательского HD-пака.

```powershell
.\ArTonelico.exe
.\ArTonelico.exe --language ru-opening
.\ArTonelico.exe --profile desktop-qhd --render-percent 100
```

[Руководство игрока](docs/player/README.md) · [Установка под Proton](docs/player/steam-deck.md)

## Работа с репозиторием

| Задача | Начальная точка |
|---|---|
| Найти владельца, адаптер и ближайший тест | [AGENTS.md](AGENTS.md), `python tools/locate.py QUERY` |
| Понять текущие подсистемы | [Карта кода](docs/PROJECT_MAP.md) и [контракт исполнения](docs/build/native-only-pipeline.md) |
| Собрать Windows PLAYER | [SOURCE-BUILD.md](SOURCE-BUILD.md) |
| Проверить компонент, AOT или изображение | [Маршруты проверки](docs/testing/portable-validation.md) |
| Подготовить SOURCE или PLAYER | [Упаковка](docs/build/portable-package.md) |
| Изменить текст, HUD, арт или звук | [Каталог документации](docs/README.md) |

## Архитектура

Игровая логика исполняется подготовленными EE AOT-модулями и нативными
операциями. VU0 сохраняет AOT и интерпретатор для вычислений игровой логики;
HiP-геометрия и анимация используют постоянные ресурсы сцены и GPU-шейдеры.
Компиляции EE/VU во время игры нет.

Source adapters передают типизированные World/Screen draws, изображения,
материалы и поверхности одному нативному Vulkan renderer. Обычные World-материалы
используют аппаратные blending/depth и GPU-generated indirect draw lists
на поддерживающих их устройствах. Эффекты с реальным чтением destination
сохраняют явные упорядоченные зависимости. Исходные и промежуточные кадры
удерживают одни ресурсы; частота показа не меняет темп симуляции.
[Графическое владение](docs/rendering/native-render-ownership.md) описывает
границы и оставшийся исходный ABI.

## Исходники и данные

`native/` содержит адаптеры игры и native HAL; `upstream/runtime/` —
поддерживаемые runtime, host, engine и AOT-инструменты. Несмотря на имя
каталога, это рабочие исходники проекта. `tools/`, `tests/` и `config/`
содержат инструменты, проверки и канонические профили.

Полный Git checkout включает небольшие игровые и локализационные ресурсы
из перечня `game-data/README.md` в Git checkout. Полного набора компонентов,
внешнего HD-пака и пользовательских сохранений в Git нет. Для передачи
исходников без игры используйте [contributor SOURCE](docs/build/portable-package.md#contributor-source-без-игры):
он исключает retail ELF, generated game C++ и готовые игровые/переводные паки.
GitHub Source code ZIP/tar.gz повторяет состав Git checkout.

[Направление проекта](PROJECT_DIRECTION.md) · [Условия релиза](docs/RELEASE_SCOPE.md) ·
[Лицензии и происхождение](NOTICES.md)
