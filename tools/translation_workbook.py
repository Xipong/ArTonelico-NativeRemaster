#!/usr/bin/env python3
"""Source-bound AT1 translator XLSX: ordinary Unicode in, typed overlay out.

Requires openpyxl, not Excel. Never rewrites game files or an existing output.
See ../localization/WORKBOOK.md (Russian translator/operator guide).
"""
from __future__ import annotations

import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import re
import sys
import unicodedata
import zipfile
import xml.etree.ElementTree as ET

from openpyxl import Workbook, load_workbook
from openpyxl.cell import WriteOnlyCell
from openpyxl.styles import Alignment, Font, PatternFill, Protection
from openpyxl.utils import get_column_letter
from openpyxl.workbook.protection import WorkbookProtection

try:
    from . import artonelico_resources as at
except ImportError:
    import artonelico_resources as at

FORMAT = "artonelico-translator-workbook-v1"
TRANSLATION = "Перевод"
REFERENCE = "Без текста"
HELP = "Инструкция"
META = "_Источник"
SHEETS = [TRANSLATION, REFERENCE, HELP, META]
HEADERS = (
    "Японский — сегмент", "Русский — пусто = оригинал", "Заметка переводчика",
    "Событие", "Тип", "Группа выбора", "Запись", "Часть текста",
    "Предыдущая запись / вариант", "Полная исходная запись", "Следующая запись / вариант",
    "ID сегмента — не изменять",
)
REFERENCE_HEADERS = ("ID записи", "Событие", "Тип", "Группа выбора", "Запись", "Защищённое содержимое")
HELP_ROWS = (
    ("Работа с переводом", "Ar tonelico I: японский retail → русский. Это заготовка, не готовый перевод."),
    ("Что редактировать", "На листе «Перевод» редактируйте только светло-жёлтые столбцы B (русский) и C (заметки). Обычный Unicode; кодировки, байты и ID вводить не нужно."),
    ("Пустой русский", "Пустая ячейка B оставляет именно этот исходный сегмент без изменения. Пробелы не удаляются. Удаление текста пустой ячейкой не поддерживается."),
    ("Одна строка = часть текста", "Одна исходная запись может занимать несколько строк. Защищённые ASCII/управляющие фрагменты между ними переводчик не редактирует; импорт берёт их из исходного каталога."),
    ("Контекст", "Столбцы I–K показывают исходный контекст и маркеры ⟦ASCII: …⟧. Это справка, не текст для копирования в перевод. Не приписывайте маркерам неизвестный смысл."),
    ("Порядок", "Предыдущая/следующая — порядок в файле внутри реплик события или одной группы выбора, а НЕ доказанный порядок исполнения и НЕ идентификация говорящего."),
    ("Несколько строк", "Alt+Enter в B разрешён. При импорте CRLF/CR/LF преобразуются в Unicode U+2028 (разделитель строк), совместимый с проверкой typed overlay. Остальной текст не нормализуется. Поддержку переноса в игре проверяют отдельно."),
    ("Формул нет", "Все ячейки имеют текстовый формат. Текст, начинающийся с =, +, - или @, допустим ТОЛЬКО как строка. Импорт отклоняет настоящие формулы, числа, даты, ошибки и логические значения; никогда не вычисляет их."),
    ("Заметки", "C — свободный контекст/вопросы переводчика, в том числе многострочные. Заметки остаются в XLSX и НЕ попадают в игровой overlay. Не удаляйте XLSX после импорта."),
    ("Фильтр и сортировка", "Фильтр доступен в заголовке. Для сортировки сначала снимите защиту листа (пароля нет), сортируйте ВСЮ таблицу A:L с заголовком, затем при желании включите защиту. Импорт связывает строки по ID, не по номеру строки."),
    ("Защита от ошибок", "Защита листов/структуры не является безопасностью или шифрованием. Не редактируйте источник, ID, заголовки и служебные листы: импорт сверяет их с заново прочитанным обязательным каталогом."),
    ("Не удаляйте строки", "Все исходные текстовые сегменты должны остаться ровно по одному разу. Неизвестные, повторные, пропавшие строки, иной каталог/сборка и изменённый источник отклоняются."),
    ("Без текста", "На листе «Без текста» находятся исходные записи без разрешённых text-сегментов. Они не пропали: их ASCII/управляющее содержимое защищено целиком и не переводится этим инструментом."),
    ("Размер текста", "Длинный русский текст разрешён без ограничения размером японской строки в байтах. Ограничение контейнера XLSX — 32 767 единиц UTF-16 на ячейку. Вёрстка, шрифт и runtime-fit проверяются отдельно."),
    ("Оригинал важнее подсказки", "Японский источник авторитетен. Английский prototype здесь не выдаётся за перевод или утверждённую терминологию. Утверждённый глоссарий в эту заготовку не подставлен."),
    ("Импорт", "Нужны ЭТОТ XLSX и ТОТ ЖЕ исходный JSON-каталог. Результат — новый source-bound overlay JSON. Оригинальные ELF/RPK/EVD не изменяются. Существующие выходные файлы не перезаписываются."),
    ("Граница результата", "Технический импорт и compile_overlay проверяют структуру и источник, но не смысл перевода, покрытие шрифта, внешний вид, перенос U+2028 или работу в игровом кадре."),
)
MAX_CELL_UNITS = 32767
SHA256 = re.compile(r"[0-9a-f]{64}\Z")


