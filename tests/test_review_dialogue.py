"""Contract checks for evidence joins, deliberately no golden linguistic judgement."""

import json
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from review_dialogue import build_report, load_catalog, load_modelled, load_trace, main

TARGET = "Event/10.evd:dialogue/0"


def plan(epoch, source, instance=17, rows=("Первая строка.", "Вторая.")):
    scalars = ";".join(",".join(str(ord(c)) for c in row) for row in rows)
    return (f"kind=plan epoch={epoch} source={source} slot=0 id={TARGET} instance={instance} "
            f"rows={len(rows)} scalars={scalars} pens16=1280,640")


def box(epoch, source, instance=17):
    return (f"kind=box epoch={epoch} source={source} slot=0 id={TARGET} instance={instance} "
            "body=20,300,340,394 outer=20,277,360,394 name=220,280,340,307 "
            "name_frame=220,275,343,309 safe=8,8,632,440")


def ink(epoch, source):
    return (f"kind=ink epoch={epoch} source={source} slot=0 canvas=30,310,313,365 "
            "cell16=352,352 glyphs=1055,480,5000,100;1077,600,5000,100")


def display(epoch, source, output, shown=1):
    return (f"kind=compose epoch={epoch} source={source} output={output} "
            "drawable=640,360 viewport=0,0,640,360 raster=640,360 aspect=16,9 "
            "side_source=0 side_slot=- side_serial=0 side_dx=0",
            f"kind=present epoch={epoch} source={source} output={output} shown={shown}")


def log(path, *entries):
    path.write_text("unrelated log line\n" +
                    "".join(f"[at1-dialogue-review] {x}\n" for x in entries), encoding="utf-8")
    return path


def test_receipts_join_by_epoch_source_and_output(tmp_path):
    p = log(tmp_path / "v.log", plan(1, 42), box(1, 42), ink(1, 42), *display(1, 42, 3),
            plan(2, 42), box(2, 42, 18), ink(2, 42), *display(2, 42, 4, shown=0))
    report = build_report([load_trace("wide", p)], all_frames=True)
    a, b = report["observations"]
    assert a["evidence"] == "presented_source"
    assert a["plan"]["rows"] == ["Первая строка.", "Вторая."]
    assert a["plan"]["row_pen_advances16"] == [1280, 640]
    assert a["plan"]["adaptive_width_extra16"] is None
    assert a["ink"]["rows_by_exact_pen_y16"] == [{"text": "Пе", "y16": 5000}]
    assert a["ink"]["reveal_complete"] is None
    assert a["box"]["body_ltrb"] == [20, 300, 340, 394]
    assert a["presentation"]["viewport_xywh"] == [0, 0, 640, 360]
    assert b["evidence"] == "composed_source" and b["plan"] is None
    assert report["coverage"]["trace_issues"]["wide"]["mismatched_box_and_plan"] == 1
    assert report["coverage"]["presented_source_with_submitted_ink_ids"] == 1


def test_representative_prefers_observed_source_without_collapsing_coverage(tmp_path):
    p = log(tmp_path / "r.log", plan(1, 42), box(1, 42), ink(1, 42),
            plan(1, 43), box(1, 43), ink(1, 43), *display(1, 43, 4),
            plan(1, 44), box(1, 44), ink(1, 44))
    report = build_report([load_trace("wide", p)])
    assert report["coverage"]["source_frame_records"] == 3
    assert any(o["source"] == 43 and o["evidence"] == "presented_source" for o in report["observations"])
    assert report["review_policy"].endswith("no_semantic_verdict")
    assert all("pass" not in o and "fail" not in o for o in report["observations"])


