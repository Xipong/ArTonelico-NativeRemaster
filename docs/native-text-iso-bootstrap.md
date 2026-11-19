# ISO-only bootstrap русского текста

## Контракт

`native/at1_text_bootstrap.cpp` при `from_disc=true` больше не требует извлечённых
`SLPS_256.04` и `RPK.BIN`. Сигнатура `configure_from_environment` и место её вызова
не меняются: EE owner передаёт **фактический `boot_elf`**, а runtime сохраняет уже
открытый диск на всё время синхронного `configure` до cold boot.

Путь ISO не открывается повторно и ресурсы не извлекаются:

1. Сохраняется `supports_elf(boot_elf)` до обращения к RPK.
2. `ps2::disc::is_open()` и `find("RPK.BIN")` дают источник только из открытого ISO.
   Отсутствующий, пустой или directory entry отвергается.
3. Полный sector extent проверяется относительно `sector_count()` и адресуемых
   32-битных LBA с 64-битной арифметикой.
4. `SourceReader.size` — точный размер RPK, без sector padding. Callback принимает
   смещение в **байтах RPK**, проверяет range без переполнения и обслуживает
   unaligned head/tail через один буфер 2048 байт. Aligned body читает прямо в
   выходной span; один `disc::read` ограничен 64 секторами / 128 KiB.
5. Вызывается API из `at1_text_source.hpp`:

   ```cpp
   configure(package, boot_elf, rpk_reader, mode, font, error);
   ```

   Core проверяет полный хеш ELF, привязку пакета к ELF/RPK/index и точные
   байты каждого переводимого EVD. Полный проход по RPK нужен только при
   импорте или отдельной проверке данных; это не serial-only guard.
   Отказ core или `disc::read == false` передаётся наверх, без fallback к extracted
   файлам и без продолжения с якобы включённым русским текстом.

Дополнительная память bootstrap не зависит от размера RPK. ISO/HD-пак, EVD/VM,
сохранения и архивные сборки эта работа не изменяет.

## Окружение

Без `PS2_AT1_TEXT_PACKAGE` bootstrap полностью инертен, включая ISO reader.
При включении по-прежнему обязательны абсолютный путь package, явный
`PS2_AT1_TEXT_MODE=present|observe` и `PS2_AT1_TEXT_PROPORTIONAL=0|1`.

`PS2_AT1_TEXT_FONT_PROFILE` сохраняет профили `mplus-rounded-medium` (default)
и `pt-serif-caption`. Bundled TTF разрешается относительно **native EXE**, не
cwd/ISO/source directory; абсолютный `PS2_AT1_TEXT_FONT` остаётся явным override.
Регистрация шрифта по умолчанию — `memory_private`, без системной установки.

**Для ISO `PS2_AT1_TEXT_SOURCE` не читается даже при наличии.** Нельзя подменить
реальные boot bytes/RPK извлечённой копией. Только direct-ELF legacy launch
(`from_disc=false`) продолжает требовать абсолютный `PS2_AT1_TEXT_SOURCE` и
пользуется прежним file API: `program` + `source/RPK.BIN`.

## Focused проверки

Новые файлы:

- `tests/native_text_bootstrap_test.cpp` — настоящий bootstrap с fake disc/core
  endpoints; заголовки runtime настоящие, runtime tree не изменяется.
- `tests/test_native_text_bootstrap.py` — сборка fixture в owned `AGENT_OUT_DIR`
  и независимые процессы с очищенным text environment, из постороннего cwd.

**13 unittest-методов / 24 native cases PASS** на shared Clang и отдельно GCC с
ASan/UBSan. Проверены ISO без SOURCE, точный переданный ELF span, большой
виртуальный RPK 1 360 000 123 байта без полной аллокации, aligned/unaligned/tail
ranges, отсутствие padding в результате и записи за span, EOF/overflow без I/O,
LBA/extent boundaries, unsupported/empty ELF, отсутствующий/пустой/directory RPK,
ошибки чтения/core без fallback, legacy route, инертный default, mode/metrics/font
settings и абсолютные UTF-8 paths. Исходный bootstrap на ISO-only case дал RED:
`PS2_AT1_TEXT_SOURCE requires an explicit absolute path`.

```sh
W=/home/xipong/agent-work-main
P="$W/projects/ArTonelicoNative"
"$W/scripts/agent-storage" run --task at1-iso-bootstrap -- \
  "$W/scripts/agent-python" "$P/tests/test_native_text_bootstrap.py"

"$W/scripts/agent-storage" run --task at1-iso-bootstrap-san -- \
  env CXX=/usr/bin/g++ AT1_BOOTSTRAP_SANITIZE=1 \
  "$W/scripts/agent-python" "$P/tests/test_native_text_bootstrap.py"
```

Отдельно **Windows llvm-mingw `-fsyntax-only -Wall -Wextra -Werror` PASS** для
изменённого production bootstrap с `native/` и настоящим
`private/runtime-desktop-v2/runtime/include` в include paths. Windows executable
и игра не запускались. Compact receipts относительно workspace:

```text
logs/agent-runs/at1-iso-bootstrap-red-0aadf621ae52495cad779da88b6ccd40/
logs/agent-runs/at1-iso-bootstrap-9437e697235b48e5a22f8445dd8b7cb3/
logs/agent-runs/at1-iso-bootstrap-san-0dcddcfc6b6c45559b80165b4fc77abb/
```

## Передача parent

Перенести **после согласованного handoff** только canonical bootstrap `.cpp/.hpp`
в соответствующие runtime `src/` и `include/`; предоставить там также parent-owned
`at1_text_source.hpp` и реализацию overload. Обновление build/source/package
bindings, launcher и игровые проверки принадлежат parent, здесь не выполнялись.

В прочитанном `native/port_launcher.cpp:393–408` пока остаётся обязательный
`text_source` и проверка extracted ELF/RPK: это отдельный blocker публичного
launcher, не причина ослаблять bootstrap. Historical patch/binding fixtures
проверяют frozen/mirrored bytes; до parent staging/rebinding текущего runtime
их нельзя выдавать за пройденные после этой delta.

Fake core в focused suite не доказывает реальные SHA-256/package/font admission
или отрисовку. В текущем runtime `disc::read` возвращает true даже при **частичном
ненулевом чтении**, дополняя хвост нулями (`runtime/src/disc.cpp:172–193`). Extent
check исключает заявленный выход за исходный размер диска; повреждение/усечение
переводимого EVD должно по-прежнему отвергаться побайтовой сверкой в core.
Для проверки остальных данных используют offline-валидатор. Reader сохраняет только
extent, поэтому диск нельзя менять/закрывать параллельно с конфигурацией.