def _check_text(value: str, label: str, *, multiline: bool = False) -> str:
    if not isinstance(value, str):
        raise at.FormatError(f"{label}: expected Unicode text, not a number/date/formula")
    try:
        units = len(value.encode("utf-16-le", errors="strict")) // 2
    except UnicodeEncodeError as exc:
        raise at.FormatError(f"{label}: invalid Unicode") from exc
    if units > MAX_CELL_UNITS:
        raise at.FormatError(f"{label}: XLSX cell exceeds {MAX_CELL_UNITS} UTF-16 units")
    allowed = "\r\n" if multiline else ""
    if any((ord(c) < 32 or 0x7f <= ord(c) < 0xa0) and c not in allowed for c in value):
        raise at.FormatError(f"{label}: unsupported control character")
    return value


def _catalog(path: Path) -> tuple[dict, str]:
    # The byte hash binds the exact original catalog, not hidden workbook claims.
    raw = path.read_bytes()
    def unique(pairs):
        out = {}
        for key, value in pairs:
            if key in out:
                raise at.FormatError(f"Duplicate catalog JSON key: {key}")
            out[key] = value
        return out
    catalog = json.loads(raw.decode("utf-8"), object_pairs_hook=unique)
    if not isinstance(catalog, dict) or catalog.get("format") != at.CATALOG_FORMAT:
        raise at.FormatError("Unsupported source catalog")
    binding = catalog.get("binding")
    if (not isinstance(binding, dict)
            or set(binding) != {"serial", "elf_sha256", "rpk_sha256", "index_sha256"}
            or not isinstance(binding["serial"], str)
            or not re.fullmatch(r"SL[A-Z][A-Z]_\d{3}\.\d{2}", binding["serial"])
            or any(not isinstance(binding[k], str) or not SHA256.fullmatch(binding[k])
                   for k in ("elf_sha256", "rpk_sha256", "index_sha256"))):
        raise at.FormatError("Invalid catalog build binding")
    resources = catalog.get("resources")
    records = catalog.get("records")
    if not isinstance(resources, list) or not isinstance(records, list):
        raise at.FormatError("Catalog resources/records must be lists")
    by_resource = {}
    for resource in resources:
        if not isinstance(resource, dict) or not isinstance(resource.get("name"), str):
            raise at.FormatError("Invalid catalog resource")
        name = at.safe_name(resource["name"])
        if name in by_resource:
            raise at.FormatError(f"Duplicate catalog resource: {name}")
        if not isinstance(resource.get("sha256"), str) or not SHA256.fullmatch(resource["sha256"]):
            raise at.FormatError(f"Invalid resource hash: {name}")
        by_resource[name] = resource
    seen = set()
    counts = Counter()
    for row in records:
        if not isinstance(row, dict) or not isinstance(row.get("id"), str):
            raise at.FormatError("Invalid catalog record")
        key = row["id"]
        if key in seen:
            raise at.FormatError(f"Duplicate catalog record: {key}")
        seen.add(key)
        resource = by_resource.get(row.get("resource"))
        if resource is None or row.get("resource_sha256") != resource["sha256"]:
            raise at.FormatError(f"Catalog resource/hash drift: {key}")
        record = row.get("record")
        match = re.fullmatch(r"dialogue/(0|[1-9]\d*)|choice/(0|[1-9]\d*)/(0|[1-9]\d*)", record or "")
        if (not match or key != f"{row['resource']}:{record}"
                or row.get("kind") != record.split("/")[0]):
            raise at.FormatError(f"Catalog identity drift: {key}")
        header = row.get("header_words")
        if (not isinstance(header, list) or len(header) != (5 if row["kind"] == "dialogue" else 2)
                or any(type(n) is not int or not 0 <= n <= 0xffffffff for n in header)
                or (row["kind"] == "choice" and header != [int(n) for n in record.split("/")[1:]])
                or type(row.get("text_offset")) is not int or row["text_offset"] < 0):
            raise at.FormatError(f"Catalog header drift: {key}")
        try:
            value = bytes.fromhex(row["raw_hex"])
            source = value[:-1].decode("cp932", errors="strict")
        except (KeyError, TypeError, ValueError, UnicodeError) as exc:
            raise at.FormatError(f"Invalid catalog bytes: {key}") from exc
        if (not value or value[-1] != 0 or b"\0" in value[:-1] or value.hex() != row["raw_hex"]
                or at.digest(value) != row.get("source_sha256") or source != row.get("source_text")
                or at.text_segments(source) != row.get("segments")
                or unicodedata.normalize("NFKC", source) != row.get("display_nfkc")):
            raise at.FormatError(f"Catalog source/typed segment drift: {key}")
        counts[row["resource"]] += 1
    if any(type(r.get("records")) is not int or r["records"] != counts[name]
           for name, r in by_resource.items()):
        raise at.FormatError("Catalog resource record counts disagree")
    return catalog, hashlib.sha256(raw).hexdigest()


