#!/usr/bin/env python3
"""Turn opt-in native dialogue receipts into evidence for a reviewer, not a verdict."""

from __future__ import annotations

import argparse
from collections import Counter, defaultdict
from dataclasses import dataclass, field
import json
from pathlib import Path
import re
import sys

PREFIX = "[at1-dialogue-review] "
FORMAT = "at1-dialogue-review-v1"
ID = re.compile(r"Event/[0-9]+\.evd:dialogue/[0-9]+\Z")
CATALOG_ID = re.compile(r"Event/[0-9]+\.evd:(?:dialogue/[0-9]+|choice/[0-9]+/[0-9]+)\Z")
CAPTURE = re.compile(r"\[present-capture\] frame ([0-9]+): saved \(([0-9]+)x([0-9]+) drawable[,)]")
WORD = re.compile(r"[^\W\d_]+(?:[-‑][^\W\d_]+)*", re.UNICODE)


@dataclass
class Trace:
    label: str
    output: list = field(default_factory=list)
    issues: Counter = field(default_factory=Counter)


def integers(value: str, size: int) -> list[int] | None:
    if value == "-":
        return None
    parts = value.split(",")
    if len(parts) != size:
        raise ValueError(f"expected {size} coordinates: {value}")
    values = [int(x) for x in parts]
    if any(not -(1 << 31) <= x < (1 << 31) for x in values):
        raise ValueError("coordinate out of range")
    return values


def optional(fields: dict, key: str, size: int) -> list[int] | None:
    return integers(fields.get(key, "-"), size)


def number(fields: dict, key: str, default: int = 0) -> int:
    result = int(fields.get(key, default), 10) if key in fields else default
    if not -(1 << 63) <= result < (1 << 64):
        raise ValueError(f"{key} out of range")
    return result


def scalar(value: str) -> str:
    n = int(value)
    if n < 0 or n > 0x10ffff or 0xd800 <= n <= 0xdfff:
        raise ValueError("invalid Unicode scalar")
    return chr(n) if n else "\ufffd"


def parse_fields(line: str) -> dict:
    fields = {}
    for pair in line.split():
        key, sep, value = pair.partition("=")
        if not sep or not key or key in fields:
            raise ValueError("expected unique key=value fields")
        fields[key] = value
    return fields


def hints(rows: list[str]) -> list[str]:
    """These prompts are deliberately not assertions or a quality score."""
    if len(rows) < 2:
        return []
    last = rows[-1].strip()
    if not last:
        return ["empty_last_row"]
    words = WORD.findall(last)
    return ["short_last_row"] if len(words) <= 2 and len(last) * 2 < max(map(len, rows)) else []


def row_boundaries(rows: list[str]) -> list[dict]:
    return [{"after_row": i, "left": left.rstrip()[-48:], "right": right.lstrip()[:48],
             "after_terminal_mark": left.rstrip().endswith((".", "!", "?", "…")),
             "next_starts_lowercase": right.lstrip()[:1].islower()}
            for i, (left, right) in enumerate(zip(rows, rows[1:]), 1)]


def ink_record(f: dict) -> dict:
    # Preserve the producer order (including a glyph with an unusual bearing).
    # Equal baseline is a visual approximation of a row, not authored wrapping.
    glyphs = []
    grouped = defaultdict(list)
    for entry in f.get("glyphs", "-").split(";"):
        if not entry or entry == "-":
            continue
        ch, x, y, scale = entry.split(",")
        x, y, scale = integers(",".join((x, y, scale)), 3)
        glyph = {"text": scalar(ch), "x16": x, "y16": y, "scale": scale}
        glyphs.append(glyph)
        grouped[y].append(glyph["text"])
    native_rows = integers(f.get("rows", "-"), len(glyphs))
    if native_rows is not None and any(y < 0 for y in native_rows):
        raise ValueError("invalid native ink row")
    by_author_row = defaultdict(list)
    for i, g in zip(native_rows or (), glyphs):
        g["row"] = i
        by_author_row[i].append(g["text"])
    return {"route": f.get("route", "native_canvas"), "canvas_ltrb": optional(f, "canvas", 4),
            "cell16": optional(f, "cell16", 2), "glyphs": glyphs,
            "rows_by_native_row": [{"row": i, "text": "".join(g)} for i, g in sorted(by_author_row.items())],
            "rows_by_exact_pen_y16": [{"y16": y, "text": "".join(g)}
                                     for y, g in sorted(grouped.items())],
            "reveal_complete": f.get("complete") == "1" if "complete" in f else None}


