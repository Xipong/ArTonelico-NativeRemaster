# Сквозные проверки мыши через код

Проверяйте пользовательский эффект, а не только правильность hit-test:
событие SDL → штатный State → InputDispatcher → опубликованная картинка →
игровой потребитель → наблюдаемый результат. Не генерируйте координаты
положительного теста из проверяемой таблицы попаданий. Для гонок и отказов
допустимы отдельные детерминированные component fixtures.

## Без игровых данных и скриншотов

```sh
python -B tests/run_no_game.py --group core
python -m pytest -q tests/input/test_native_pc_mouse.py
```

SDL2 development headers обязательны. Драйвер [sdl_mouse_route.hpp](../../tests/input/sdl_mouse_route.hpp)
создаёт изолированное dummy-окно, публикует реальные SDL_Event через
SDL_PushEvent и SDL_PollEvent. State, connect_desktop, InputDispatcher и
pointer mailbox исполняют производственный код. Никаких внешних окон,
ручных кликов, скриншотов или приватных сохранений.

PC settings используют штатный native producer, coordinator и update_page.
Проверяются выбор оригинальной строки, одноразовая host transaction,
направление колеса, отказ чужого окна, смена фокуса и размеров между
поступлением и потреблением события, восстановление после нового кадра,
classic/wide и отсутствие утечки в привязки контроллера.
RAM/шрифт, завершение хост-запроса и Present ACK — контролируемые границы;
это не запуск всего PLAYER.

## Реальный GPU

После подготовки Vulkan SDK по [portable validation](portable-validation.md):

```sh
python tests/rendering/presentation/run_native_motion_prefix_vulkan.py retained-pointer-geometry scheduled-pointer-geometry scheduled-pointer-wide
```

Проверяются реальные выбранные GPU-пиксели, связанная с ними immutable
geometry и доставка клика по заранее известной координате. Шесть
повторно использованных кадров, eviction истории, depth-only fork,
неполный draw, новое RGB-изображение и восстановление нового источника.
Старый клик не должен переживать потерю авторитета картинки.
Сценарии scheduled-pointer-geometry и scheduled-pointer-wide проводят обычный
GPU draw, публикацию source и production present_scheduled_picture через
SurfaceWorker и collect_display. Проверяется ACK, реально полученный от
native_pointer_presented, а также пиксели drawable и последующий клик.
Первый сценарий сдвигает часы перед отложенным flush; второй рисует кнопку
за исходным scissor 4:3, но внутри широкого viewport. Повторный Present,
замена pending source и кадр без proof проверяют lifetime. WSI здесь
синтетический, EE-потребитель изолирован: настоящий Windows PLAYER не заменён.

## Диагностика настоящего PLAYER

Установите `AT1_POINTER_TRACE=1` перед запуском. В журнале будут
`[at1-pointer-ee-submit]`, `[at1-pointer-render]`, `[at1-pointer-present]`,
`[at1-pointer-ee-ack]` и `[at1-pointer-click]`. Сопоставьте frame/source,
owner, epoch, viewport revision и geometry. Нулевой geometry при видимых
пикселях, несовпадение roster/expected или несовпадающий ACK локализуют
потерю авторитета картинки. Сбор диагностики выключен по умолчанию;
не используйте его для замеров производительности.

При регрессии в реальной сборке сначала определите последнюю успешную границу этой цепочки. Проверка должна доводить событие до изменившегося игрового состояния (выбранный пункт, движение, расход предмета и т. п.), а не только до попадания в hit-test или записи ACK. Если fixture подменяет подозрительную границу, расширьте его либо используйте изолированный PLAYER с тем же вводом.

## С оригинальными AOT-потребителями

С обычными частными входами AOT (retail ELF, подготовленная трансляция;
не нужны внешние screenshot fixtures):

```sh
python -m pytest -q tests/input/test_desktop_pointer_coordinator.py \
  tests/input/test_battle_desktop_pointer.py tests/test_items_mouse_effects.py
```

| Маршрут | Oracle |
|---|---|
| Dialogue | завершение набора текста, следующий balloon, отсутствие двойного advance |
| EVD / main menu | оригинальная строка, native confirm и dispatch ID |
| Field | исходный movement candidate перед sweep, отмена RMB |
| Battle | существующий SDL маршрут через исходный selector/target commit |
| Items | HP ровно выбранного актёра, расход одного предмета, clamp HP, отказ stale click |

Нативные AOT handlers исполняются, а renderer и нерелевантные endpoints
остаются явными fixture boundaries. Настоящее поле целиком, бой с уроном,
shop/extra/recipe/save, Windows DPI и весь путь реального PLAYER через
WSI требуют дополнительных системных сценариев. Не объявляйте существующие
узкие проверки заменёнными, пока не выполнен новый эквивалентный маршрут.

Обычный PR с кодом включает source-only acceptance. Случаи
retained-pointer-geometry, scheduled-pointer-geometry и scheduled-pointer-wide
входят в полный motion-prefix Vulkan при ручном запуске workflow. Зелёный PR
не доказывает, что эти GPU-тесты исполнились. Не засчитывайте skipped retail cases
как покрытие игры. [Объём CI](../build/windows-runtime-ci.md#проверка-правок-ci).
