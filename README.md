# Ar tonelico Native Remaster

Нативная Windows x64-сборка **Ar tonelico: Melody of Elemia** на основе японской retail-версии `SLPS-25604`.

Текущая ветка поддерживает один профиль: **`ArTonelico.exe` со встроенным запуском, SDL2 и собственным WGPU-рендерером**. Все готовые native-преобразования включаются при каждой сборке. Настройки находятся в игровом окне: **Options → PC Settings** на титульном экране и **System → PC Settings** во время игры.

## Запуск

Распакуйте целую папку PLAYER и откройте `ArTonelico.exe`. Рядом необходим полный каталог `game-data/`: `boot.elf`, `disc.at1layout` и перечисленные в индексе компоненты. ISO и `disc.at1pak` служат входами [одноразового импорта](docs/content/resources/component-data-format.md); при игре читаются установленные файлы.

По умолчанию выбран японский язык. `--language ru-opening` подключает установленные пакеты русского пролога и базового интерфейса. Это частичный перевод. Подготовленные HD-арты, редактируемые подписи и музыкальный пак подключаются, когда их файлы установлены и выбран соответствующий пользовательский режим.

```powershell
.\ArTonelico.exe
.\ArTonelico.exe --language ru-opening
.\ArTonelico.exe --profile desktop-qhd --render-percent 100
```

[Руководство игрока](README-launcher.md) описывает настройки, папки данных, необязательные пакеты и диагностику.

## Как устроен порт

`ArTonelico.exe` исполняет статически перекомпилированную логику японской игры, нативные игровые операции и один WGPU-рендерер. Частота показа не меняет темп симуляции. Поддержанные слои сцены и UI рисуются в разрешении окна; остальные используют GS-операции того же рендерера. [16:9](docs/rendering/widescreen/native-widescreen.md) расширяет геометрию там, где это поддерживает сцена, а не растягивает изображение.

Для изменения поведения начни с [карты владельцев и проверок](docs/PROJECT_MAP.md). Порядок обязательных преобразований задаёт `NATIVE_TRANSFORMS` в `tools/build_windows.py`. [Сборка Windows](SOURCE-BUILD.md) · [Упаковка SOURCE/PLAYER](docs/build/portable-package.md).

## Исходники и данные

`native/`, `src/`, `tools/`, `tests/` и `upstream/runtime/` содержат код, инструменты и проверки. В полном Git checkout также есть небольшие игровые и локализационные ресурсы; их перечень приведён там в `game-data/README.md`. Полного каталога игровых компонентов, внешнего HD-пака и пользовательских сохранений в Git нет.

Для работы без игры используйте [contributor SOURCE](docs/build/portable-package.md#contributor-source-без-игры), а не GitHub Source code (ZIP/tar.gz) и не полный Git checkout: в них остаются исторические игровые файлы. Contributor SOURCE содержит порт, инструменты, тесты и редактируемые исходники, но не retail ELF, сгенерированный игровой C++ и готовые игровые/переводные паки. Предыдущие релизы относятся к своим commit/tag; их результаты не являются проверкой этой ветки.

## Разработка и авторские материалы

- [Карта проекта: владельцы кода, сборка и проверки](docs/PROJECT_MAP.md)
- [Повторяемые проверки компонентов](docs/testing/portable-validation.md)
- [Редактирование диалогов](localization/EDITABLE_DIALOGUE.md)
- [HD-арты](docs/content/textures/hd-art-authoring.md)
- [Музыкальные паки](docs/audio/authoring/music-pack-source-authoring.md)
- [Нативные заголовки](docs/localization/native-texture-labels.md) и [боевые подписи](docs/localization/native-battle-captions.md)
- [Направление проекта](PROJECT_DIRECTION.md), [история изменений](CHANGELOG.md), [технический журнал](MODLOG.md)

Исторические отчёты сохраняют результаты своих ревизий. Актуальные команды сборки и поставки приведены в руководствах выше.