def plan_record(f: dict) -> dict:
    wire = f["scalars"]
    planned_rows = number(f, "rows")
    if not 1 <= planned_rows <= 255:
        raise ValueError("invalid planned row count")
    rows = None
    if wire != "-":
        rows = ["".join(scalar(n) for n in row.split(",") if n)
                for row in wire.split(";")]
        if len(rows) != planned_rows:
            raise ValueError("planned row count does not match scalars")
    pens = integers(f.get("pens16", "-"), planned_rows)
    if pens is not None and any(x < 0 for x in pens):
        raise ValueError("planned pen advances must be nonnegative")
    extra = number(f, "adaptive_width_extra16") if "adaptive_width_extra16" in f else None
    if extra is not None and not 0 <= extra <= 65535:
        raise ValueError("invalid adaptive width allowance")
    return {"id": identity(f), "instance": f.get("instance"), "row_count": planned_rows,
            "rows": rows, "row_pen_advances16": pens, "adaptive_width_extra16": extra}


def identity(f: dict) -> str | None:
    if "id" in f:
        return f["id"] if ID.fullmatch(f["id"]) else None
    if "event" in f and "ordinal" in f:
        e, n = number(f, "event"), number(f, "ordinal")
        if 0 <= e < (1 << 31) and 0 <= n < (1 << 31):
            return f"Event/{e}.evd:dialogue/{n}"
    return None


