"""Real XLSX export/edit/import/compile tests; no Excel or private data needed."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import copy
from datetime import date
import json
import os
import struct
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET
import zipfile

from openpyxl import load_workbook

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests"))
# Reuse the evidenced source/index fixture, without changing its production tests.
from test_artonelico_resources import at, fake_elf
import translation_workbook as tw


def event(dialogues, choices):
    data = struct.pack("<I", len(dialogues))
    for i, text in enumerate(dialogues):
        raw = text.encode("cp932") + b"\0"
        data += struct.pack("<6I", i, 2, 3, 77, 0x1234FFFF, len(raw))
        data += raw + b"\xa5" * (4 - len(raw) % 4)
    data += struct.pack("<3I", 2, 0x7ffff028, 0x12345678)
    data += struct.pack("<2I", 1, 0x7ffff03f)
    data += struct.pack("<2I", 1, len(choices))
    for text in choices:
        raw = text.encode("cp932") + b"\0"
        data += struct.pack("<I", len(raw)) + raw + b"\0" * (4 - len(raw) % 4)
    return data


def set_string(cell, value):
    cell.value = value
    cell.data_type = "s"  # Deliberately literal, including '=' / DDE-like text.


def workbook_cli(action, catalog, out, workbook=None):
    args = [sys.executable, ROOT / 'tools/translation_workbook.py', action, '--catalog', catalog, '--out', out]
    if workbook:
        args.extend(['--workbook', workbook])
    result = subprocess.run(args, text=True, capture_output=True, timeout=40)
    if result.returncode:
        raise at.FormatError(result.stderr)
    return json.loads(result.stdout)


def read_export(catalog, workbook):
    with tempfile.TemporaryDirectory() as directory:
        overlay = Path(directory) / 'import.overlay.json'
        receipt = workbook_cli('import', catalog, overlay, workbook)
        return json.loads(overlay.read_bytes()), receipt


class TranslationWorkbookTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="at1-workbook-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.source = self.root / "source"
        self.source.mkdir()
        first = event(["最初CR次\r\n最後", "続き"], ["はい", "NO", "いいえ"])
        second = event(["ソフト"], [""])
        entries = [at.Entry("Event/1.evd", 0, len(first)), at.Entry("Event/2.evd", 1, len(second))]
        (self.source / "RPK.BIN").write_bytes(first + b"\0" * (2048 - len(first)) + second)
        (self.source / "SLPS_256.04").write_bytes(fake_elf(entries))
        self.catalog = at.Source(self.source).catalog()
        self.catalog_path = self.root / "catalog.json"
        at.save_json(self.catalog_path, self.catalog)
        self.workbook = self.root / "translate.xlsx"
        self.receipt = workbook_cli('export', self.catalog_path, self.workbook)
        self.original_hashes = {p.name: at.file_digest(p) for p in self.source.iterdir()}

    def edit(self, fn):
        wb = load_workbook(self.workbook, data_only=False)
        try:
            fn(wb)
            wb.save(self.workbook)
        finally:
            wb.close()

    def read(self):
        return read_export(self.catalog_path, self.workbook)

    def expect_rejected(self, pattern=None):
        with self.assertRaisesRegex(at.FormatError, pattern or "."):
            workbook_cli('import', self.catalog_path, self.root / "rejected.overlay.json", self.workbook)
        self.assertFalse((self.root / "rejected.overlay.json").exists())

    def test_export_record_vs_segment_counts_and_translator_affordances(self):
        self.assertEqual(self.receipt["records"], 7)
        self.assertEqual(self.receipt["text_segment_rows"], 7)
        self.assertEqual(self.receipt["records_with_text"], 5)
        self.assertEqual(self.receipt["records_without_text"], 2)
        self.assertEqual(self.receipt["opaque_segments"], 3)
        wb = load_workbook(self.workbook)
        self.addCleanup(wb.close)
        sheet = wb[tw.TRANSLATION]
        self.assertEqual(sheet.max_row - 1, 7)
        self.assertEqual(wb[tw.REFERENCE].max_row - 1, 2)
        self.assertEqual(sheet.freeze_panes, "D2")
        self.assertEqual(sheet.auto_filter.ref, "A1:L8")
        self.assertTrue(sheet.protection.sheet)
        self.assertIsNone(sheet.protection.password)
        self.assertFalse(sheet.protection.autoFilter)
        self.assertEqual(wb[tw.META].sheet_state, "veryHidden")
        self.assertTrue(wb.security.lockStructure)
        for row in sheet.iter_rows(min_row=2):
            self.assertTrue(row[0].protection.locked)
            self.assertFalse(row[1].protection.locked)
            self.assertFalse(row[2].protection.locked)
            self.assertTrue(row[-1].protection.locked)
            self.assertEqual(row[1].number_format, "@")
            self.assertTrue(row[1].alignment.wrap_text)
        self.assertIn("⟦ASCII: CR⟧", sheet["J2"].value)
        self.assertIn("\\u000d\\u000a", sheet["J2"].value)
        self.assertEqual(sheet["K2"].value, "続き")
        self.assertIn("最初", sheet["I5"].value)
        self.assertIn("⟦ASCII: NO⟧", sheet["K6"].value)
        self.assertNotIn("hex", " ".join(str(c.value) for row in sheet for c in row))

    def test_blank_export_import_compile_keeps_original_bytes(self):
        out = self.root / "blank.overlay.json"
        receipt = workbook_cli('import', self.catalog_path, out, self.workbook)
        overlay = at.load_json(out)
        compiled = at.compile_overlay(self.catalog, overlay)
        self.assertEqual(compiled["targets"], {})
        self.assertEqual(receipt["translated_segment_rows"], 0)
        self.assertTrue(receipt["compile_overlay_passed"])
        self.assertEqual(at.binary_targets(self.catalog, compiled), {})
        for _, evd in at.Source(self.source).events():
            self.assertEqual(at.rebuild_evd(evd), evd.raw)
        self.assertEqual(self.original_hashes, {p.name: at.file_digest(p) for p in self.source.iterdir()})

    def test_edit_sort_import_compile_long_multiline_unicode(self):
        text = "Длинная русская реплика с ёлкой и кавычками «так». " * 80 + "\nВторая строка 🦊"
        def change(wb):
            sheet = wb[tw.TRANSLATION]
            set_string(sheet["B2"], text)
            set_string(sheet["C2"], "Контекст переводчика\nНужно уточнить обращение.")
            set_string(sheet["B4"], "Конец")
            # Whole-row sort, not a positional ID assumption.
            rows = [tuple(c.value for c in row) for row in sheet.iter_rows(min_row=2)]
            for index, values in enumerate(reversed(rows), 2):
                for column, value in enumerate(values, 1):
                    if value is None:
                        sheet.cell(index, column).value = None
                    else:
                        set_string(sheet.cell(index, column), value)
        self.edit(change)
        out = self.root / "ru.overlay.json"
        result = workbook_cli('import', self.catalog_path, out, self.workbook)
        overlay = at.load_json(out)
        compiled = at.compile_overlay(self.catalog, overlay)
        target = compiled["targets"]["Event/1.evd:dialogue/0"]
        self.assertEqual(target["segments"][0]["text"], text.replace("\n", "\u2028"))
        self.assertEqual(target["segments"][2], self.catalog["records"][0]["segments"][2])
        self.assertEqual(target["segments"][4]["text"], "Конец")
        self.assertEqual([s for s in target["segments"] if s["kind"] == "opaque_ascii"],
                         [s for s in self.catalog["records"][0]["segments"] if s["kind"] == "opaque_ascii"])
        self.assertEqual(result["translated_segment_rows"], 2)
        self.assertEqual(result["target_records"], 1)
        self.assertEqual(result["note_rows"], 1)
        self.assertEqual(result["multiline_rows_encoded_as_U2028"], 1)
        self.assertNotIn("Контекст переводчика", out.read_text("utf-8"))
        self.assertFalse(result["runtime_fit_checked"])
        self.assertEqual(self.original_hashes, {p.name: at.file_digest(p) for p in self.source.iterdir()})

    def test_formula_looking_literal_text_roundtrips_without_formula_xml(self):
        values = ["=cmd|' /C calc'!A0", "+SUM(1,1)", "-1+2", "@SUM(A1)", "=Русский", "  "]
        def change(wb):
            for row, value in enumerate(values, 2):
                set_string(wb[tw.TRANSLATION].cell(row, 2), value)
        self.edit(change)
        overlay, receipt = self.read()
        actual = [s["text"] for target in overlay["targets"].values() for s in target["segments"] if s["kind"] == "text"]
        for value in values:
            self.assertIn(value, actual)
        self.assertEqual(receipt["translated_segment_rows"], len(values))
        with zipfile.ZipFile(self.workbook) as archive:
            for name in archive.namelist():
                if name.startswith("xl/worksheets/") and name.endswith(".xml"):
                    root = ET.fromstring(archive.read(name))
                    self.assertFalse(any(e.tag.rsplit("}", 1)[-1] == "f" for e in root.iter()))

    def test_actual_formula_rejected_in_every_sheet(self):
        original = self.workbook.read_bytes()
        for name, coordinate in [(tw.TRANSLATION, "B2"), (tw.TRANSLATION, "C2"), (tw.TRANSLATION, "A2"),
                                 (tw.META, "B1"), (tw.HELP, "B2"), (tw.REFERENCE, "F2")]:
            with self.subTest(sheet=name, cell=coordinate):
                self.workbook.write_bytes(original)
                self.edit(lambda wb: setattr(wb[name][coordinate], "value", "=1+1"))
                self.expect_rejected("Formula|formula")

    def test_unsupported_values_rejected_not_coerced(self):
        original = self.workbook.read_bytes()
        for value in [7, 1.5, True, date(2026, 1, 2), "#DIV/0!"]:
            for coordinate in ["B2", "C2", "L2"]:
                with self.subTest(value=value, cell=coordinate):
                    self.workbook.write_bytes(original)
                    self.edit(lambda wb: setattr(wb[tw.TRANSLATION][coordinate], "value", value))
                    self.expect_rejected("unsupported value")

    def test_source_identity_group_context_and_meta_tampering_rejected(self):
        original = self.workbook.read_bytes()
        for sheet, coordinate in [(tw.TRANSLATION, c) for c in ("A2", "D2", "E2", "F2", "G2", "H2", "I2", "J2", "K2", "L2")] + [
                (tw.META, "B1"), (tw.META, "B2"), (tw.HELP, "B2"), (tw.REFERENCE, "F2")]:
            with self.subTest(sheet=sheet, cell=coordinate):
                self.workbook.write_bytes(original)
                self.edit(lambda wb: set_string(wb[sheet][coordinate], "Подмена"))
                self.expect_rejected()

    def test_duplicate_unknown_missing_and_extra_rows_rejected(self):
        original = self.workbook.read_bytes()
        def duplicate(wb):
            wb[tw.TRANSLATION]["L3"] = wb[tw.TRANSLATION]["L2"].value
        def unknown(wb):
            wb[tw.TRANSLATION]["L2"] = "Event/999.evd:dialogue/0#text/0"
        def missing(wb):
            wb[tw.TRANSLATION].delete_rows(2)
        def extra(wb):
            wb[tw.TRANSLATION].append(["extra"])
        for fn in [duplicate, unknown, missing, extra]:
            with self.subTest(change=fn.__name__):
                self.workbook.write_bytes(original)
                self.edit(fn)
                self.expect_rejected()

    def test_missing_unknown_sheets_and_columns_rejected(self):
        original = self.workbook.read_bytes()
        for operation in [lambda wb: wb.remove(wb[tw.HELP]), lambda wb: wb.create_sheet("Unknown"),
                          lambda wb: set_string(wb[tw.TRANSLATION]["M2"], "Extra")]:
            self.workbook.write_bytes(original)
            self.edit(operation)
            self.expect_rejected()

    def test_missing_duplicate_reference_rows_rejected(self):
        original = self.workbook.read_bytes()
        for operation in [lambda wb: wb[tw.REFERENCE].delete_rows(2),
                          lambda wb: setattr(wb[tw.REFERENCE]["A3"], "value", wb[tw.REFERENCE]["A2"].value)]:
            self.workbook.write_bytes(original)
            self.edit(operation)
            self.expect_rejected()

    def test_exact_catalog_file_and_build_binding_required(self):
        original = self.catalog_path.read_bytes()
        # Semantically identical re-serialization is still a different bound file.
        self.catalog_path.write_text(json.dumps(self.catalog), encoding="utf-8")
        self.expect_rejected("meta drift")
        changed = copy.deepcopy(self.catalog)
        changed["binding"]["elf_sha256"] = "1" * 64
        self.catalog_path.write_text(json.dumps(changed), encoding="utf-8")
        self.expect_rejected("meta drift")
        self.catalog_path.write_bytes(original)
        self.read()

    def test_malformed_and_drifted_catalogs_rejected(self):
        original = self.catalog_path.read_bytes()
        changes = [lambda c: c["records"].append(copy.deepcopy(c["records"][0])),
                   lambda c: c["records"][0]["segments"][1].update(hex="4352ff"),
                   lambda c: c["records"][0].update(source_sha256="0" * 64),
                   lambda c: c["records"][0].update(source_text="Подмена"),
                   lambda c: c["records"][0].update(resource_sha256="0" * 64),
                   lambda c: c["records"][0].update(header_words=[True] * 5),
                   lambda c: c["resources"][0].update(records=99)]
        for mutate in changes:
            with self.subTest(change=mutate):
                changed = copy.deepcopy(self.catalog)
                mutate(changed)
                self.catalog_path.write_text(json.dumps(changed), encoding="utf-8")
                self.expect_rejected()
        self.catalog_path.write_text('{"format":"one","format":"two"}', encoding="utf-8")
        self.expect_rejected("Duplicate")
        self.catalog_path.write_bytes(original)

    def test_overwrite_refused_and_input_sources_unchanged(self):
        workbook_hash = at.file_digest(self.workbook)
        with self.assertRaises(at.FormatError):
            workbook_cli('export', self.catalog_path, self.workbook)
        self.assertEqual(at.file_digest(self.workbook), workbook_hash)
        output = self.root / "existing.json"
        output.write_text("KEEP", encoding="utf-8")
        with self.assertRaises(at.FormatError):
            workbook_cli('import', self.catalog_path, output, self.workbook)
        self.assertEqual(output.read_text(), "KEEP")
        with self.assertRaises(at.FormatError):
            workbook_cli('export', self.catalog_path, ROOT / "localization" / "forbidden.xlsx")
        self.assertEqual(self.original_hashes, {p.name: at.file_digest(p) for p in self.source.iterdir()})

    def test_multiline_crlf_and_cr_become_unicode_line_separators(self):
        self.edit(lambda wb: set_string(wb[tw.TRANSLATION]["B2"], "Первая\r\nВторая\rТретья\nЧетвёртая"))
        overlay, _ = self.read()
        text = overlay["targets"]["Event/1.evd:dialogue/0"]["segments"][0]["text"]
        self.assertEqual(text, "Первая\u2028Вторая\u2028Третья\u2028Четвёртая")
        at.compile_overlay(self.catalog, overlay)

    def test_unsupported_text_controls_rejected(self):
        original = self.workbook.read_bytes()
        for coordinate in ["B2", "C2"]:
            self.workbook.write_bytes(original)
            self.edit(lambda wb: set_string(wb[tw.TRANSLATION][coordinate], "Слово\tслово"))
            self.expect_rejected("control character")

    def test_container_cell_limit_checked_not_japanese_byte_budget(self):
        self.edit(lambda wb: set_string(wb[tw.TRANSLATION]["B2"], "я" * 32767))
        overlay, result = self.read()
        self.assertEqual(len(overlay["targets"]["Event/1.evd:dialogue/0"]["segments"][0]["text"]), 32767)
        self.assertEqual(result["target_records"], 1)
        # Inject XML directly: openpyxl itself silently truncates overlong writes.
        def overlong(data):
            root = ET.fromstring(data)
            ns = {"s": "http://schemas.openxmlformats.org/spreadsheetml/2006/main"}
            text = root.find(".//s:c[@r='B2']/s:is/s:t", ns)
            self.assertIsNotNone(text)
            text.text = "я" * 32768
            return ET.tostring(root, encoding="utf-8")
        self.rewrite_package("xl/worksheets/sheet1.xml", overlong)
        self.expect_rejected("UTF-16 units")

    def rewrite_package(self, name, transform):
        with zipfile.ZipFile(self.workbook) as archive:
            parts = [(n, archive.read(n)) for n in archive.namelist()]
        with zipfile.ZipFile(self.workbook, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            for n, data in parts:
                archive.writestr(n, transform(data) if n == name else data)

    def test_external_relationship_and_hyperlink_rejected(self):
        self.edit(lambda wb: setattr(wb[tw.TRANSLATION]["B2"], "hyperlink", "https://example.com"))
        self.expect_rejected("unsupported")

    def test_no_trust_in_stale_dimensions_after_spreadsheet_sort(self):
        # A spreadsheet can preserve a stale dimension despite valid row data.
        self.rewrite_package("xl/worksheets/sheet1.xml", lambda data: data.replace(b'<sheetData>', b'<dimension ref="A1:A1"/><sheetData>', 1))
        _, receipt = self.read()
        self.assertEqual(receipt["text_segment_rows"], 7)

    def test_export_refuses_overlong_cells_instead_of_silent_truncation(self):
        source = self.root / "long-source"
        source.mkdir()
        payload = event(["長" * 32768], [])
        (source / "RPK.BIN").write_bytes(payload)
        (source / "SLPS_256.04").write_bytes(fake_elf([at.Entry("Event/long.evd", 0, len(payload))]))
        (source / "RPK.ID").write_text(f'{{ "Event/long.evd", 0, {len(payload)}, }},\n', encoding="ascii")
        catalog = self.root / "long-catalog.json"
        at.save_json(catalog, at.Source(source).catalog())
        output = self.root / "long.xlsx"
        with self.assertRaisesRegex(at.FormatError, "UTF-16 units"):
            workbook_cli('export', catalog, output)
        self.assertFalse(output.exists())

    def test_zero_record_catalog_still_requires_reference_header(self):
        catalog = copy.deepcopy(self.catalog)
        catalog["records"] = []
        catalog["resources"] = []
        path = self.root / "empty-catalog.json"
        at.save_json(path, catalog)
        workbook = self.root / "empty.xlsx"
        receipt = workbook_cli('export', path, workbook)
        self.assertEqual(receipt["text_segment_rows"], 0)
        self.assertEqual(read_export(path, workbook)[0]["targets"], {})
        wb = load_workbook(workbook)
        try:
            wb[tw.REFERENCE].delete_rows(1)
            wb.save(workbook)
        finally:
            wb.close()
        with self.assertRaisesRegex(at.FormatError, "header"):
            read_export(path, workbook)

    def test_cli_export_import_and_required_catalog(self):
        out = self.root / "cli.xlsx"
        result = subprocess.run([sys.executable, "-B", str(ROOT / "tools/translation_workbook.py"), "export",
                                 "--catalog", str(self.catalog_path), "--out", str(out)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout)["text_segment_rows"], 7)
        overlay_path = self.root / "cli.overlay.json"
        result = subprocess.run([sys.executable, "-B", str(ROOT / "tools/translation_workbook.py"), "import",
                                 "--catalog", str(self.catalog_path), "--workbook", str(out), "--out", str(overlay_path)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(at.load_json(overlay_path)["targets"], {})
        result = subprocess.run([sys.executable, "-B", str(ROOT / "tools/translation_workbook.py"), "import",
                                 "--workbook", str(out), "--out", str(self.root / "no-catalog.json")], capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse((self.root / "no-catalog.json").exists())


@unittest.skipUnless(os.environ.get("AT1_INSTALLED_GAME_DATA"), "set AT1_INSTALLED_GAME_DATA for the retail source check")
class InstalledWorkbookTests(unittest.TestCase):
    def test_all_installed_events_and_native_package_beyond_opening(self):
        from export_native_text_edits import export_edits

        installed = os.environ["AT1_INSTALLED_GAME_DATA"]
        with tempfile.TemporaryDirectory(prefix="at1-installed-workbook-") as temp:
            source, workbook, overlay, package = [Path(temp) / name for name in
                                                   ("retail-catalog.json", "translate.xlsx", "edit.json", "event-377.at1ru")]

            def tool(name, *args):
                result = subprocess.run([sys.executable, "-B", str(ROOT / "tools" / name), *map(str, args)],
                                        capture_output=True, text=True, timeout=180)
                self.assertEqual(result.returncode, 0, result.stderr)
                return json.loads(result.stdout)

            receipt = tool("translation_workbook.py", "export-installed", "--game-data", installed,
                           "--catalog-out", source, "--out", workbook)
            self.assertEqual(receipt["records"], 25346)
            self.assertEqual(receipt["text_segment_rows"], 37101)
            self.assertEqual(at.file_digest(source), "5638d3e85e96e155e94bb962d2510c02e588a1c77b2298c0b68421117146f12c")

            # Exercise a real non-opening EVD without publishing test prose.
            record = "Event/377.evd:dialogue/0"
            changed = {}
            wb = load_workbook(workbook)
            try:
                for row in wb[tw.TRANSLATION].iter_rows(min_row=2):
                    if row[11].value == f"{record}#text/0":
                        set_string(row[1], "Не открывается.")
                        changed[0] = row[0].value
                    if row[11].value == f"{record}#text/2":
                        set_string(row[1], "Наглухо заперто.")
                        changed[1] = row[0].value
                self.assertEqual(len(changed), 2)
                wb.save(workbook)
            finally:
                wb.close()
            tool("translation_workbook.py", "import", "--catalog", source, "--workbook", workbook, "--out", overlay)
            tool("compile_native_text_overlay.py", "--version", 3, "--installed-game-data", installed,
                 "--catalog", source, "--overlay", overlay, "--output", package)
            edits = export_edits(package.read_bytes()).splitlines()
            self.assertEqual([row for row in edits if row.startswith("Event/")],
                             [f"{record}\t0\tНе открывается.", f"{record}\t1\tНаглухо заперто."])


if __name__ == "__main__":
    unittest.main()
