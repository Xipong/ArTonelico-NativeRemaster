# Дополнительный present: контракт боевого HSE

В retail-захвате есть две последовательные позы (`EE 30380 → 30381`, cel 10, part 14, `kind=0` triangle strip). Это не одна из 13 простых клеточных фигур B01 и не одиночный world sprite. [Оригинал DMA: точный путь архива, SHA и контрольный пакет](../scene/native-scene-capture.md). У свидетеля `part_count=19`, но сохранена лишь одна часть на кадр: совпавшие указатели, материал и байты не доказывают фон, allocation-generation, камеру и полный порядок сцены. Не ослаблять guard 112-байтового world sprite с return `0x1B5294` ради 176-байтового боевого пути `0x1D573C → 0x1DB800 → 0x128728`.

[`at1_hse_midpoint.inc`](../../../upstream/runtime/runtime/src/gs/gpu/at1_hse_midpoint.inc) требует двух соседних capture partitions и отдельных pose receipts от владельца. Проверяет завершённые relocated draws, allocation/resource/camera continuity, одинаковый полноэкранный CT32 upload, единственный strip в batch, допустимую неизменную позднюю перезапись и одинаковый progressive scanout с нулевым origin. Неизвестный фон, ресурсная обратная связь, неподдержанные depth/texture/sidecar или изменённый соседний draw оставляют исходный кадр. Пересчитать геометрию полосы на целочисленной сетке и tile lists; не смешивать пиксели и не класть новую позу поверх прежней.

Повторить **весь** более ранний кадр, заменив его strip, в [изолированных ресурсах](native-isolated-replay.md). Проверить parity двух оригиналов и неизменность всех шести live bindings. Владелец показа читает только подтверждённый private scratch (binding `5`, не CLUT `4`); обычный запланированный repeat один раз показывает его с token `0`. Token позднего оригинала остаётся pending до его собственного ACK. Если нет годного поля, repeat использует retained original. В игре такого боевого producer, выдающего все эти подтверждения, нет.

**Приёмка.** Указать тот же `HSE_WITNESS_ZIP`, Linux `AT1_WGPU_SDK`; запускать из корня:

```sh
AT1_HSE_OFFSCREEN=1 python -m pytest -q -s tests/test_battle_hse_midpoint.py
AT1_HSE_PRESENT=1 python -m pytest -q -s tests/test_hse_midpoint_native_present.py
```

Первый тест сравнивает GPU midpoint 640×448 с независимым source-geometry oracle. Второй использует Xlib/Xvfb, xauth и Mesa software Vulkan; сравнивает целиком X11 drawable 640×480 после реального surface present. Закрытый foreground остаётся поверх актёра, освобождённые пиксели возвращаются к фону. Положительный случай: 2 source ticks, 3 presents, 2 original ACK; отсутствие одной строки initial upload — 2 ticks, 2 presents, 2 ACK, без промежуточного изображения. Стенд предоставляет texture, фон/foreground и continuity lease; это не проверка физического монитора, асинхронного вывода, Windows, VRR или FPS игры. Старый протокол: [native-hse-midpoint-present.md в `981e2b3`](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/native-hse-midpoint-present.md).