def load_trace(label: str, path: Path, screenshots: Path | None = None) -> Trace:
    trace = Trace(label)
    flat = defaultdict(lambda: {"box": [], "ink": [], "plan": []})
    compositions = {}
    presents = {}
    captures = defaultdict(list)
    with path.open(encoding="utf-8", errors="replace") as stream:
        for i, line in enumerate(stream, 1):
            if not line.startswith(PREFIX):
                if screenshots and (saved := CAPTURE.match(line)):
                    source, w, h = map(int, saved.groups())
                    captures[source].append([w, h])
                continue
            try:
                f = parse_fields(line[len(PREFIX):])
                kind = f["kind"]
                source = number(f, "source")
                epoch = number(f, "epoch")
                if source <= 0 or epoch <= 0:
                    raise ValueError("source and epoch must be positive")
                if kind in {"box", "ink", "plan"}:
                    slot = f["slot"]
                    if kind == "box":
                        entry = {
                            "id": identity(f), "slot": slot, "instance": f.get("instance"),
                            "space": "source_ui_logical_640x448_before_side_shift",
                            "body_ltrb": optional(f, "body", 4), "outer_ltrb": optional(f, "outer", 4),
                            "name_ltrb": optional(f, "name", 4), "name_frame_ltrb": optional(f, "name_frame", 4),
                            "classic_safe_ltrb": optional(f, "safe", 4)}
                    elif kind == "ink":
                        entry = ink_record(f)
                    else:
                        entry = plan_record(f)
                    flat[(epoch, source, slot)][kind].append(entry)
                elif kind in {"compose", "present"}:
                    output = number(f, "output")
                    if output <= 0:
                        raise ValueError("output must be positive")
                    key = (epoch, source, output)
                    if kind == "compose":
                        entry = {
                            "output": output, "epoch": epoch,
                            "drawable_wh": optional(f, "drawable", 2),
                            "viewport_xywh": optional(f, "viewport", 4),
                            "raster_wh": optional(f, "raster", 2),
                            "aspect_wh": optional(f, "aspect", 2),
                            "side_source": number(f, "side_source"), "side_slot": f.get("side_slot"),
                            "side_dx": number(f, "side_dx"),
                            "side_serial": number(f, "side_serial"),
                        }
                        if key in compositions and compositions[key] != entry:
                            raise ValueError("conflicting compose receipt")
                        compositions[key] = entry
                    else:
                        if f.get("shown") not in {"0", "1"}:
                            raise ValueError("invalid presentation result")
                        value = f["shown"] == "1"
                        if key in presents and presents[key] != value:
                            raise ValueError("conflicting presentation receipt")
                        presents[key] = value
                else:
                    trace.issues["unknown_kind"] += 1
            except (KeyError, ValueError, UnicodeError) as error:
                raise ValueError(f"{path}:{i}: {error}") from error

    by_source = defaultdict(list)
    for key, composed in sorted(compositions.items(), key=lambda item: item[0][2]):
        epoch, source, output = key
        by_source[(epoch, source)].append(dict(composed, shown=presents.get(key)))
    # A translated plan is published once. Later frames can reuse it, but
    # only a matching native instance in the same epoch and slot owns it.
    registered = defaultdict(dict)
    for (epoch, source, slot), packet in flat.items():
        for plan in packet["plan"]:
            if plan["id"] and plan["instance"]:
                key = (epoch, slot, plan["id"], plan["instance"])
                registered[key][source] = plan if all(x == plan for x in packet["plan"]) else None
    epochs_by_source = defaultdict(set)
    for epoch, source, _ in flat:
        epochs_by_source[source].add(epoch)
    for (epoch, source, slot), packet in flat.items():
        # A conflicting receipt is not a license to pick a convenient box.
        entries = {}
        for role, records in packet.items():
            unique = list({json.dumps(x, ensure_ascii=False, sort_keys=True): x for x in records}.values())
            if len(unique) > 1:
                trace.issues[f"ambiguous_{role}"] += 1
            elif unique:
                entries[role] = unique[0]
        if "box" not in entries:
            trace.issues["no_box"] += 1
        onscreen = by_source.get((epoch, source), [])
        last_shown = next((p for p in reversed(onscreen) if p["shown"]), None)
        attached = last_shown or (onscreen[-1] if onscreen else None)
        if attached and (attached["side_slot"] != slot or attached["side_source"] != source):
            attached = {**attached, "side_source": 0, "side_dx": 0, "side_serial": 0}
        plan = entries.pop("plan", None)
        ink = entries.pop("ink", None)
        box = entries.get("box")
        plan_source = source if plan else None
        if plan and box and (plan["id"] != box["id"] or plan["instance"] != box["instance"]):
            trace.issues["mismatched_box_and_plan"] += 1
            plan, plan_source = None, None
        elif not plan and box and box["id"] and box["instance"] not in (None, "0"):
            candidates = registered[(epoch, slot, box["id"], box["instance"])]
            # Do not backfill a frame from a plan seen only after that frame.
            earlier = [n for n in candidates if n <= source]
            plan_source = max(earlier, default=None)
            if plan_source is not None:
                plan = candidates[plan_source]
                if plan is None:
                    plan_source = None
        rows = (plan or {}).get("rows") or []
        capture = None
        if (screenshots and last_shown and len(epochs_by_source[source]) == 1
                and captures[source] == [last_shown["drawable_wh"]]):
            path = screenshots / f"present_{source:05d}.ppm"
            if path.is_file():
                capture = {"path": str(path), "drawable_wh": last_shown["drawable_wh"],
                           "source": source, "kind": "exact_source_capture"}
        trace.output.append({
            "trace": label, "epoch": epoch, "source": source, "slot": slot,
            "id": (box or plan or {}).get("id"),
            "evidence": "presented_source" if last_shown else "composed_source" if attached else "layout_only",
            **entries, "ink": ink, "plan": plan, "plan_source": plan_source, "presentation": attached,
            "source_present_count": sum(p["shown"] is True for p in onscreen),
            "capture": capture,
            "line_boundaries": row_boundaries(rows) if rows else [],
            "review_prompts": hints(rows) if rows else [],
        })
    return trace


