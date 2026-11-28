# Выгрузить выбранные ресурсы для исследования

Этот маршрут Linux/WSL создаёт обычные редактируемые файлы из **извлечённого `RPK.BIN`**, а не из ZIP, ISO или установленного split-каталога. Он не собирает диск обратно и сам по себе не подключает результаты к игре. Для изменения выбранного нативного пакета используйте [редактирование с перепривязкой](native-resource-manifests.md).

```sh
python tools/artonelico_resources.py asset-catalog --root reference-disc \
  --profile config/native-resource-profile.json --prefix res/TIM/font/ --out catalog.json
python tools/asset_preflight.py --catalog catalog.json --prefix res/TIM/font/
python tools/asset_directory.py --source reference-disc/RPK.BIN --catalog catalog.json \
  --asset-id "at1:ID_FROM_CATALOG" --output pc-assets
python tools/asset_workspace_audit.py --workspace pc-assets --catalog catalog.json
python tools/asset_workspace_inspection.py --workspace pc-assets --catalog catalog.json
```

Подставьте реальный `at1:` ID; для нескольких ресурсов повторите `--asset-id`. `--root` указывает на извлечённый диск с ровно одним serial-именованным ELF (`SLPS_256.04`) и файлом `RPK.BIN`; профиль раскрывает вложенные FP. Preflight выбирает по буквальному префиксу логического имени **или** списку ID (до 4096); команда проверяет метаданные, не открывает RPK. Изучите `metadata_selection_valid` и причины отказа, не только код завершения. Для планирования в Windows CMD доступно `py tools\asset_preflight.py --catalog - --prefix res/TIM/font/ < catalog.json` (до 8 МиБ); это не Windows-импорт.

[`asset_directory.py`](../../../tools/asset_directory.py) проверяет encoded/decoded хеши, скопирует identity или распакует LZR один раз. Имена сохраняют иерархию (`assets/fpack/font.fp/res/TIM/font/...`); опасные пути, коллизии без учёта регистра, неизвестные кодеки и целые контейнеры отклоняются. Поместите вывод в существующую родительскую папку под **новым** именем. Незавершённый скрытый stage оставляют для ручного разбора. EVD остаётся EVD, TIM2 — TIM2: расширение не определяет формат и не разрешает запуск.

Для аудита `DirectorySnapshot` сверяет `workspace.json` с предоставленным исходным каталогом и один раз фиксирует доступные выбранные файлы (64 МиБ на файл, 128 МиБ суммарно). Можно изменять длину. Отсутствующий файл — пропуск, а не пустой ресурс; новые имена не добавляют ID. Audit показывает размер и digest относительно оригинала. Inspection распознаёт TIM2 по magic и проверяет заголовки, не пиксели, альфу, игровую реализацию или безопасность правки. Читайте статус **каждой** строки даже при exit 0. Не публикуйте каталоги и извлечённые данные.

Проверки без диска: [preflight](../../../tests/resources/test_asset_preflight.py), [импорт и отказ при подмене](../../../tests/resources/test_asset_directory.py), [аудит](../../../tests/resources/test_asset_workspace_audit.py), [инспекция](../../../tests/resources/test_asset_workspace_inspection.py).
