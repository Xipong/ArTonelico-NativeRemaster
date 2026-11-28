# Подготовка и изменение нативного пакета TIM2

`AT1RES01` переносит выбранные декодированные TIM2 в **существующий** загрузчик. Это не весь игровой RPK и не каталог DDS. Для установки оригинальной игры нужен [импорт компонентов](component-data-format.md); для исследования отдельных EVD/TIM2 — [экспорт в рабочую папку](asset-directory-import.md); для изменения вида отрисованной текстуры без сборки — [DDS-пак](../textures/hd-art-authoring.md).

## Из чего собирать

[Профиль](../../../config/native-resource-profile.json) фиксирует retail ELF, расположение FP, подписи загрузчика и ABI аллокатора. [Производитель](../../../tools/build_native_resources.py) принимает этот ELF, **один** источник (`--rpk` — исходный файл, либо `--native-disc` — поддержанный AT1PAK01 со сверкой встроенного ELF и CRC прочитанных блоков), а также **независимо декодированные** эталоны. Повторный запуск того же декодера эталоном не является. Сквозной пример для выбранной группы из font.fp:

```sh
python tools/build_native_resources.py --elf /input/boot.elf --rpk /input/RPK.BIN \
  --references /input/independent-tim2 --root-name fpack/font.fp \
  --include 'res/TIM/font/AT_FONT*.tm2.lzr' --output /fresh/fonts.at1res \
  --receipt /fresh/native-resource-package.json --manifest-header /fresh/at1_resource_manifest.hpp
```

Нужны новые непересекающиеся пути. Производитель проверяет каждый выбранный декодированный payload, записывает именованную исходную координату и хеши. Плотный ordinal в новом пакете не заменяет исходный member ordinal или `at1:` ID. Для отдельного маршрута готовых **неизменённых** title/battle TIM2 запустите `python tools/export_loose_resources.py --elf /input/boot.elf --rpk /input/RPK.BIN --output /fresh/loose` и передайте каталог через `package_port.py --loose-resources`. Экспортёр сверяет именно два FP, не хеш всего RPK; независимый пример — исходный leaf `0x1037bc`, `AT_BATTLE.tm2.lzr` ([проверка](../../../tests/resources/test_native_disc_resources.py)). Это не вход для произвольных loose-правок.

## Отредактировать и перепривязать

1. Сохраните baseline `fonts.at1res` и его полную индексированную квитанцию. Если есть только штатный blob без такой квитанции, восстановите её из точного default и соответствующего ELF (RPK не нужен):

   ```sh
   python tools/edit_native_resources.py --blob fonts.at1res --profile config/native-resource-profile.json \
     --recover-default-elf boot.elf --output recovered-baseline
   ```

   Используйте `recovered-baseline/recovered-baseline.json` как **вход редактирования**, не как выбранную конфигурацию сборки. Для произвольного изменённого blob восстановление недоступно.
2. Узнайте ordinal по квитанции. Подготовьте подходящий TIM2 или [отредактируйте индексы и RGB палитры в PNG](../textures/indexed-tim2-editing.md), затем задайте замену явно:

   ```sh
   python tools/edit_native_resources.py --blob fonts.at1res --receipt baseline.json \
     --profile config/native-resource-profile.json --replace 0=changed.tm2 --output edited-package
   ```

   Можно повторить `--replace` для разных ordinal. Другой способ: `python tools/resource_directory.py --source fonts.at1res --expected-sha256 SHA --output editable`; измените известные `00000000.bin`, … и вместо всех `--replace` передайте `--from-directory editable`. Оставьте `index.at1res` неизменным; закончите редактирование до захвата. В обоих случаях пересчитываются смещения, хеши, квитанция и заголовок в **новом** каталоге. Производитель Linux/WSL не перезаписывает baseline. Храните старые квитанции для истории правок.
3. В отдельном дереве сборки выберите `edited-package/native-resource-package.json` как `config/native-resource-package.json`, поместите сгенерированный `at1_resource_manifest.hpp` в `native/` — CMake и AOT используют его напрямую. Повторите инструментацию и [сборку](../../../SOURCE-BUILD.md) с этой привязкой, передайте каталог с **соответствующим** `fonts.at1res` через `package_port.py --native-resources DIR`. `--native-resources-layout directory` меняет хранение на `game-data/fonts.at1res/index.at1res` + ordinal-файлы, не разрешение на загрузку других байтов. Для отдельной регенерации заголовка: `python tools/resource_profile.py --receipt edited-package/native-resource-package.json --blob edited-package/fonts.at1res --output /fresh/at1_resource_manifest.hpp`.

## Что проверяет игра

[`Package`](../../../native/at1_resource_package.cpp) проверяет скомпилированный размер, digest, ELF и границы структуры. Подложенный рядом JSON не выдаёт разрешение на чтение. [`Session::prepare/finish`](../../../native/at1_native_resources.cpp) обрабатывает логическое имя, возвращает длину, оставляет исходный аллокатор и копирует проверенные байты на его продолжении. Отсутствующий или чужой пакет, неизвестное имя и явный запрос сжатого `.lzr` сохраняют исходный путь; испорченное продолжение **после аллокации** не запускает вторую аллокацию. Это cold boot, не hot reload. Подготовленный TIM2 не доказывает, что конкретный draw использует его [в рендерере](../textures/hd-textures.md).

Общий LZR-декодер теперь целиком исполняет токены в [`at1_native_lzr.cpp`](../../../native/at1_native_lzr.cpp). [Инструментация загрузчика](../../../tools/instrument_resource_units.py) удаляет прежние циклы literal/run/fill/backreference из AOT; оставляет исходные аллокатор, пролог, диагностический callback и эпилог. Пять исходных входов продолжают частично выполненный токен по тем же CPU-регистрам и памяти. Нового host-состояния или поля сохранения нет. Для fill сохранённое продолжение уже имеет записанный следующий байт: повторное исполнение не пишет его второй раз.

Проверенный пакет полных токенов остаётся оптимизацией внутри этого владельца. Watch, scratchpad, MMIO, пересекающиеся вход/выход и нестандартный descriptor идут через общий нативный путь с прежними `ld8/st8/ld32` и порядком побочных эффектов. Он перечитывает изменяемые flags/descriptor, сохраняет поведение нулевого backreference и передаёт неизвестную flag mask исходной диагностике. Отказ ускоренного пакета не возвращает исполнение старому AOT-циклу и не подменяет работавший вызов исключением.

[Сравнение с оригинальным AOT](../../../tests/runtime/test_native_lzr.py) проверяет все 4095×16 коротких backreference, полный CPU/RAM на каждом yield, частичные продолжения, watch/MMIO callbacks в порядке выполнения, смену mapped-байта между двумя чтениями, alias flags/descriptor и callback ошибки, включая глубину стека. Два намеренных дефекта — неверный fill-resume и стоимость dispatch — должны проваливать проверку. Это component differential с точным retail ELF и синтетическими данными; он не заменяет Windows PLAYER и загрузки ресурсов в кампании.

Ближайшие проверки: [создание и admission](../../../tests/test_native_resource_manifest.py), [редактура и rebind](../../../tests/test_edit_native_resources.py), [ZIP с каталогом](../../../tests/resources/test_resource_directory_delivery.py), [реальный TIM2 consumer до GIF-пакета](../../../tests/test_native_tim2_consumer.py), [отличие исходного ресурса от VRAM-адреса](../../../tests/resources/test_resource_provenance.py). Retail, ELF, сгенерированный AOT и декодированные файлы держите вне репозитория.
