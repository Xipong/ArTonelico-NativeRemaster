# Виола, глобальная карта и Карулу

## Маршрут

Слот «Лес Виола, у деревни», уровень 10. В кадре EE1440 на карте видны Виола, Карулу и мини-карта. К EE1680 камера сместилась к Карулу. После подтверждения на EE1720 следует переход, на EE2000–2200 виден титр 「カルル村」 на фоне городских ворот. Это наблюдения одного полного прогона. Для сравнения разных запусков проверьте показанный источник и выбранное игровое время.

Для каждого холодного запуска нужны отдельный пустой каталог кэша Mesa и отдельная копия исходной карты памяти. Для прогретого запуска скопируйте кэш той же сборки, оставьте исходную карту памяти и настройки прежними. Linux-стенд использует X11, SDL, Vulkan swapchain, llvmpipe Mesa 25.0.7 и LLVM 19.1.7. Размер drawable 640×360, 16:9, render scale 100%, FIFO, лимит показа 120 FPS. Общие адаптации Linux разрешают программный адаптер в оконном PLAYER и растеризуют японский шрифт из пакета через FreeType.

Переменные `PLAYER`, `GAME`, `CARD` и `OUT` указывают на исполняемый файл, директорию игры, исходную карту памяти и новый каталог результатов.

```bash
mkdir -p "$OUT/user" "$OUT/cache"
cp "$CARD" "$OUT/user/card.ps2"
PS2_PRESENT_MODE=fifo PS2_RENDER_PERCENT=100 PS2_WINDOW_WIDTH=640 PS2_WINDOW_HEIGHT=360 \
PS2_PRESENT_FPS=120 PS2_PC_DEFAULT_CARD=1 PS2_FRAME_LATENCY=0 PS2_FULLSCREEN=0 \
PS2_AUDIO_BUFFER=1024 PS2_AUDIO_BACKGROUND=play PS2_MASTER_VOLUME=100 PS2_PLAYER_LANGUAGE=japanese \
PS2_PLAYER_SETTINGS="$OUT/user/player-settings.ini" PS2_NO_WATCHDOG=1 \
PS2_FRAME_LOG="$OUT/frame.log" AT1_FRAME_LOG_DEFER_FLUSH_QA=1 \
MESA_SHADER_CACHE_DIR="$OUT/cache" XDG_CACHE_HOME="$OUT/cache" AT1_VK_PIPELINE_CACHE=off \
AT1_VISUAL_TIMING=1 AT1_VK_QUEUE_TIMING=1 \
"$PLAYER" "$GAME" --window --widescreen --skip-title-opening --frames 2220 --rtc 1660000000 \
  --user-data "$OUT/user" --memcard "$OUT/user/card.ps2" --record "$OUT/guest.inputs" \
  --press 375:start:8 --press 470:circle:8 --press 550:circle:8 --press 700:circle:8 \
  --press 800:circle:8 --press 1050:right:235 --press 1286:right:211 --press 1360:r1:55 \
  --press 1440:l1:35 --press 1500:down:12 --press 1570:up:10 --press 1591:r1:38 \
  --press 1650:down:10 --press 1720:circle:8 >"$OUT/native.log" 2>&1
```

В Linux QA-сборке программное устройство выбирается через `AT1_TEST_SOFTWARE_ADAPTER=1`. Пустой кэш и копию прогретого кэша проверяют до старта процесса. Для отдельного визуального контроля доступны `PS2_PRESENT_CAPTURE_DIR` и `PS2_PRESENT_CAPTURE_FRAMES=1440,1680,2200`. Захват выполняет дополнительную работу и может изменить расписание показа. При сравнении цепочек `h` отдельный хеш зависит от всех предыдущих. Первое расхождение указывается вместе с количеством совпавших контрольных точек.

### Попытка вернуться из Карулу до сюжетного события

Для повторения продолжите ту же сессию до EE3850. К указанным выше кнопкам добавьте `--press 2460:circle:8 --press 2540:circle:8 --press 2620:circle:8 --press 2952:circle:3 --press 3212:circle:7 --press 3581:circle:6`. На EE3360 у городских ворот выделен пункт 「ワールドマップへ」 («На карту мира»). После последнего подтверждения на EE3800 Лайнер отвечает 「まずはこの村で情報を収集しよう。」 («Сначала соберём сведения в этой деревне»). Сюжет удерживает героя в Карулу. Для этого ответвления контрольные drawable получают через `PS2_PRESENT_CAPTURE_FRAMES=3360,3800`.

### Повтор карты через лес в одной сессии

На `195982d9` маршрут Виола → карта → Виола → карта → Карулу завершился на EE4280 без перезапуска PLAYER. Сохраните первые шесть `--press` вплоть до `1050:right:235`, задайте лимит `--frames 4280` и используйте следующие параметры для оставшегося пути:

```text
--press 1286:right:101 --press 1480:r1:40 --press 1570:l1:40 --press 1670:circle:8
--press 2691:right:131 --axis 3193:rx:255:108 --press 3347:down:2 --press 3517:circle:4
```

