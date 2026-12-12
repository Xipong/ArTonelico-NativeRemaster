# HSE: режимы и нативные владельцы

Поле effect+20 имеет 38 значений: 27 эффектов и 11 команд настройки. Три исходные таблицы используют диапазон 0…37. Init, update и render сохраняют независимые входы и общий epilogue, включая bracket по flags[14].

## Источник

Таблицы диспетчеризации находятся в японском retail ELF SLPS-25604
с SHA-256 `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`.

| Стадия | Функция | Таблица из ELF | Содержание |
| --- | --- | --- | --- |
| Установка | `0x17C830` | `0x9A0B88` | Запись нового mode, начального subtype и параметров; команды могут восстановить прежний mode |
| Обновление | `0x17DCA4` | `0x9A0C20` | Исходные шаги анимации, фазы, масштаба и прозрачности; переходы subtype/mode |
| Рисование | `0x17F0BC` | `0x9A0CB8` | Выбор графического автора по актуальному mode |

## Полная карта режимов

Init и Update — адреса входа внутри switch.

| Mode | Init entry | Update entry | Render entry | Render family |
| --- | --- | --- | --- | --- |
| 0 | 0x0017c894 | 0x0017dd14 | 0x0017f15c | direct-quad |
| 1 | 0x0017c8c0 | 0x0017dd24 | 0x0017f22c | layered-quad |
| 2 | 0x0017c8d0 | 0x0017dd64 | 0x0017f22c | layered-quad |
| 3 | 0x0017c8e0 | 0x0017ddb0 | 0x0017f23c | horizontal-wave |
| 4 | 0x0017c8f0 | 0x0017ddd8 | 0x0017f1b0 | vertical-wave |
| 5 | 0x0017c8c0 | 0x0017de20 | 0x0017f1a0 | vertical-wave-composite |
| 6 | 0x0017c904 | 0x0017de70 | 0x0017f1bc | direct-quad-alpha-override |
| 7 | 0x0017c914 | 0x0017df78 | 0x0017f1bc | direct-quad-alpha-override |
| 8 | 0x0017c980 | 0x0017e024 | 0x0017f22c | layered-quad |
| 9 | 0x0017caac | 0x0017e034 | 0x0017f22c | layered-quad |
| 10 | 0x0017c94c | 0x0017e014 | 0x0017f21c | horizontal-wave-or-layered-quad |
| 11 | 0x0017caac | 0x0017e034 | 0x0017f22c | layered-quad |
| 12 | 0x0017c9b8 | 0x0017e044 | 0x0017f23c | horizontal-wave |
| 13 | 0x0017c894 | 0x0017de20 | 0x0017f22c | layered-quad |
| 14 | 0x0017c89c | 0x0017de20 | 0x0017f22c | layered-quad |
| 15 | 0x0017c894 | 0x0017de30 | 0x0017f22c | layered-quad |
| 16 | 0x0017c894 | 0x0017de40 | 0x0017f22c | layered-quad |
| 17 | 0x0017c894 | 0x0017de50 | 0x0017f23c | horizontal-wave |
| 18 | 0x0017c89c | 0x0017de60 | 0x0017f23c | horizontal-wave |
| 19 | 0x0017c894 | 0x0017de50 | 0x0017f1b0 | vertical-wave |
| 20 | 0x0017c89c | 0x0017de60 | 0x0017f1b0 | vertical-wave |
| 21 | 0x0017c8a4 | 0x0017de60 | 0x0017f23c | horizontal-wave |
| 22 | 0x0017c9f8 | 0x0017e09c | 0x0017f26c | control-command |
| 23 | 0x0017ca04 | 0x0017e09c | 0x0017f26c | control-command |
| 24 | 0x0017ca10 | 0x0017e09c | 0x0017f26c | control-command |
| 25 | 0x0017ca1c | 0x0017e09c | 0x0017f26c | control-command |
| 26 | 0x0017ca28 | 0x0017e09c | 0x0017f26c | control-command |
| 27 | 0x0017ca3c | 0x0017e09c | 0x0017f26c | control-command |
| 28 | 0x0017ca50 | 0x0017e09c | 0x0017f26c | control-command |
| 29 | 0x0017ca74 | 0x0017e09c | 0x0017f26c | control-command |
| 30 | 0x0017ca80 | 0x0017e09c | 0x0017f26c | control-command |
| 31 | 0x0017ca94 | 0x0017e09c | 0x0017f26c | control-command |
| 32 | 0x0017ca9c | 0x0017e09c | 0x0017f26c | control-command |
| 33 | 0x0017caac | 0x0017e034 | 0x0017f22c | layered-quad |
| 34 | 0x0017c894 | 0x0017e064 | 0x0017f22c | layered-quad |
| 35 | 0x0017c894 | 0x0017e074 | 0x0017f22c | layered-quad |
| 36 | 0x0017cb18 | 0x0017e084 | 0x0017f264 | external-painter |
| 37 | 0x0017cae4 | 0x0017e054 | 0x0017f254 | offset-surface |

## Команды настройки 22–32

0x17C830 применяет запись и восстанавливает прежний mode через 0x17CAA4. flags относится к 64-битному effect+256. Его младший байт также хранит опубликованную alpha.