def _context(row: dict) -> str:
    parts = []
    for seg in row["segments"]:
        if seg["kind"] == "text":
            parts.append(seg["text"])
        else:
            ascii_text = bytes.fromhex(seg["hex"]).decode("ascii")
            readable = "".join(c if 32 <= ord(c) < 127 else f"\\u{ord(c):04x}" for c in ascii_text)
            parts.append(f"⟦ASCII: {readable}⟧")
    return "".join(parts)


def _layout(catalog: dict, catalog_sha256: str) -> tuple[dict, dict, dict]:
    groups = defaultdict(list)
    for row in catalog["records"]:
        group = row["record"].split("/")[1] if row["kind"] == "choice" else ""
        groups[(row["resource"], row["kind"], group)].append(row)
    adjacent = {}
    for rows in groups.values():
        for i, row in enumerate(rows):
            adjacent[row["id"]] = (_context(rows[i - 1]) if i else "",
                                    _context(rows[i + 1]) if i + 1 < len(rows) else "")
    editable, reference = {}, {}
    dialogue_rows = choice_rows = 0
    for row in catalog["records"]:
        group = row["record"].split("/")[1] if row["kind"] == "choice" else ""
        text_parts = [(i, seg) for i, seg in enumerate(row["segments"]) if seg["kind"] == "text"]
        if not text_parts:
            reference[row["id"]] = (row["id"], row["resource"], row["kind"], group, row["record"], _context(row))
        for ordinal, (i, seg) in enumerate(text_parts, 1):
            segment_id = f"{row['id']}#text/{i}"
            previous, following = adjacent[row["id"]]
            editable[segment_id] = (seg["text"], "", "", row["resource"], row["kind"], group,
                                    row["record"], f"{ordinal}/{len(text_parts)}", previous,
                                    _context(row), following, segment_id)
            dialogue_rows += row["kind"] == "dialogue"
            choice_rows += row["kind"] == "choice"
    stats = {"records": len(catalog["records"]), "resources": len(catalog["resources"]),
             "dialogue_records": sum(r["kind"] == "dialogue" for r in catalog["records"]),
             "choice_records": sum(r["kind"] == "choice" for r in catalog["records"]),
             "text_segment_rows": len(editable), "dialogue_segment_rows": dialogue_rows,
             "choice_segment_rows": choice_rows, "records_without_text": len(reference),
             "records_with_text": len(catalog["records"]) - len(reference),
             "opaque_segments": sum(s["kind"] == "opaque_ascii" for r in catalog["records"] for s in r["segments"])}
    meta = {"format": FORMAT, "catalog_sha256": catalog_sha256,
            **catalog["binding"], **{k: str(v) for k, v in stats.items()},
            "blank_target": "keep-original-segment", "multiline": "CRLF/CR/LF-to-U+2028",
            "notes": "workbook-only-not-overlay", "original_files_written": "false"}
    return editable, reference, {"stats": stats, "meta": meta}