def presentation_rank(record: dict) -> tuple:
    ink, plan = record["ink"] or {}, record["plan"] or {}
    glyphs = ink.get("glyphs", [])
    rows = plan.get("rows") or []
    visible_chars = "".join(g["text"] for g in glyphs if not g["text"].isspace())
    planned_chars = "".join(c for row in rows for c in row if not c.isspace())
    return (record["evidence"] == "presented_source", bool(glyphs),
            bool(planned_chars and visible_chars == planned_chars), bool(record["capture"]),
            len(glyphs), record["source"])


def representative_records(records: list[dict]) -> list[dict]:
    selected = {}
    counts = Counter()
    for r in records:
        box, plan, shown = r.get("box") or {}, r["plan"] or {}, r["presentation"] or {}
        body = box.get("body_ltrb")
        size = (body[2] - body[0], body[3] - body[1]) if body else ()
        key = (r["trace"], r["epoch"], r["slot"], r["id"], box.get("instance"), size,
               tuple(plan.get("rows") or ()), tuple(shown.get("aspect_wh") or ()))
        counts[key] += 1
        if key not in selected or presentation_rank(r) > presentation_rank(selected[key]):
            selected[key] = r
    return [dict(r, source_samples=counts[key]) for key, r in selected.items()]


def read_jsonl(path: Path):
    with path.open(encoding="utf-8") as file:
        for i, line in enumerate(file, 1):
            if not line.strip():
                continue
            try:
                value = json.loads(line)
                if not isinstance(value, dict):
                    raise ValueError("JSON object required")
            except (ValueError, UnicodeError) as error:
                raise ValueError(f"{path}:{i}: {error}") from error
            yield value


def load_catalog(path: Path) -> dict:
    entries = {}
    for value in read_jsonl(path):
        id_ = value.get("id")
        if not isinstance(id_, str) or not CATALOG_ID.fullmatch(id_) or id_ in entries:
            raise ValueError(f"{path}: missing, unknown or duplicate catalog ID: {id_!r}")
        if value.get("evidence") != "indexed_only":
            raise ValueError(f"{path}: a catalog row must declare indexed_only evidence")
        entries[id_] = value
    return entries


def load_modelled(label: str, path: Path) -> list:
    records = []
    for value in read_jsonl(path):
        id_ = value.get("id")
        if not isinstance(id_, str) or not ID.fullmatch(id_) or value.get("evidence") != "modelled":
            raise ValueError(f"{path}: a modelled row needs a dialogue ID and modelled evidence")
        profile = value.get("profile")
        if not isinstance(profile, str) or not profile:
            raise ValueError(f"{path}: modelled row needs a named profile")
        rows = value.get("rows")
        if rows is not None and (not isinstance(rows, list) or not all(isinstance(s, str) for s in rows)):
            raise ValueError(f"{path}: modelled rows must be string lines or null")
        records.append(dict(value, model=label, line_boundaries=row_boundaries(rows) if rows else [],
                            review_prompts=hints(rows) if rows else []))
    return records


