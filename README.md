# Ar tonelico Native Remaster

Нативная Windows x64-сборка **Ar tonelico: Melody of Elemia** на основе японской retail-версии `SLPS-25604`.

Текущая ветка поддерживает один профиль: **`ArTonelico.exe` со встроенным запуском, SDL2 и собственным WGPU-рендерером**. Все готовые native-преобразования включаются при каждой сборке. Настройки находятся в игровом окне: **Options → PC Settings** на титульном экране и **System → PC Settings** во время игры.

## Запуск

Распакуйте целую папку PLAYER и откройте `ArTonelico.exe`. Рядом необходим полный каталог `game-data/`: `boot.elf`, `disc.at1layout` и перечисленные в индексе компоненты. ISO и `disc.at1pak` служат входами [одноразового импорта](docs/content/resources/component-data-format.md); при игре читаются установленные файлы.

По умолчанию выбран японский язык. `--language ru-opening` подключает установленные пакеты русского пролога и базового интерфейса. Это частичный перевод. HD-арт и музыкальный пак необязательны. Русские надписи DDS подключаются отдельно от HD-арта. В обычной установке ключ `--no-hd` использует исходный арт на один запуск, не отключая русские надписи и не переписывая настройки.

```powershell
.\ArTonelico.exe
.\ArTonelico.exe --language ru-opening
.\ArTonelico.exe --profile desktop-qhd --render-percent 100
```

[Руководство игрока](README-launcher.md) описывает настройки, папки данных, необязательные пакеты и диагностику.

## Как устроен порт

`ArTonelico.exe` исполняет статически перекомпилированную логику японской игры, нативные игровые операции и один WGPU-рендерер. EE и поддержанные VU-программы компилируются до запуска, а для оставшихся VU-программ используется интерпретатор. Компилятора во время игры нет. Частота показа не меняет темп симуляции. Поддержанные слои сцены и UI рисуются в разрешении окна; остальные используют GS-операции того же рендерера. [16:9](docs/rendering/widescreen/native-widescreen.md) расширяет геометрию там, где это поддерживает сцена, а не растягивает изображение.

Для работы с кодом начни с [AGENTS.md](AGENTS.md) и [карты владельцев](docs/PROJECT_MAP.md). Порядок обязательных преобразований задаёт `NATIVE_TRANSFORMS` в `tools/build_windows.py`. [Сборка Windows](SOURCE-BUILD.md) · [Упаковка SOURCE/PLAYER](docs/build/portable-package.md).

## Исходники и данные

В основном репозитории находятся игровые адаптеры `native/`, инструменты `tools/`, документация и локализация. Две части подключаются по точному коммиту через Git submodules:

- `upstream/runtime/` — движок, платформенный рантайм и перекомпиляторы. [Репозиторий рантайма](https://github.com/Xipong/ArTonelico-NativeRuntime)
- `tests/` — интеграционные и компонентные проверки порта. [Репозиторий проверок](https://github.com/Xipong/ArTonelico-NativeValidation)

Новый checkout для разработки:

```sh
git clone --recurse-submodules https://github.com/Xipong/ArTonelico-NativeRemaster.git
```

В существующем checkout после обновления основной ветки:

```sh
git submodule update --init --recursive
```

В полном Git checkout есть небольшие игровые и локализационные ресурсы. Их перечень находится в `game-data/README.md`.

Для работы без игры используйте [contributor SOURCE](docs/build/portable-package.md#contributor-source-без-игры), а не GitHub Source code (ZIP/tar.gz) и не полный Git checkout: в них остаются исторические игровые файлы. Contributor SOURCE содержит порт, инструменты, тесты и редактируемые исходники, но не retail ELF, сгенерированный игровой C++ и готовые игровые/переводные паки. Предыдущие релизы относятся к своим commit/tag; их результаты не являются проверкой этой ветки.

## Разработка и авторские материалы

- [Карта проекта: владельцы кода, сборка и проверки](docs/PROJECT_MAP.md)
- [Повторяемые проверки компонентов](docs/testing/portable-validation.md)
- [Редактирование диалогов](localization/EDITABLE_DIALOGUE.md) и [раскладки HUD](docs/ui/ui-authoring.md)
- [HD-арты](docs/content/textures/hd-art-authoring.md)
- [Музыкальные паки](docs/audio/authoring/music-pack-source-authoring.md)
- [Нативные заголовки](docs/localization/native-texture-labels.md) и [боевые подписи](docs/localization/native-battle-captions.md)
- [Направление проекта](PROJECT_DIRECTION.md), [история изменений](CHANGELOG.md)

Исторические отчёты сохраняют результаты своих ревизий. Актуальные команды сборки и поставки приведены в руководствах выше.
