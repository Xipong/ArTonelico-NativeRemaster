# От холодного старта до интерактивного меню

Различайте три события: IPU закончил декодирование, opening завершился штатным cleanup, меню действительно приняло ввод. Ни появившийся кадр, ни длительность звука не заменяют последнее событие. Переход после выбора «Новая игра» — [отдельный путь CT24](native-new-game-transition.md).

## Boot, state и первая картинка

JP retail `SLPS_256.04`: SHA-256 `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`. При вечном ожидании DMA3 STR в `0x001341D0` проследите [IPU](../../upstream/runtime/runtime/src/ipu/ipu.cpp) → `hw::kEventIpuDecode` → FROM_IPU. Нельзя выполнять весь IDEC внутри записи регистра или принудительно снимать STR: EE ещё перенастраивает QWC. Контроль `native/ipu_decode_test.cpp`: `ipu_decode_test PRIVATE_640x448_IPU_BITSTREAM [PRIVATE_STATE_PATH]`; сначала 16-битный QWC=6144, затем 1023+97 macroblocks. Проверять картинку, завершение команды и сохранение/восстановление pending callback. Отрицательный event ID не сдвигает ID прочих устройств; сохранение IDEC появилось в формате runtime v11, не в формате PS2 memory card.

В [сериализации runtime](../../upstream/runtime/runtime/src/system.cpp) при hot load `invalidate_window_instances()` вызывается после preflight/tag EE и **до** изменения CPU/RAM. Компилированные модули остаются; save или ранний отказ до EE не инвалидируют их. Поздно обрезанный файл не даёт гарантии атомарного восстановления всей машины. `AT1_EE_SANITIZE=1 python -m pytest -q tests/test_ee_hotload.py` проверяет A→B с одинаковым началом кода, переключение между старым и новым образами, плохую magic и обрыв после записи RAM. Это не приёмка версии пользовательской карты.

## Что именно разрешает `--skip-opening 1`

[Инструментатор](../../tools/instrument_fastboot_units.py) и [`SkipOpening`](../../native/at1_fastboot.cpp) меняют только Start-operand сертифицированного title-opening, не глобальный ввод и не movie dispatcher. `bind_cold_boot` сверяет реально загруженный ELF (включая ISO boot), RAM codewords и полную NUL-строку. Только автоматический режим сохраняет постоянный cold-only gate. До load/reset/reload/replay вызвать `cancel`; после отмены повторный bind не разрешён. Пассивный режим не вводит общий запрет на состояния.

1. `unit_0074`, `0x002d37d4` → `0x0014c8bc`, RA `0x002d37dc`, id 35. Запись `0x0059255c` → `0x00990910`, `movie/AT_OP01.sfd`; варианты 41/102, другие callers и просто такое же имя не подходят.
2. `0x0014cfe4`, RA `0x0014ca60`, фиксирует контекст `SP−464`. Внутри `L_0014CED8`, после реального `r15 &= 8`, до ветки `0x0014cf00` и delay slot, меняется **только** нулевой `r15.d[0]` на 8. Требуются `[context+56] != 0`, ≥31 обработанной картинки, исходный GP, RA poll `0x0014d034`, нулевой skip-lock `0x00a77a6c`. Start, уже нажатый игроком, не трогать; `0x0014cf00` не отдельный dispatch label.
3. Исходный результат 2 проходит через оригинальное завершение `0x0014d054 → 0x0014cf30`; hook `0x0014d05c` только наблюдает возврат. Автоматический skip расходуется один раз; пассивный Circle вновь доступен при следующем подтверждённом входе в title-opening. Логотипы, сюжетные FMV, бой, VM и скорость игры не меняются.

## Контекст Enter / Space / P на JP retail

- **Press Start:** `0x2d387c` читает `[0xadea30]`; `0x2d3884` (`31ef2008`)
  принимает **Circle или Start**. Circle (Enter/Space) и Start (P) переводят
  фазу 1 в 2. При простое `0x2d3908` проверяет счётчик на 1800, а
  `0x2d391c` возвращает фазу 0. Её callback `0x2d379c`, зарегистрированный
  через `0x2d3e04`, снова вызывает opening через `0x2d37d4`.
- **Opening AT_OP01:** оригинал `0x14cefc` (`31ef0008`) принимает только Start.
  Source-bound fastboot добавляет Circle для этого caller и movie35, не меняя
  исходные guards и cleanup. Одноразовый авто-пропуск исчерпывается отдельно:
  следующий opening не пропускается сам, но Enter/Space снова работает.
- **Предупреждение о карте и диалоги карты:** title check `0x30c9b0` передаёт
  ошибку в `0x30c7f8`; `0x30c894 → 0x309934 → 0x2bec40 → 0x11e830` читает
  штатный Circle (маска `0x2000` в `0x11e874`), Cross — отдельный cancel.
  У выбора карты/слота `0x30bd4c` такие же разные маски `0x30bee4` и `0x30bf68`;
  сообщения, использующие `0x14307c`, закрываются Circle или Cross (`0x1430a4`,
  `0x6000`). Start для этих подтверждений не требуется.
- **New Game / Load Game:** `0x2d3c04` вызывает тот же селектор `0x11e830`;
  только его return `1` разрешает действие (New Game `0x2d3c6c`, Load
  `0x2d3c9c → 0x30c3e0`, mode 2). Это не Start-only экраны.
- **Другие FMV:** для ручного skip остаётся назначенный Start (по умолчанию P
  или Start контроллера) с исходными guards; это не пауза и не обязательное
  действие при естественном окончании. Подмена не распространяется на них,
  другие игровые потребители Start или replay/state вне cold-start binding.

**Проверка.** `tests/test_fastboot_instrumentation.py::test_actual_retail_cli_and_production_hooks_with_real_module` читает из `AT1_PRIVATE_ROOT` только `retail-files/SLPS_256.04` и `generated/retail-2f0a3fe2-text-ascii`. Тест компилирует преобразованные AOT-юниты и адаптеры с исходниками и заголовками из [канонического runtime](../../upstream/runtime/runtime). Сравнивает Circle с настоящим Start по CPU/PC/SP, budget, delay slot, неизменным pad/RAM и cleanup. Проверяет отсутствие ввода, Cross, pictures 30/31, skip-lock, 1799/1800 title ticks, повтор после первого auto-skip, чужой caller/context, drift и cancel. Codec/free leaves заменены стендом; Card/Save/Load I/O, клавиатура и воспроизведение в окне требуют PLAYER на изолированном профиле.

**Как измерять загрузку.** Одна монотонная шкала с EE frame и stage identity: process entry → disc index/ELF → SDL/audio/GS init → первая показанная картинка/первый звук → logo/opening → skip или natural end → cleanup → первый *принятый* выбор меню. Отдельно New Game → первая управляемая сцена. Построение меню `L_002D3A00` не является принятым вводом. Для cold/warm A/B зафиксировать pack, тестовую карту, scale/backend, pacing, keymap и состояние cache. Итог `refresh / интервал звука` не покрывает время до первого звука, а `wait_sound_ms` включает pacing и menu hold. Исторические логи: [performance-and-fastboot.md в `981e2b3`](https://github.com/Xipong/ArTonelico-NativeRemaster/blob/981e2b3b28deb74fbc76b3248c32665a2d144fdf/docs/performance-and-fastboot.md); это не замеры текущего PLAYER.
