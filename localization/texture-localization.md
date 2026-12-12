# Локализация рисованного текста

Для обычных надписей меню, результатов и других виджетов сначала найдите действующего владельца: [нативные подписи](../docs/localization/native-texture-labels.md), [боевой текст](../docs/localization/native-battle-captions.md), [UI](../docs/ui/ui-authoring.md). DDS нужен для текста, который действительно является частью рисунка, например иллюстрации или логотипа. Не создавайте вторую замену уже нативной подписи.

## Авторинг DDS

1. Получите исходные TIM2 из своего японского retail через [extract_texture_localization.py](../tools/extract_texture_localization.py). Привязка — конкретная исходная запись, прямоугольник, палитра и наблюдаемый draw, не номер события или имя файла.
2. Отредактируйте рецепт в [редакторе надписей](../docs/localization/editing-texture-labels.md). Сохраняйте исходную композицию, читаемость, цвет и alpha; сокращение должно сохранять смысл. Для авторинга нужен явно выбранный шрифт.
3. [build_texture_localization.py](../tools/build_texture_localization.py) получает исходники, рецепт и native key witness. Результат собирается в новый каталог.

```bash
python tools/build_texture_localization.py \
  --source-dir "$SOURCE" --recipes "$RECIPES" \
  --key-witness "$WITNESS" --font "$FONT" --output "$OUT"
```

В установку включается только `delivery/` с манифестом и перечисленными DDS. Исходные картинки, шрифты авторинга, промежуточные exports и proofs остаются вне Git.

## Идентичность и проверка

Ключ берётся из фактической нативной интерпретации индексов, формата хранения и CLUT. Для high-index T4HL/T4HH и T8H нельзя просто изменить суффикс DDS: content hash может отличаться. Подкоманда `variants` строит ключи через исходный upload/key witness, проверяя поддержанное индексное семейство. Неподдержанные CLUT, регионы и mips не угадываются. CT24 и high-index planes имеют разные битовые области: пересечение адресов само по себе не доказывает изменение содержимого.

[Нативные подписи](../docs/localization/native-texture-labels.md#compile-and-use) позволяют исключить все DDS-варианты листов, которые уже обслуживаются нативным текстом. Для оставшихся рисунков проверьте реальное появление на экране, границы, UV, tint, alpha и читаемость на соседних кадрах. Сборка DDS, CPU readback или совпадение key не доказывают игровое покрытие. Покрытие фиксируется по реально проверенным сценам, а не количеству атласов.

[Проверки авторинга](../tests/test_texture_authoring.py), [ключей](../tests/texture_localization_key_cpu.cpp), [упаковки](../tests/rendering/textures/test_texture_localization_package.py), [маршрут PLAYER](../docs/testing/native-player-baseline.md).

[Исторический отчёт по V16k/V16m](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/cf2dbaf230baffb4a1664f6286781c6a0fc1c05d/localization/texture-localization.md) сохраняет исходные 15 атласов, 42 ключа, результаты проверки «Справки» и старые команды. Он не определяет актуальный состав русского пакета или текущие блокеры.