def _append(sheet, values, *, header=False, editable=(), band=False):
    cells = []
    for col, value in enumerate(values, 1):
        value = _check_text(value, f"{sheet.title} column {col}", multiline=True)
        cell = WriteOnlyCell(sheet, value=value)
        # openpyxl normally interprets '=...' as a formula: force string explicitly.
        cell.data_type = "s"
        cell.number_format = "@"
        cell.alignment = Alignment(vertical="top", wrap_text=True)
        cell.font = Font(name="Calibri", size=11, color="FFFFFF" if header else "172B3A", bold=header)
        cell.fill = PatternFill("solid", fgColor=("20485E" if header else "FFF2CC" if col in editable
                                                  else "EDF3F7" if band else "FFFFFF"))
        cell.protection = Protection(locked=col not in editable)
        cells.append(cell)
    sheet.append(cells)


def _sheet(workbook, title, widths, *, filter_ref=None, freeze="A2"):
    sheet = workbook.create_sheet(title)
    sheet.freeze_panes = freeze
    sheet.sheet_view.showGridLines = False
    sheet.sheet_properties.pageSetUpPr.fitToPage = True
    sheet.sheet_format.defaultRowHeight = 48 if title == TRANSLATION else 36
    for col, width in enumerate(widths, 1):
        sheet.column_dimensions[get_column_letter(col)].width = width
    if filter_ref:
        sheet.auto_filter.ref = filter_ref
    sheet.protection.sheet = True
    sheet.protection.autoFilter = False  # False means the operation is allowed.
    sheet.protection.sort = False
    sheet.protection.selectLockedCells = False
    sheet.protection.selectUnlockedCells = False
    return sheet


def export_workbook(catalog_path: Path, output: Path) -> dict:
    catalog_path, output = Path(catalog_path), Path(output)
    if output.suffix.lower() != ".xlsx":
        raise at.FormatError("Workbook output must end in .xlsx")
    catalog, sha = _catalog(catalog_path)
    rows, reference, info = _layout(catalog, sha)
    # Validate before opening output, since openpyxl silently truncates long cells.
    for values in [HEADERS, REFERENCE_HEADERS, *HELP_ROWS, *info["meta"].items()]:
        for value in values:
            _check_text(value, "Workbook field", multiline=True)
    for values in (*rows.values(), *reference.values()):
        for value in values:
            _check_text(value, "Catalog display field", multiline=True)
    output = at.new_output(output)
    wb = Workbook(write_only=True)
    wb.security = WorkbookProtection(lockStructure=True)
    sheet = _sheet(wb, TRANSLATION, [38, 52, 36, 22, 14, 14, 20, 13, 45, 60, 45, 53],
                   filter_ref=f"A1:L{len(rows) + 1}", freeze="D2")
    _append(sheet, HEADERS, header=True)
    for i, values in enumerate(rows.values()):
        _append(sheet, values, editable=(2, 3), band=bool(i % 2))
    sheet = _sheet(wb, REFERENCE, [52, 24, 14, 16, 24, 90], filter_ref=f"A1:F{len(reference) + 1}")
    _append(sheet, REFERENCE_HEADERS, header=True)
    for i, values in enumerate(reference.values()):
        _append(sheet, values, band=bool(i % 2))
    sheet = _sheet(wb, HELP, [30, 145])
    sheet.sheet_format.defaultRowHeight = 65
    _append(sheet, ("Раздел", "Как пользоваться"), header=True)
    for i, values in enumerate(HELP_ROWS):
        _append(sheet, values, band=bool(i % 2))
    sheet = _sheet(wb, META, [32, 85])
    for values in info["meta"].items():
        _append(sheet, values)
    sheet.sheet_state = "veryHidden"
    wb.active = 2
    # Exclusive open, including race/symlink protection against overwrites.
    created = False
    try:
        with output.open("xb") as stream:
            created = True
            wb.save(stream)
    except Exception:
        if created:
            output.unlink(missing_ok=True)
        raise
    finally:
        wb.close()
    return {"format": FORMAT, "catalog_sha256": sha, "binding": catalog["binding"],
            **info["stats"], "translated_segment_rows": 0, "output": str(output),
            "workbook_sha256": at.file_digest(output), "original_files_written": False}


