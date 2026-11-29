# Привязка Windows runtime к исходникам

Сборка и экспорт используют **один** `upstream/runtime`, включая его GS. Отдельного `upstream/gs` в текущем профиле нет. Для checkout с незакоммиченными правками создай новый снимок вне этого поддерева:

```sh
python3 tools/source_tree_binding.py snapshot --root upstream/runtime --output "$out/runtime.json"
python3 tools/source_tree_binding.py check --root upstream/runtime --binding "$out/runtime.json"
```

`$out` — подготовленный каталог; `snapshot` не перезаписывает результат и не меняет Git index. `check` только читает. Python API: `capture(root)` и `validate(root, snapshot_or_path)` в [`source_tree_binding.py`](../../tools/source_tree_binding.py).

`at1-source-tree-v1` связывает `base_revision` (полный Git HEAD рантайма), `root_prefix`, `files` (относительные POSIX-пути → SHA-256 всех файлов) и `diff_sha256` (ограниченный поддеревом binary diff без распознавания переименований). Для потребителя `source_files` — полный проверенный набор, включая уже закоммиченные адаптеры. `modified_files` содержит только изменения. `manifest_sha256` идентифицирует канонический JSON. В checkout с submodule `root_prefix` пуст, а основной репозиторий фиксирует ревизию рантайма отдельным указателем.

Снимок включает tracked и nonignored untracked обычные файлы. Отсутствующие, изменённые, лишние, нештатные типы, symlink, submodule, скрытые флаги индекса, конфликтующие записи и смена входов во время чтения отклоняются. Удаление/перемещение существующего runtime-файла требует **новой зафиксированной базы**, а не ручного удаления записи из снимка. Не перепривязывай уже выпущенный бинарник редактированием его квитанции.

Проверка: `python3 -m unittest discover -s tests/build_tools -p test_source_tree_binding.py`. [Сборка](../../SOURCE-BUILD.md) · [Экспорт](portable-package.md).