def test_modelled_and_indexed_rows_do_not_count_as_presented(tmp_path):
    corpus = tmp_path / "catalog.jsonl"
    corpus.write_text(json.dumps({"id": TARGET, "evidence": "indexed_only"}) + "\n", encoding="utf-8")
    predictions = tmp_path / "model.jsonl"
    predictions.write_text(json.dumps({"id": TARGET, "evidence": "modelled",
                                       "rows": ["Первая строка.", "Вторая."], "profile": "nominal-a"})
                           + "\n", encoding="utf-8")
    output = tmp_path / "report.json"
    assert main(["--catalog", str(corpus), "--modelled", f"model={predictions}", "--out", str(output)]) == 0
    report = json.loads(output.read_text(encoding="utf-8"))
    assert report["observations"] == []
    assert report["coverage"]["modelled_layout_ids"] == 1
    assert report["coverage"]["catalog_dialogue_ids_without_live_box"] == 1
    assert report["coverage"]["presented_source_with_submitted_ink_ids"] == 0
    assert report["catalog_rows"] == list(load_catalog(corpus).values())
    assert load_modelled("model", predictions)[0]["model"] == "model"


def test_invalid_or_conflicting_receipts_are_visible(tmp_path):
    p = log(tmp_path / "bad.log", "kind=present epoch=1 source=42 output=7 shown=maybe")
    with pytest.raises(ValueError, match=r"bad.log:2: invalid presentation result"):
        load_trace("q", p)
    p = log(p, plan(1, 42), box(1, 42), box(1, 42, 18), *display(1, 42, 3))
    result = build_report([load_trace("q", p)])
    assert result["coverage"]["trace_issues"]["q"]["ambiguous_box"] == 1
    assert result["coverage"]["presented_source_with_submitted_ink_ids"] == 0


def test_plan_only_carries_forward_with_exact_native_instance(tmp_path):
    p = log(tmp_path / "sticky.log", plan(1, 41),
            box(1, 42), ink(1, 42), *display(1, 42, 3),
            box(1, 43, 18), ink(1, 43), *display(1, 43, 4),
            box(2, 42), ink(2, 42), *display(2, 42, 5))
    rs = {(x["epoch"], x["source"]): x for x in
          build_report([load_trace("r", p)], all_frames=True)["observations"]}
    assert rs[(1, 42)]["plan_source"] == 41
    assert rs[(1, 42)]["plan"]["rows"] == ["Первая строка.", "Вторая."]
    assert rs[(1, 43)]["plan"] is None
    assert rs[(2, 42)]["plan"] is None


def test_adaptive_width_allowance_does_not_replace_actual_box(tmp_path):
    p = log(tmp_path / "width.log", plan(1, 41) + " adaptive_width_extra16=88",
            box(1, 42), ink(1, 42), *display(1, 42, 3))
    observation = next(o for o in load_trace("wide", p).output if o["source"] == 42)
    assert observation["plan"]["adaptive_width_extra16"] == 88
    assert observation["box"]["body_ltrb"] == [20, 300, 340, 394]
    p = log(p, plan(1, 41) + " adaptive_width_extra16=-1")
    with pytest.raises(ValueError, match="invalid adaptive width allowance"):
        load_trace("wide", p)


def test_screenshot_must_be_logged_and_belong_to_presented_source(tmp_path):
    p = log(tmp_path / "capture.log", plan(1, 42), box(1, 42), ink(1, 42), *display(1, 42, 3))
    screenshot = tmp_path / "present_00042.ppm"
    screenshot.write_bytes(b"fixture")
    assert load_trace("wide", p, tmp_path).output[0]["capture"] is None
    with p.open("a", encoding="utf-8") as file:
        file.write("[present-capture] frame 42: saved (640x360 drawable, 640x360 source)\n")
    assert load_trace("wide", p, tmp_path).output[0]["capture"]["path"] == str(screenshot)


def test_model_comparison_checks_source_and_geometry_not_quality():
    item = dict(id=TARGET, profile="13cols", evidence="modelled", target_sha256="a",
                geometry={"width": 286}, backend="same font", rows=["Две строки.", "Текст."])
    a = dict(item, model="old")
    b = dict(item, model="new", rows=["Две", "строки. Текст."])
    result = build_report([], modelled=[a, b], compare=("old", "new"))["modelled_comparison"]
    assert result["identical"] == 0 and result["changed"][0]["row_count_delta"] == 0
    b["geometry"] = {"width": 300}
    result = build_report([], modelled=[a, b], compare=("old", "new"))["modelled_comparison"]
    assert result["incompatible"] == 1 and not result["changed"]