| Команда | Изменение в исходном initializer |
| --- | --- |
| 22 / 23 | Сброс / установка `flags[12]`: разрешить / подавить внешние слои |
| 24 / 25 | Установка / сброс `flags[9]`: выбор half-scale / full surface layout |
| 26 | Сброс `flags[13]`, установка `flags[11]` |
| 27 | Сброс `flags[13]` и `flags[11]` |
| 28 | Установка `flags[13]`, сброс `flags[11]`, alpha исходного actor = 128 |
| 29 / 30 | Установка / сброс `flags[14]`: bracket состояния вокруг render dispatch |
| 31 / 32 | `effect+40 = 1 / 3`: обычное / аддитивное смешивание внешних слоёв |

## Семейства рендера

| Семейство | Реальный исходный путь | Что общее и что остаётся отдельным |
| --- | --- | --- |
| 3, 12, 17, 18, 21; 10 при unsigned `effect+24 < 2` | `0x17F244 → 0x17E5F0(a1=1)` | Один автор leading/middle/trailing, горизонтальные полосы `0x17BF44`; параметры обновляются разными lifecycle handlers |
| 4, 19, 20 | `0x17F1B0 → 0x17F244 → 0x17E5F0(a1=0)` | Тот же автор, но вертикальные полосы `0x17BB2C`; отличается ось геометрии, count и масштаб периода/амплитуды |
| 5 | `0x17F1A0 → 0x17EA7C → 0x17ABD8` | Отдельная композиция: вертикальные волны, центральная запись и дополнительный аддитивный спрайт; не алиас `a1=0` |
| 0 | `0x17F188 → 0x1799B0(selector=1)` | Одиночная промежуточная поверхность и quad; после возврата публикует alpha в `effect+256` |
| 6, 7 | `0x17F20C → 0x1799B0(selector=1)` | Тот же raster helper; до него возможна запись alpha=128 в живой actor по `flags[13]`. Lifecycle масштабирует и изменяет alpha, затем возвращает mode к 0 |
| 1, 2, 8, 9, 11, 13–16, 33–35; 10 при остальных subtype | `0x17F22C → 0x17E110` | Слоёные копии actor: tint `effect+184..186`, alpha, масштаб, предыдущие cels; leading/trailing используют `0x17ABD8`, middle — `0x1799B0` |
| 36 | `0x17F264 → 0x17F084 → 0x17A990` | Объект `effect+192` передаётся внешнему painter `0x306630` между выбором нативной поверхности и восстановлением дисплея; итог потребляется через её явную аренду |
| 37 | `0x17F254 → 0x17F050 → 0x179EA0` | Отдельный автор сохраняет `effect+88/+92/+96` и offset copy через `0x111844`; его clear, target restore и surface consumers нативные |

## Допуск нативного плана

- 0x17E5F0 обслуживает обе оси в девяти mode IDs (3, 4, 10, 12, 17, 18, 19, 20, 21). У mode 10 только unsigned subtype < 2 выбирает горизонтальные волны, остальные значения используют layered.
- [Mode 5](native-mode5.md) использует отдельный план и исходное продолжение. [Plain/layered](native-plain-layers.md) охватывает одиночные 0/6/7 и слоёные 1/2/8/9/10≥2/11/13–16/33–35. Целостные plans принимают 25 из 27 IDs в подтверждённых состояниях.
- Все 27 эффектов используют нативные поверхности и shape consumers. 36/37 сохраняют собственных авторов. Остальные допустимые состояния уже имеют исходную математику и нативные ScreenDraw/WorldMaterial. Проверяйте источник камеры, HSE/TIM, flags, материал, проекцию и ресурсы перед допуском.
- effect_recipe фиксирует leading/middle/trailing, generation attachments, mesh, материал и параметры. Publish передаёт неизменяемую группу в FIFO. Renderer сверяет цели и записывает квитанцию. at1_effect_graph_cut сохраняет callbacks и продолжение. Уже опубликованная геометрия повторно не строится.

## Поверхности и сохранения

at1_effect_surface_source владеет clear/restore для 0x1799B0, 0x179EA0, 0x17A990 и 0x17ABD8. Четыре leaf используют конкретную аренду и sampling policy. Effect clear работает с RGBA5551/Z32 и сохраняет глубину при запрете записи. Display restore действует в context 0, восстанавливает test/dither/origin/scissor и оставляет текущий Present. Приватные attachments группы удерживаются до последнего потребителя.

При checkpoint очередь сохраняет уже полученные пиксели. Для checkpoint с полностью записанной группой и приостановленным гостевым вызовом восстановление сверяет поток, PC/SP/RA и стек. В двумерном HSE hse_prepare записывает индекс изображения в r12/r22 и hse_phase ^ actor по SP+44. hse_complete сверяет метку, публикует материал и продолжает вызов. Resize сохраняет восстановленные пиксели.

## Проверки

Сверяйте Init/Update/Render, их общие записи, callbacks и отдельные native admissions. Для плана дополнительно проверьте падение допуска целой группы и обычное продолжение исходного автора. Рецепты [CPU и Vulkan](native-plain-layers.md#воспроизводимые-проверки) проверяют точный source witness и цвет/глубину для своих состояний. [Поза и частицы](ordered-pose-handoff.md) покрывают собственных авторов. Для кампании используйте два разных живых эффекта на [маршруте PLAYER](../../testing/native-player-baseline.md), проверьте исходные вызовы и измерьте интервалы отдельным прогоном.