def compare_modelled(records: list[dict], before: str, after: str) -> dict:
    if before == after:
        raise ValueError("comparison lanes must be distinct")
    by_label = {before: {}, after: {}}
    for r in records:
        if r["model"] not in by_label:
            continue
        key = (r["id"], r.get("profile"))
        bucket = by_label[r["model"]]
        if key in bucket:
            raise ValueError(f"duplicate model variant: {r['model']} {key}")
        bucket[key] = r
    a, b = by_label[before], by_label[after]
    if not a or not b:
        raise ValueError("--compare-models needs both named lanes")
    change = []
    incompatible = 0
    same = 0
    for key in sorted(a.keys() & b.keys()):
        l, r = a[key], b[key]
        payload = l.get("target_sha256")
        if not payload or payload != r.get("target_sha256") or l.get("geometry") != r.get("geometry") or l.get("backend") != r.get("backend"):
            incompatible += 1
            continue
        if l.get("rows") == r.get("rows") and l.get("reason") == r.get("reason"):
            same += 1
            continue
        left_rows, right_rows = l.get("rows"), r.get("rows")
        change.append({"id": key[0], "profile": key[1],
                       "before_rows": left_rows, "after_rows": right_rows,
                       "row_count_delta": (len(right_rows)-len(left_rows)
                                           if left_rows is not None and right_rows is not None else None),
                       "before_failure": l.get("reason"), "after_failure": r.get("reason")})
    return {"before": before, "after": after, "identical": same,
            "incompatible": incompatible, "unpaired": len(a.keys() ^ b.keys()),
            "changed": change}



def build_report(traces: list[Trace], catalog: dict | None = None,
                 modelled: list[dict] | None = None, selected: set[str] | None = None,
                 all_frames: bool = False, compare: tuple[str, str] | None = None) -> dict:
    live = [item for trace in traces for item in trace.output]
    modelled = modelled or []
    ids = {x["id"] for x in live if x["id"] is not None and x.get("box") is not None}
    shown_ids = {x["id"] for x in live if x["id"] is not None and x.get("box") is not None
                 and x["evidence"] == "presented_source" and (x["ink"] or {}).get("glyphs")}
    model_ids = {x["id"] for x in modelled if x.get("rows") is not None}
    catalog_ids = {id_ for id_ in catalog or {} if ID.fullmatch(id_)}
    coverage = {
        "source_frame_records": len(live), "identified_logical_box_ids": len(ids),
        "presented_source_with_submitted_ink_ids": len(shown_ids),
        "modelled_cases": len(modelled), "modelled_layout_ids": len(model_ids),
        "modelled_cases_without_layout": sum(m.get("rows") is None for m in modelled),
        "trace_issues": {t.label: dict(t.issues) for t in traces},
    }
    if catalog is not None:
        coverage.update({
            "catalog_records": len(catalog), "catalog_dialogue_ids": len(catalog_ids),
            "catalog_dialogue_ids_without_live_box": len(catalog_ids - ids),
            "catalog_dialogue_ids_without_modelled_layout": len(catalog_ids - model_ids),
            "observed_ids_not_in_catalog": sorted(ids - catalog_ids),
            "modelled_ids_not_in_catalog": sorted(model_ids - catalog_ids),
        })
    # Coverage always describes the supplied inputs, not the current view/filter.
    comparison = compare_modelled(modelled, *compare) if compare else None
    if selected:
        if comparison is not None:
            comparison["changed"] = [c for c in comparison["changed"] if c["id"] in selected]
        live = [r for r in live if r["id"] in selected]
        modelled = [r for r in modelled if r["id"] in selected]
    included = selected or {r["id"] for r in [*live, *modelled] if r["id"]}
    if not traces and not modelled and not selected and catalog:
        included = set(catalog)
    def source_match(r, live=False):
        indexed = (catalog or {}).get(r["id"])
        target = (indexed or {}).get("target") or {}
        if live:
            rows = (r["plan"] or {}).get("rows")
            if rows is None or not isinstance(target.get("text"), str):
                return None
            # A matching ID alone is not proof: opening and full campaign packs,
            # or local .at1text edits, can contain different translated text.
            return " ".join(" ".join(rows).split()) == " ".join(target["text"].split())
        if not isinstance(r.get("target_sha256"), str) or not isinstance(target.get("sha256"), str):
            return None
        return r["target_sha256"] == target["sha256"]

    live = live if all_frames else representative_records(live)
    if catalog is not None:
        live = [dict(r, catalog_display_text_matches=source_match(r, live=True)) for r in live]
        modelled = [dict(r, catalog_payload_hash_matches=source_match(r)) for r in modelled]
    return {
        "format": FORMAT,
        "review_policy": "evidence_and_optional_prompts_only_no_semantic_verdict",
        "coverage": coverage,
        "observations": live,
        "modelled": modelled,
        "modelled_comparison": comparison,
        "catalog_rows": [catalog[id_] for id_ in sorted(included) if id_ in catalog] if catalog else [],
        "selected_ids": sorted(selected) if selected else None,
    }