В drawable EE1440 видна первая карта, на EE1920 герой снова стоит в лесу, на EE2820 выходит из него. EE2950 показывает карту во второй раз. PLAYER зарегистрировал R1, L1 и затем правый стик до упора; на доступных кадрах фиксированного назначения его маркер и горный хребет остались на месте. Перемещение и смена ракурса подтверждены при выборе Карулу: на EE3400 камера смотрит вниз на мост, на EE3850 видны городские ворота и титр Карулу.

### Сравнение одинаковых игровых и визуальных выборок

Запишите успешные показы свободного baseline. Повторите одинаковые исходные
кадры, эпохи, игровые наносекунды и готовность аудио на обеих сборках. Сравните
цепочку игрового состояния, ввод обоих портов, карту памяти и два PCM-потока.
Снимите drawable на EE1440, EE1680 и EE2200. При первой расходящейся точке
сохраните число предыдущих совпадений и оба исходных журнала.

### Прямое чтение RGBA8, R32_UINT и D32_SFLOAT

Сверьте обе RGBA8-поверхности и общие плоскости R32/D32. QA PLAYER дочитывает
FIFO и при необходимости материализует R32 через штатный экспорт глубины.
Этот прогон включает чтение поверхностей. Снимок с авторитетной D32 хранит
24-битное значение R32 через `roundEven(D32 × 2²⁴)` с насыщением.

На Linux для каждой ревизии соберите отдельный QA PLAYER. Понадобятся подготовленный из своей retail-копии AOT именно этой ревизии, Vulkan SDK от её исходников, SDL2, FreeType и рабочий дисплей X11. `BUILD` задаёт новый каталог. Сборщик сохраняет хеши AOT, SDK, QA-патчей и инструментированных исходников.

```bash
python3 tools/retail_workload/build.py --repo "$REPO" --revision "$REV" \
  --generated "$AOT" --sdk "$SDK" --out "$BUILD" --software --physical-planes --freetype-labels
```

Для каждого запуска подготовьте новый `OUT` и копию исходной карты памяти, как в команде маршрута выше. Используйте QA PLAYER в `$BUILD/ps2run`. Примените эти дополнительные настройки и к записи на main, и к двум повторам. Переменная `SEED` должна содержать абсолютный путь к каталогу записи.

```bash
mkdir -p "$OUT/planes" "$OUT/draw"
export AT1_TEST_SOFTWARE_ADAPTER=1 AT1_SOURCE_ACK_ROUTE=1
export AT1_QA_PLANE_DIR="$OUT/planes" AT1_QA_PLANE_FRAMES=1440,1680,2200
export PS2_PRESENT_CAPTURE_DIR="$OUT/draw" PS2_PRESENT_CAPTURE_FRAMES=1440,1680,2200
```

Для первого запуска задайте `AT1_TEST_AUDIO_RECORD="$SEED/audio-clock.tsv"` в окружении команды маршрута. На завершённом журнале получите расписание реально показанных изображений. Файл решений о готовности ADX создаётся рядом с файлом звуковых событий.

```bash
PYTHONPATH=tools python3 - "$SEED" <<'PY'
from pathlib import Path
import sys
from compare_visual_timing import load

seed = Path(sys.argv[1])
rows, _ = load(seed / "native.log")
assert all(row["success"] for row in rows)
with (seed / "image-clock.tsv").open("w") as schedule:
    for row in rows:
        print(row["source"], row["epoch"], row["game_ns"], file=schedule)
PY
```

Для двух повторов очистите `AT1_TEST_AUDIO_RECORD`, установите `AT1_TEST_AUDIO_REPLAY="$SEED/audio-clock.tsv"`, `AT1_TEST_VISUAL_REPLAY="$SEED/image-clock.tsv"` и `AT1_TEST_AUDIO_VALIDATE=1`. В переменных `BASELINE` и `CANDIDATE` ниже укажите каталоги этих повторов. Проверка выдаёт SHA-256 RGBA8 по каждому владельцу и R32/D32 по каждой общей аллокации. Отсутствующая физическая плоскость, обрезанные данные и отличия дают ненулевой код завершения.

```bash
for frame in 1440 1680 2200
do
  python3 tools/retail_workload/plane_hashes.py \
    "$BASELINE/planes/planes-$frame.bin" "$CANDIDATE/planes/planes-$frame.bin" || exit 1
done
```

## Как читать измерения

Таймстампы Vulkan привязаны к фактическому submission index. Первая отправка с картой может оказаться физической записью поверхности до следующего вызова Present. Запись предыдущего источника, подготовка визуального кадра и интервал до возврата Present могут пересекаться с этой работой. Для стоимости отправки используется интервал самой очереди. Пауза между успешными показами приводится отдельно.

Разбор LLVM и полные интервалы очереди описаны в [диагностике Vulkan](gpu-pass-timing.md).
[Ранние измерения, исходные хеши и атрибуция LLVM](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/c2959a9cdb2577360f754fb937be908ee842001c/docs/rendering/presentation/viola-map-render-cost.md).