def _inspect_package(path: Path):
    # No calculation, macros, embedded programs, external links or formula caches.
    with zipfile.ZipFile(path) as archive:
        names = archive.namelist()
        if len(names) != len(set(names)):
            raise at.FormatError("Duplicate XLSX package member")
        if any("vba" in name.lower() or name.startswith(("xl/externalLinks/", "xl/embeddings/")) for name in names):
            raise at.FormatError("Macros, embedded objects and external links are unsupported")
        for name in names:
            if not (name.startswith("xl/worksheets/") and name.endswith(".xml") or name.endswith(".rels")):
                continue
            with archive.open(name) as stream:
                for _, elem in ET.iterparse(stream, events=("end",)):
                    tag = elem.tag.rsplit("}", 1)[-1]
                    if tag in {"f", "formula", "formula1", "formula2", "hyperlink"}:
                        raise at.FormatError(f"Formulas/hyperlinks are unsupported: {name}")
                    if tag == "Relationship" and elem.get("TargetMode") == "External":
                        raise at.FormatError("External relationships are unsupported")
                    elem.clear()


def _read_rows(sheet, width, expected_count):
    # Ignore potentially stale dimensions after sorting in another spreadsheet app.
    sheet.reset_dimensions()
    count = 0
    for cells in sheet.iter_rows():
        values = []
        for cell in cells:
            value = cell.value
            if value is not None:
                if cell.data_type not in {"s", "inlineStr"} or not isinstance(value, str):
                    raise at.FormatError(f"{sheet.title}!{cell.coordinate}: formula/unsupported value type")
                _check_text(value, f"{sheet.title}!{cell.coordinate}", multiline=True)
            values.append(value if value is not None else "")
        # Harmless trailing empty formatting is allowed, but empty identity rows aren't.
        if not any(values):
            continue
        if any(values[width:]):
            raise at.FormatError(f"Unexpected extra columns: {sheet.title}")
        count += 1
        if count > expected_count:
            raise at.FormatError(f"Unexpected extra rows: {sheet.title}")
        yield tuple((values + [""] * width)[:width])


def _fixed_rows(sheet, expected):
    actual = list(_read_rows(sheet, len(expected[0]) if expected else 1, len(expected)))
    if actual != expected:
        raise at.FormatError(f"Workbook source/help/meta drift: {sheet.title}")


