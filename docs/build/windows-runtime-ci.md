# Windows runtime CI

В приватном репозитории запустите **Private Windows runtime artifact** из
GitHub Actions. Укажите точный commit SHA с этим workflow.

| Параметр | Значение |
|---|---|
| `source_sha` | 40 символов проверенного коммита |
| `build_jobs` | Явный параллелизм или автоматический выбор по CPU/RAM |
| `cold_build` | Пересборка объектов с сохранением скачанных SDK |
| `link_optimization` | `off` или `thin` |

[Workflow](../../.github/workflows/windows-runtime.yml) закрепляет runner,
инструменты и Actions. [Драйвер](../../tools/ci_windows_runtime.py) сверяет
SDK, notices и точный retail ELF, выполняет полный
[граф native stages](native-only-pipeline.md) и собирает Windows executable.
SDK и compiler workspace кэшируются отдельно. Translator и player используют
разные build-каталоги. `build-receipt.json` и summary содержат исходный SHA,
оптимизацию, jobs, cache hits и время этапов.
Кэш AOT учитывает общие инструменты генерации, конфигурацию и зависимости
каждого преобразования. Правка отдельной утилиты анализа логов его не
сбрасывает. Правка обработчика заставляет пересчитать его этап и только те
последующие этапы, которые действительно получили другой вход.

## Результат

`runtime-windows-<SHA>` хранится семь дней и содержит `ArTonelico.exe`,
SDL/compiler DLL, notices и receipt. Workflow выполняет `--help`, проверку
PE dependencies, канонические исходники и fixtures подготовки подписей.
Retail caption consumer требует свой частный каталог.
Соберите [полный PLAYER](portable-package.md#player) с matching игровыми
компонентами, `assets/fonts`, настройками и нужной локализацией. Проверьте
игру, GPU, звук и ввод на этом EXE по [маршруту PLAYER](../testing/native-player-baseline.md).

Notices получают из закреплённых SDK, Cargo и exact upstream commit с
проверенным SHA-256 по [legal inventory](../../tools/ci_vulkan_legal_pins.json).

## Проверка правок CI

Публичный [Windows source compile](../../.github/workflows/windows-source-compile.yml) собирает production-модули рендера и меню без retail-данных и исполняет тест времени жизни RPK-дескрипторов. Для локального повторения на Windows укажите один каталог SDK.

```powershell
python -B tools/check_windows_source.py --sdk "$env:TEMP/at1-source-compiler"
python -B tests/resources/test_installed_rpk_mount.py "$env:TEMP/at1-source-compiler"
```

```sh
python -B tools/native_sources.py --check
python -m unittest discover -s tests/build_tools -p test_ci_windows_runtime.py
python -m unittest discover -s tests/build_tools -p test_ci_vulkan_runtime.py
```

**Native runtime components** отдельно проверяет CPU, source-bound AOT,
реальный loader, Lavapipe, Vulkan 1.3/1.4, WSI, пиксели и синхронизацию.
Наборы World/motion покрывают batching, ограниченные capabilities, material
feedback, shader warmup и неизменяемые leases. Актуальные наборы и входы
описаны в [portable validation](../testing/portable-validation.md), а их
точный состав задан [workflow](../../.github/workflows/rendering-components.yml).

Обычный `native-aot` проверяет [архивный сервис](../../tests/resources/test_archive_service.py)
через реальные retail AOT-входы и [допуск encounter UI](../../tests/ui/test_encounter_publication.py)
с исходным ELF. Поэтому ошибки ожидания, восстановления, публикации ресурсов и
подготовки боя проверяются на каждом PR с кодом, включая путь с отключённым HUD.
Проверка фоновой подготовки архивов также входит в обязательный набор без игры.

Обычный `native-gpu` и shard `qmap-hd` запускают все 15 случаев
[Qmap-драйвера](../../tests/run_qmap_apron_vulkan.py): в том числе обычные
actor cel и dialogue пути, полный mixed-source motion, частицы, UV, depth и
framebuffer feedback. [Проверка драйвера CI](../../tests/build_tools/test_ci_vulkan_runtime.py)
исполняет настоящий shell-вызов обычного job с подменой GPU-границы, проверяет
состав запущенных случаев и передачу ошибки случая или Vulkan validation в
код завершения всего шага. Она входит в обязательный job `components`.

[Локальная сборка](../../SOURCE-BUILD.md) · [Упаковка](portable-package.md)
