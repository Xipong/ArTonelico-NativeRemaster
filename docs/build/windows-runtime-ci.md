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

Публичный [Windows source compile](../../.github/workflows/windows-source-compile.yml) собирает production-модули рендера и меню без retail-данных и исполняет тест времени жизни RPK-дескрипторов. CI запускает четыре независимых syntax-only compiler process; локально по умолчанию используется один процесс. Для локального повторения на Windows укажите один каталог SDK.

```powershell
python -B tools/check_windows_source.py --sdk "$env:TEMP/at1-source-compiler" --jobs 4
python -B tests/resources/test_installed_rpk_mount.py "$env:TEMP/at1-source-compiler"
```

```sh
python -B tools/native_sources.py --check
python -m unittest discover -s tests/build_tools -p test_ci_windows_runtime.py
python -m unittest discover -s tests/build_tools -p test_ci_vulkan_runtime.py
```

**Native runtime components** выбирает объём проверки по событию:

| Событие | Что запускается |
|---|---|
| PR только с Markdown | [Repository hygiene](../../.github/workflows/repository-hygiene.yml): ссылки, anchors и правила offline shader architecture; runtime jobs пропускаются |
| PR с кодом | `components`, `editor-acceptance`, пять source-only shards, шесть native AOT smoke shards с общей source-bound translation, boundaries smoke и шесть GPU smoke shards с общей source-bound подготовкой SDK: все проверки обязательны через прежние gates |
| Ручной Run workflow | Полный runtime gate, включая расширенные CPU/AOT shards, подготовку renderer SDK, save, GPU и проверки Qmap/motion/effects |
| Push в main по путям подготовки renderer | Подготовка кэшей зависимостей; полный PR gate не повторяется |

Точный состав проверок и условия выполнения находятся в [workflow](../../.github/workflows/rendering-components.yml). Для полного прогона на нужной ревизии запустите workflow вручную. Не считайте skipped jobs успешной приёмкой и не выводите прохождение PLAYER из результата отдельных fixtures.

Для регрессий графики применяйте [компонентные проверки](../testing/portable-validation.md) и целевые A/B, а для пользовательских действий — [реальный PLAYER](../testing/native-player-baseline.md) с изолированной установкой. [Сквозные проверки мыши](../testing/mouse-player-e2e.md) различают SDL, AOT, GPU и системные границы.

[Локальная сборка](../../SOURCE-BUILD.md) · [Упаковка](portable-package.md)