def read_workbook(catalog_path: Path, workbook_path: Path) -> tuple[dict, dict]:
    """Validate against the required original catalog; return overlay and receipt.

    Editable notes stay in XLSX. Blank targets do not create overlay entries.
    No original source bytes or opaque segments are ever taken from the workbook.
    """
    catalog_path, workbook_path = Path(catalog_path), Path(workbook_path)
    catalog, sha = _catalog(catalog_path)
    expected, reference, info = _layout(catalog, sha)
    _inspect_package(workbook_path)
    wb = load_workbook(workbook_path, read_only=True, data_only=False, keep_links=False)
    try:
        if set(wb.sheetnames) != set(SHEETS) or len(wb.sheetnames) != len(SHEETS):
            raise at.FormatError("Missing/unknown/duplicate workbook sheets")
        if wb.defined_names:
            raise at.FormatError("Defined names are unsupported")
        _fixed_rows(wb[HELP], [("Раздел", "Как пользоваться"), *HELP_ROWS])
        _fixed_rows(wb[META], list(info["meta"].items()))
        seen_reference = set()
        reference_header_seen = False
        for i, values in enumerate(_read_rows(wb[REFERENCE], 6, len(reference) + 1)):
            if i == 0:
                reference_header_seen = True
                if values != REFERENCE_HEADERS:
                    raise at.FormatError("Reference headers changed")
                continue
            key = values[0]
            if key in seen_reference or key not in reference or values != reference[key]:
                raise at.FormatError(f"Reference duplicate/unknown/source drift: {key}")
            seen_reference.add(key)
        if not reference_header_seen or seen_reference != reference.keys():
            raise at.FormatError("Missing reference rows/header")
        seen = set()
        targets = {}
        records = {row["id"]: row for row in catalog["records"]}
        translated = notes = multiline = 0
        header_seen = False
        for values in _read_rows(wb[TRANSLATION], len(HEADERS), len(expected) + 1):
            if not header_seen:
                header_seen = True
                if values != HEADERS:
                    raise at.FormatError("Translation headers changed")
                continue
            key = values[-1]
            if key in seen or key not in expected:
                raise at.FormatError(f"Duplicate/unknown segment ID: {key}")
            seen.add(key)
            fixed = expected[key]
            if any(values[i] != fixed[i] for i in range(len(HEADERS)) if i not in (1, 2)):
                raise at.FormatError(f"Source/identity/context drift: {key}")
            notes += bool(values[2])
            target = values[1]
            if target == "":
                continue
            record_id, index = key.rsplit("#text/", 1)
            original = records[record_id]
            if record_id not in targets:
                targets[record_id] = {"source_sha256": original["source_sha256"],
                                      "segments": [dict(s) for s in original["segments"]]}
            if "\r" in target or "\n" in target:
                multiline += 1
                target = target.replace("\r\n", "\n").replace("\r", "\n").replace("\n", "\u2028")
            targets[record_id]["segments"][int(index)] = {"kind": "text", "text": target}
            translated += 1
        if not header_seen or seen != expected.keys():
            raise at.FormatError(f"Missing text segment rows: expected {len(expected)}, got {len(seen)}")
        overlay = {"format": at.OVERLAY_FORMAT, "binding": dict(catalog["binding"]), "targets": targets}
        # Both typed validation and the exact consumer seam, without byte-fit limits.
        for record_id, target in targets.items():
            at.validate_segments(records[record_id]["segments"], target["segments"])
        compiled = at.compile_overlay(catalog, overlay)
        receipt = {"format": FORMAT, "catalog_sha256": sha, "binding": catalog["binding"],
                   **info["stats"], "translated_segment_rows": translated,
                   "target_records": len(compiled["targets"]), "note_rows": notes,
                   "multiline_rows_encoded_as_U2028": multiline,
                   "workbook_sha256": at.file_digest(workbook_path),
                   "compile_overlay_passed": True, "original_files_written": False,
                   "runtime_fit_checked": False, "translation_approved": False}
        return overlay, receipt
    finally:
        wb.close()


def import_workbook(catalog_path: Path, workbook_path: Path, output: Path) -> dict:
    output = Path(output)
    if output.suffix.lower() != ".json":
        raise at.FormatError("Overlay output must end in .json")
    output = at.new_output(output)
    overlay, receipt = read_workbook(catalog_path, workbook_path)
    at.save_json(output, overlay)
    return {**receipt, "output": str(output), "overlay_sha256": at.file_digest(output)}


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("export", "import"):
        command = sub.add_parser(name)
        command.add_argument("--catalog", type=Path, required=True, help="Required exact original source catalog")
        command.add_argument("--out", type=Path, required=True, help="New file outside project source")
        if name == "import":
            command.add_argument("--workbook", type=Path, required=True)
    command = sub.add_parser("export-installed", help="Export the full event workbook from a native PLAYER install (Linux/WSL)")
    command.add_argument("--game-data", type=Path, required=True, help="Native game-data with boot.elf and assets/rpk")
    command.add_argument("--catalog-out", type=Path, required=True, help="New source catalog JSON required for later import")
    command.add_argument("--out", type=Path, required=True, help="New translation workbook XLSX")
    args = parser.parse_args(argv)
    try:
        if args.command == "export-installed":
            catalog_out = at.new_output(args.catalog_out, args.game_data)
            workbook_out = at.new_output(args.out, args.game_data)
            if catalog_out.suffix.lower() != ".json" or workbook_out.suffix.lower() != ".xlsx":
                raise at.FormatError("Expected .json catalog and .xlsx workbook outputs")
            at.save_json(catalog_out, at.InstalledSource(args.game_data).catalog())
            result = export_workbook(catalog_out, workbook_out) | {"catalog": str(catalog_out)}
        else:
            result = (export_workbook(args.catalog, args.out) if args.command == "export"
                      else import_workbook(args.catalog, args.workbook, args.out))
        print(json.dumps(result, ensure_ascii=False))
        return 0
    except (at.FormatError, OSError, ValueError, KeyError, TypeError, zipfile.BadZipFile, ET.ParseError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