def trace_arg(value: str) -> tuple[str, Path]:
    label, sep, path = value.partition("=")
    if not sep or not label or not path:
        raise argparse.ArgumentTypeError("expected LABEL=PATH")
    return label, Path(path)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--trace", type=trace_arg, action="append", default=[],
                        metavar="LABEL=PATH", help="native PLAYER log (one independent launch per file)")
    parser.add_argument("--modelled", type=trace_arg, action="append", default=[],
                        metavar="LABEL=JSONL", help="offline planner samples, never live evidence")
    parser.add_argument("--catalog", type=Path, help="indexed-only campaign JSONL")
    parser.add_argument("--screenshots", type=trace_arg, action="append", default=[],
                        metavar="LABEL=DIR", help="optional matched PLAYER .ppm captures")
    parser.add_argument("--samples", type=Path, help="use distinct_ids from index_story_corpus.py --sample")
    parser.add_argument("--id", action="append", default=[], help="show only this exact dialogue ID (repeatable)")
    parser.add_argument("--compare-models", metavar=("BEFORE", "AFTER"), nargs=2,
                        help="report changed rows only for exact same model inputs")
    parser.add_argument("--all-frames", action="store_true", help="include duplicate live frames")
    parser.add_argument("--pretty", action="store_true", help="indent JSON for a small human-readable selection")
    parser.add_argument("--out", type=Path, help="write JSON here instead of stdout")
    args = parser.parse_args(argv)
    if not (args.trace or args.modelled or args.catalog):
        parser.error("provide a trace, a modelled output, or a catalog")
    if len({label for label, _ in args.trace}) != len(args.trace) or len({label for label, _ in args.modelled}) != len(args.modelled):
        parser.error("labels in each lane must be unique")
    if any(not ID.fullmatch(id_) for id_ in args.id):
        parser.error("--id requires Event/N.evd:dialogue/J")
    try:
        screenshots = dict(args.screenshots)
        if len(screenshots) != len(args.screenshots) or not screenshots.keys() <= {label for label, _ in args.trace}:
            raise ValueError("--screenshots requires one directory per existing trace label")
        selected = set(args.id)
        if args.samples:
            selection = json.loads(args.samples.read_text(encoding="utf-8"))
            if not isinstance(selection, dict) or not isinstance(selection.get("samples"), dict):
                raise ValueError("expected index_story_corpus.py --sample summary")
            ids = selection["samples"].get("distinct_ids")
            if not isinstance(ids, list) or not ids or not all(isinstance(id_, str) and ID.fullmatch(id_) for id_ in ids):
                raise ValueError("invalid or empty catalog sample selection")
            selected.update(ids)
        traces = [load_trace(label, path, screenshots.get(label)) for label, path in args.trace]
        catalog = load_catalog(args.catalog) if args.catalog else None
        modelled = [r for label, path in args.modelled for r in load_modelled(label, path)]
        report = build_report(traces, catalog, modelled, selected, args.all_frames, args.compare_models)
        payload = json.dumps(report, ensure_ascii=False, indent=2 if args.pretty else None) + "\n"
        if args.out:
            with args.out.open("x", encoding="utf-8") as file:
                file.write(payload)
        else:
            sys.stdout.write(payload)
    except (OSError, ValueError) as error:
        parser.exit(2, f"{error}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
