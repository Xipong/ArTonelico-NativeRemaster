# Инструменты сборки, импорта и AOT

Все команды выполняются из корня checkout. Основные входы:

| Задача | Инструмент |
|---|---|
| Владельцы, потребители, тесты | [`locate.py`](locate.py) |
| Границы и удалённые пути репозитория | [`audit_repository.py`](audit_repository.py) |
| Windows PLAYER | [`build_windows.py`](build_windows.py) |
| Локальный EE translator | [`build_local_translator.py`](build_local_translator.py) |
| SDK графического HAL | [`build_vulkan_hal.py`](build_vulkan_hal.py) |
| Vulkan runtime для Linux CI | [`ci_vulkan_runtime.py`](ci_vulkan_runtime.py) |
| SOURCE/PLAYER архивы | [`package_port.py`](package_port.py) |
| Импорт установленных компонентов | [`build_component_data.py`](build_component_data.py) |

## Изменение pipeline

`NATIVE_TRANSFORMS` в `build_windows.py` определяет порядок инструментирования.
Меняй соответствующий `instrument_*` и исходный binding, затем проверяй
композицию с соседними преобразованиями. Не правь generated AOT и не ослабляй
проверку ELF/body hashes, чтобы новая правка прошла на другом исходнике.

`native_sources.py` задаёт канонические исходники; `build_workspace.py` —
владение кэшем. Ключ кэша должен учитывать реальные входы. Изменённый исходник
или флаг инвалидирует затронутую работу, а старый готовый EXE не заменяет сборку.
Новый код не должен искать SDK, данные или исходники в личном домашнем каталоге
автора. Используй явные параметры и документированные переменные окружения.

При удалении инструмента проверь CLI-потребителей, импорты, CI, packaging и
тесты. При перемещении документа обнови `package_port.py`, чтобы SOURCE/PLAYER
получали тот же канонический текст. Отчёт отдельного запуска сохраняй вне Git.

## Проверки

Точечные проверки инструментов — [`tests/build_tools/`](../tests/build_tools/)
и соответствующие корневые `tests/test_*.py`. При правке экспорта используй
реальные сборщики архивов в fixtures: проверяй содержимое, пути и отказ от
чужих ресурсов. После изменения маршрутов выполни
`python tools/locate.py --write-map`, `python tools/locate.py --check`,
`python tools/audit_repository.py` и `python tools/check_docs.py`.
