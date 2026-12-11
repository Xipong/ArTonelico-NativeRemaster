#!/usr/bin/env python3
"""Summarize passive source-demand logs without turning absence into 'never read'."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re

CAUSES = {
    0: "Draw", 1: "World", 2: "WorldUv", 3: "Copy", 4: "SourceCopy", 5: "SceneSeal",
    6: "SceneFork", 7: "LayoutCut", 8: "SurfaceResize", 9: "SurfaceRestore",
    10: "SceneCanvas", 11: "Authored", 12: "Absorbed", 13: "SurfaceRgb24", 14: "VisualResolve",
    100: "motion_snapshot_seed", 101: "scene_export_depth", 102: "ordered_color_read", 999: "external-or-unspecified",
}
DETAILS = {0: "explicit-request", 1: "resize-retention-heuristic", 2: "resize-depth-through-color"}


def fields(line):
    row = dict(re.findall(r"(\w+)=([^\s]+)", line))
    return {key: int(value) if value.lstrip("-").isdigit() else value for key, value in row.items()}


def role(row):
    if row["flags"] & 4:
        return "requested-depth-private-color"
    if row["requested"] and row["requested"] != row["bank"]:
        return "preceding-bank-only"
    return {0: "unattributed", 1: "requested-color", 2: "requested-depth"}[row["request"]]


def summarize(path):
    rows = []
    summaries = []
    wsi_summaries = []
    forbidden = []
    with path.open(errors="replace") as stream:
        for line in stream:
            if line.startswith("[source-demand] "):
                rows.append(fields(line))
            elif line.startswith("[source-demand-summary] "):
                summaries.append(fields(line))
            elif line.startswith("[source-demand-wsi] "):
                wsi_summaries.append(fields(line))
            elif line.startswith(("[draw-frame]", "[at1-tail]", "[source-demand-error]")):
                forbidden.append(line.strip())
    if len(summaries) != 1:
        raise ValueError(f"{path}: expected exactly one observer shutdown summary, got {len(summaries)}")
    summary = summaries[0]
    if len(wsi_summaries) != 1:
        raise ValueError(f"{path}: expected exactly one joined WSI discard summary")
    wsi = wsi_summaries[0]
    if wsi["discarded"] != sum(wsi[name] for name in ("explicit_discard", "configure", "replace")):
        raise ValueError(f"{path}: inconsistent WSI discard summary")
    if summary["records"] != len(rows):
        raise ValueError(f"{path}: incomplete observer log ({len(rows)} of {summary['records']} records)")
    if any(row["seq"] != i for i, row in enumerate(rows)):
        raise ValueError(f"{path}: observer sequence is not contiguous")
    if summary["dropped"]:
        raise ValueError(f"{path}: observer overflowed; {summary['dropped']} events lost")
    if forbidden:
        raise ValueError(f"{path}: conflicting or invalid instrumentation detected: {forbidden[0]}")

    # One episode is one attempt to turn a retained recipe into physical
    # source pixels. The generation/recipe address are process-local lineage,
    # not semantic hashes for comparing two independently allocated runs.
    episodes = []
    latest = {}
    completed_records = Counter()
    requests = Counter()
    reader_admissions = Counter()
    events = Counter()
    request_reads = Counter()
    display_reads = 0
    for row in rows:
        kind = row["kind"]
        events[kind] += 1
        bank = row["bank"]
        # A depth-only replay uses private color. It cannot replace or satisfy
        # a paint episode of a real source color, even if an ID is borrowed.
        private_color = kind in ("paint", "restore", "record", "complete") and bool(row["flags"] & 4)
        key = (bank, private_color)
        old = latest.get(key)
        if kind in ("color", "depth"):
            cause = CAUSES.get(row["cause"], f"unknown:{row['cause']}")
            detail = DETAILS.get(row["detail"], f"unknown:{row['detail']}")
            requests[(kind, cause, detail, "dirty" if row["flags"] & 1 else "clean")] += 1
            # Only a clean explicit color request observes an already painted
            # recipe. A pending replacement causes a different future paint.
            if (kind == "color" and not row["flags"] & 1 and not row["detail"] and old and
                    old["method"] and row["recipe"] == old["row"]["recipe"]):
                old["later_source_color_read"] = True
                request_reads[old["role"]] += 1
        elif kind == "depth_restore":
            # Exact output-local Z was transferred without a color paint.
            # Keep this out of raster counts and color lifetime episodes.
            pass
        elif kind == "paint":
            if old and not old["boundary"]:
                old["boundary"] = "another-physical-paint"
            episode = {"row": row, "role": role(row), "method": None,
                       "planes": None, "later_source_color_read": False, "later_display_read": False, "boundary": None}
            episodes.append(episode)
            latest[key] = episode
        elif kind == "restore":
            if not old or old["method"] or old["row"]["recipe"] != row["recipe"]:
                raise ValueError(f"{path}: restore without matching source paint at seq {row['seq']}")
            old["method"] = "restore-copy"
        elif kind == "complete":
            if not old or not old["method"] or old["row"]["recipe"] != row["recipe"] or old["planes"]:
                raise ValueError(f"{path}: completion without matching completed source paint at seq {row['seq']}")
            old["planes"] = ("depth-with-private-color" if row["flags"] & 4 else
                             "source-color-and-depth" if row["flags"] & 16 else "source-color")
        elif kind == "record":
            physical = bool(row["flags"] & 1)
            direct = bool(row["flags"] & 2)
            route = "physical-direct-raster" if physical and direct else "physical-retained-replay" if physical else "visual"
            completed_records[route] += 1
            if physical and direct and old:
                # This physical writer now owns the generation. A later
                # display of its pixels cannot consume the earlier recipe.
                if not old["boundary"]:
                    old["boundary"] = "direct-physical-write"
                latest.pop(key, None)
            if physical and not direct:
                if not old or old["method"] or old["row"]["recipe"] != row["recipe"]:
                    # Some fixtures/standalone users call OwnedScene::record
                    # physically without paint_source_bank; keep them distinct.
                    completed_records["physical-retained-replay-without-demand-paint"] += 1
                else:
                    old["method"] = "replay"
        elif kind == "display":
            display_reads += 1
            if old and old["method"] and row["recipe"] and row["recipe"] == old["row"]["recipe"]:
                old["later_display_read"] = True
        elif kind == "reader":
            reader_admissions[("color-and-depth" if row["amount"] else "color",
                               "dirty" if row["flags"] & 1 else "clean")] += 1
            # Clean texture/capture admissions can avoid VisualResolve
            # entirely. They are readers, not new materialization requests.
            if old and old["method"] and not row["flags"] & 1 and row["recipe"] == old["row"]["recipe"]:
                old["later_source_color_read"] = True
        elif kind in ("replaced", "retired"):
            if old and not old["boundary"] and row["recipe"] == old["row"]["recipe"]:
                old["boundary"] = "recipe-replaced" if kind == "replaced" else "bank-retired-or-pooled"

    paints = Counter()
    planes = Counter()
    reasons = Counter()
    predecessor_fates = Counter()
    heuristic_fates = Counter()
    for episode in episodes:
        row = episode["row"]
        method = episode["method"] or "incomplete"
        paints[(episode["role"], method)] += 1
        written = episode["planes"] or "incomplete"
        planes[(written, method)] += 1
        reasons[(episode["role"], method, CAUSES.get(row["cause"], str(row["cause"])),
                 DETAILS.get(row["detail"], str(row["detail"])))] += 1
        if episode["later_source_color_read"] and episode["later_display_read"]:
            fate = "later-source-color-and-display-read"
        elif episode["later_source_color_read"]:
            fate = "later-source-color-read"
        elif episode["later_display_read"]:
            fate = "later-display-source-pixels-read"
        else:
            fate = "no-observed-later-color-read:" + (episode["boundary"] or "window-end-unknown")
        if episode["role"] == "preceding-bank-only":
            predecessor_fates[(method, fate)] += 1
        if row["detail"]:
            heuristic_fates[(DETAILS.get(row["detail"], str(row["detail"])), method, fate)] += 1

    def table(counter, names):
        return [dict(zip(names, key if isinstance(key, tuple) else (key,)), count=value)
                for key, value in sorted(counter.items())]

    return {
        "log": str(path.resolve()), "observer": summary,
        "drawable_discards": wsi,
        "completed_record_calls": dict(completed_records),
        "source_materializations": table(paints, ("attribution", "method")),
        "source_materializations_by_plane": table(planes, ("planes", "method")),
        "source_materializations_by_reason": table(reasons, ("attribution", "method", "cause", "detail")),
        "requests": table(requests, ("plane", "cause", "detail", "state")),
        "ordered_reader_admissions": table(reader_admissions, ("planes", "state")),
        "preceding_bank_later_consumers": table(predecessor_fates, ("method", "fate")),
        "resize_non_color_requests_later_consumers": table(heuristic_fates, ("detail", "method", "fate")),
        "display_source_pixel_reads": display_reads,
        "depth_only_output_restores": events["depth_restore"],
        "events": dict(events),
        "interpretation": [
            "Counts are successful OwnedScene::record calls and source materialization episodes, not submitted GPU draws, pixels, milliseconds or entire frames.",
            "requested-color/requested-depth describe an explicit code request; only preceding-bank-only means no request for that bank at that instant.",
            "resize-retention-heuristic and resize-depth-through-color identify legacy color resolves lacking an actual color transfer in that resize.",
            "A later source color request or ordered reader admission counts only when the bank was clean and still named the painted recipe. Reader admission is not a GPU completion fence. A physical output read is recorded after encode_picture and attributed only when generation and recipe both match.",
            "No observed later color read is bounded by the journal window and instrumented reader sites. It is not a claim that the color was never read.",
            "Recipe replaced/bank retired are logical lifetime markers, not completion fences; later independently leased display reads remain observable.",
            "Direct physical writers are counted separately from retained scene reconstruction. Restore copies are not raster replay calls.",
            "Plane attribution is recorded after successful restore/replay and its final shared-depth publication decision, not inferred from the requested plane. Depth-only private color cannot satisfy or replace a real source color's later-reader episode.",
            "Drawable discard counts are actual unused-texture releases on the WSI owner after discard/configure/replace requests; they are separate from logical presents and source work.",
            "The observer adds CPU/memory overhead; use a separate uninstrumented executable for timing. No tail trace, forced output capture or reuse-disable switch is required.",
        ],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", nargs="+", type=Path)
    parser.add_argument("--json", type=Path)
    args = parser.parse_args()
    results = [summarize(path) for path in args.logs]
    value = results[0] if len(results) == 1 else results
    text = json.dumps(value, indent=2, ensure_ascii=False)+"\n"
    if args.json:
        args.json.write_text(text)
        print(args.json)
    else:
        print(text, end="")


if __name__ == "__main__":
    main()
