# Windows runtime CI

Workflow `.github/workflows/windows-runtime.yml` из Git checkout
запускается вручную как **Private Windows runtime artifact**. Он принимает
точный 40-символьный commit SHA; ветки и плавающие теги не принимаются.
Job разрешён только в приватном репозитории и имеет `contents: read`.
В публичном репозитории этот job пропускается.

## Входы и кэш

| Параметр workflow | Назначение |
|---|---|
| `source_sha` | Неизменяемый исходный commit |
| `build_jobs` | Явный параллелизм; пустое значение выбирает доступные CPU и память |
| `cold_build` | Пересобрать объекты, сохранив скачанные SDK |
| `link_optimization` | `off` или `thin`; полный native profile сохраняется |

Канонические версии runner, Python, Rust и Actions находятся в workflow.
SDK releases, SHA-256 и последовательность сборки задаёт
[ci_windows_runtime.py](../../tools/ci_windows_runtime.py), HAL зависимости —
[native/hal/Cargo.lock](../../native/hal/Cargo.lock). Не копируйте таблицу
версий в новый документ: при изменении pin обновляйте источник и его проверки.

SDK/notices и compiler workspace используют разные кэши. Workspace сохраняет
постоянные пути исходников, объектные файлы и Ninja dependencies между
совместимыми ревизиями. Translator и player имеют отдельные build-каталоги.
Текущий checkout синхронизируется до компиляции; старый объект используется
только по проверенной зависимости. Workflow summary и `build-receipt.json`
показывают исходный SHA, оптимизацию, jobs, cache hits и длительности этапов.

CI выполняет тот же полный
[порядок native-преобразований](native-only-pipeline.md), что локальная сборка.
Retail ELF проверяется по точному hash. Набор обязательных stages не зависит
от того, какие objects удалось повторно использовать.

## Результат и границы проверки

Artifact `runtime-windows-<SHA>` хранится семь дней и содержит
`ArTonelico.exe`, SDL/compiler DLLs, notices и build receipt. Это runtime bundle;
для [полного PLAYER](portable-package.md#player) нужны matching игровые
компоненты, assets, конфигурация и выбранная локализация. ELF, generated game
C++, пользовательские сохранения и игровые ресурсы в artifact не включаются.
Upload выполняется только после успешной проверки закрытого состава bundle.

Проверяются настоящий Windows `--help`, PE dependency closure, канонические
исходники и fixtures подготовки подписей. Retail caption consumer пропускается
без его частного каталога. Игра, GPU-изображение, звук и полный installed-data/
input маршрут этим workflow не проверяются. Их результат фиксируется отдельно
на том же executable по [маршруту PLAYER](../testing/native-player-baseline.md).

Notices берутся из закреплённых SDK и проверенных Cargo archives. Git-зависимости
содержат полный commit SHA в Cargo.lock; metadata пакета и тексты лицензий
сверяются с отдельными SHA-256 в том же legal inventory. Для
недостающего legal-файла допускается только exact upstream commit из
проверенного crate и SHA-256 inventory
[ci_vulkan_legal_pins.json](../../tools/ci_vulkan_legal_pins.json). Ошибка источника
или лицензии не заменяется пустым notice.

## Проверка изменения workflow

Публичный workflow
[`rendering-components.yml`](../../.github/workflows/rendering-components.yml)
проверяет GPU-контракты отдельно от Windows runtime artifact. Его
Linux GPU runtime проходит отдельную проверку настоящего loader и Lavapipe
на Vulkan 1.4, чтобы проверить как современный путь, так и базовый Vulkan 1.3
с отключёнными дополнительными возможностями; подготовка и локальные команды описаны в
[portable validation](../testing/portable-validation.md).
Вместе с SDK собирается и проверяется по хешу Rust test executable.
GPU smoke запускает его с `--include-ignored`: проверяются реальное создание
pipeline без maintenance5, обычный WSI без maintenance1 и путь с расширением.
Этот же executable передаётся GPU shards без повторной сборки Rust.
Resource/X11 smoke повторяет fixture в 20 независимых процессах и останавливается
при первой ошибке; это отдельная проверка стабильности очереди и WSI.
Обычный World-набор и полная группа motion-prefix запускают `native-pc-batching`
через канонический `run_native_motion_prefix_vulkan.py`: общие страницы
материалов, сохранение исходного порядка и удерживаемые выборки после
замены ресурсов сравниваются с независимым RGBA/D32-эталоном на Vulkan.
World-набор также выполняет упорядоченный поток с переходом между страницами.
В обоих наборах включены Khronos validation и проверка синхронизации.
`native-map-interlock` сравнивает цвет, целочисленную и аппаратную глубину
упорядоченного map-прохода, включая проход без цветовых вложений и переход
к compute-подготовке следующей группы. `run_native_hw_z_vulkan.py --field`
сравнивает все три плоскости field-сцены при общей и раздельной записи для
текстурированных материалов, разных AREF и разреженного покрытия.
Повторные удерживаемые выборки обязаны обходиться без новых descriptor sets.
Сценарии `native-pc-limited-storage`, `native-pc-no-dynamic-storage` и
`native-pc-no-indirect` уменьшают доступные возможности и проверяют цвет/глубину
обычной отрисовки. `native-pc-indirect-minimum` проверяет ту же сцену на нижней
границе лимитов ускоренного пути; отсутствие непрямых команд и их использование
при достаточных возможностях проверяются отдельно.
Проверки `native-draw-frame` и `native-draw-sample` сопоставляют сводку полного
целого или дробного игрового времени с заданными объектами, перехваченными
вызовами HAL, прочитанными командами GPU и независимым эталоном пикселей.
Обе проверки включают кадр из нескольких отправок. World-набор также сравнивает
цвет и глубину удерживаемых поз и проверяет прогрев pipeline, повторную
попытку после отказа HAL и вывод диагностики на Vulkan. Обычная проверка
native boundaries запускает управление дисплеем, доставку present ACK и
[проверку PCM на границе цикла](../../tests/audio/test_native_lossless_music.py)
с синтетическими дорожками. Обычный компонентный CPU-набор также запускает
[проверку жизненного цикла боя](../../tests/input/test_native_battle_initiative.py):
пустая очередь, удалённая цель навыка, устаревший план и переполнение при
прерывании. Эта часть не требует приватного ELF/AOT; сравнение с retail
остаётся отдельным тестом с соответствующими входами.

Компонентный CPU-набор проверяет `VisualClock`, числовую историю владельцев,
исходные скелетные кривые и состояние эффектов. Обычный runtime-набор
проверяет точные события lifetime и журнал независимого визуального вывода.
GPU-набор `test_visual_scene.py` проверяет выходные цели и их leases;
проверки старых пар законченных сцен удалены.

Шард `presentation-ack` исполняет единый `present_visual` через штатный код
с подставным HAL. Он проверяет обычный submission budget, повтор после
acquire, квитанции источника, фактически показанную камеру и освобождение
выходных целей по completion. Проверка 70/170 Гц, пауз, смены эпохи и resize
исполняет тот же путь. Отдельных кредитов для промежуточных кадров нет.

```sh
python -m unittest discover -s tests/build_tools -p test_ci_windows_runtime.py
```

[Локальная сборка](../../SOURCE-BUILD.md) · [Упаковка](portable-package.md)
