#!/usr/bin/env python3
"""Summarize a bounded --scene-audit trace, without retaining frames."""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
import sys

PREFIX = "[at1-scene-audit] "
RECORD = re.compile(
    r"frame=(?P<frame>[1-9][0-9]*) route=(?P<route>native|source-import|pc|gs) "
    r"raster=(?P<raster>[0-9]+x[0-9]+) viewport=(?P<viewport>[0-9]+x[0-9]+) "
    r"(?:fitted=(?P<fitted>[0-9]+x[0-9]+\+[0-9]+,[0-9]+) )?"
    r"wide_source=(?P<wide>[01]) detail=(?P<detail>[0-9a-f]+(?:,[0-9a-f]+){5}) "
    r"reason=(?P<reason>[^\r\n]+)"
)
BANK_PREFIX = "[at1-scene-bank] "
BANK_RECORD = re.compile(
    r"frame=(?P<frame>[1-9][0-9]*) "
    r"owner=(?P<owner>source-import|gs|texture|packed|fmv-hold|classic-hold|fmv|classic-copy) "
    r"fbp=(?P<fbp>[0-9a-f]+) fbw=(?P<fbw>[0-9]+) psm=(?P<psm>[0-9a-f]+) "
    r"candidate=(?P<candidate>[0-9]+) triangles=(?P<triangles>[0-9]+) "
    r"rgba8=(?P<rgba8>[0-9]+) sprites=(?P<sprites>[0-9]+) canvases=(?P<canvases>[0-9]+)"
)
CAPTURE_PREFIX = "[present-capture] "
CAPTURE_SAVED = re.compile(r"frame ([1-9][0-9]*): saved \(([0-9]+x[0-9]+) drawable, [0-9]+x[0-9]+ GS\)")
LIMIT = 4096
U64_MAX = (1 << 64) - 1
NATIVE_SCANOUT = frozenset(('pc', 'native'))
IMPORT_OR_LEGACY = frozenset(('source-import', 'gs'))


def interval(value):
    a, sep, b = value.partition(",")
    if not sep or not re.fullmatch(r"[0-9]{1,20}", a) or not re.fullmatch(r"[0-9]{1,20}", b):
        raise ValueError("frames must be FIRST,LAST")
    first, last = int(a), int(b)
    if not 1 <= first <= last <= U64_MAX or last - first >= LIMIT:
        raise ValueError("choose a positive inclusive range of at most 4096 frames")
    return first, last


def missing_intervals(first, last, frames):
    missing = []
    for frame in sorted(frames):
        if frame > first:
            missing.append([first, frame - 1])
        first = frame + 1
    if first <= last:
        missing.append([first, last])
    return missing


def summarize(lines, expected, native_wide=None):
    first, last = expected
    frames, banks, captures = {}, {}, {}
    for number, line in enumerate(lines, 1):
        if CAPTURE_PREFIX in line:
            m = CAPTURE_SAVED.fullmatch(line.split(CAPTURE_PREFIX, 1)[1].strip())
            if m:
                frame = int(m[1])
                if first <= frame <= last:
                    if frame in captures:
                        raise ValueError(f"duplicate saved drawable for frame {frame}; give the log from one run")
                    captures[frame] = m[2]
            continue
        if PREFIX in line:
            prefix, pattern, records, kind = PREFIX, RECORD, frames, "audit"
        elif BANK_PREFIX in line:
            prefix, pattern, records, kind = BANK_PREFIX, BANK_RECORD, banks, "bank"
        else:
            continue
        m = pattern.fullmatch(line.split(prefix, 1)[1].strip())
        if not m:
            raise ValueError(f"malformed {kind} record at line {number}")
        data = m.groupdict()
        frame = int(data.pop("frame"))
        if not first <= frame <= last:
            continue
        if frame in records:
            raise ValueError(f"duplicate {kind} frame {frame}; give the log from one run")
        records[frame] = data

    # The scene route proves selection, not presentation. Keep both even if
    # a queued source was superseded, and don't infer that a missing log means GS.
    for frame, bank in banks.items():
        route = frames.get(frame)
        if route:
            selected, owner = route["route"], bank["owner"]
            if (selected in IMPORT_OR_LEGACY or owner in IMPORT_OR_LEGACY) and selected != owner:
                raise ValueError(f"scene route and bank owner disagree at frame {frame}")
        for key in ("fbw", "candidate", "triangles", "rgba8", "sprites", "canvases"):
            bank[key] = int(bank[key])
    routes = Counter(data["route"] for data in frames.values())
    reason_groups = {}
    for frame, data in sorted(frames.items()):
        if data["route"] not in IMPORT_OR_LEGACY:
            continue
        # A non-wide source is not proof of FMV: it can also be 4:3 or unknown.
        group = reason_groups.setdefault((data["route"], data["wide"], data["reason"]), {"count": 0, "examples": []})
        group["count"] += 1
        if len(group["examples"]) < 3:
            example = {"frame": frame, "detail": data["detail"]}
            if data["fitted"]:
                example["fitted"] = data["fitted"]
            group["examples"].append(example)
    # A single refused wide source can be visible even when 99% of the scene
    # uses PC rendering. Only bracket a run with consecutive, known wide PC
    # sources. Missing refreshes, intentional 4:3 and movies are not evidence.
    wide_refusals = []
    head = None
    for frame in range(first, last + 1):
        cur = frames.get(frame)
        if cur and cur["wide"] == "1" and cur["route"] in IMPORT_OR_LEGACY:
            if head is None:
                head = frame
            continue
        if head is not None:
            prev = frames.get(head - 1)
            if (prev and cur and prev["wide"] == cur["wide"] == "1" and
                prev["route"] in NATIVE_SCANOUT and cur["route"] in NATIVE_SCANOUT):
                wide_refusals.append({"first": head, "last": frame - 1,
                                      "reasons": sorted({frames[n]["reason"] for n in range(head, frame)})})
            head = None
    report = {
        "expected": [first, last], "recorded": len(frames),
        "pc": routes["pc"], "gs": routes["gs"],
        "native": routes["native"], "source_import": routes["source-import"],
        "pc_rasters": dict(sorted(Counter(f'{d["raster"]}->{d["viewport"]}'
                                         for d in frames.values() if d["route"] in NATIVE_SCANOUT).items())),
        "fitted_rects": {route: dict(sorted(Counter(d["fitted"] for d in frames.values()
                                                   if d["route"] == route and d["fitted"]).items()))
                         for route in dict.fromkeys(("pc", "gs", *sorted(routes)))},
        "missing": missing_intervals(first, last, frames),
        "wide_route_interruptions": {"count": len(wide_refusals),
                                     "single_frame": sum(x["first"] == x["last"] for x in wide_refusals),
                                     "examples": wide_refusals[:24]},
        "fallbacks": [
            {"wide_source": wide == "1", "reason": reason, **group}
            for (route, wide, reason), group in sorted(reason_groups.items(), key=lambda item: (-item[1]["count"], item[0]))
            if route == "gs"
        ],
        "source_imports": [
            {"wide_source": wide == "1", "reason": reason, **group}
            for (route, wide, reason), group in sorted(reason_groups.items(), key=lambda item: (-item[1]["count"], item[0]))
            if route == "source-import"
        ],
    }
    if banks:
        report["bank_audit"] = {
            "recorded": len(banks),
            "owners": dict(sorted(Counter(d["owner"] for d in banks.values()).items())),
            "missing": missing_intervals(first, last, banks),
        }
        for group in (*report["fallbacks"], *report["source_imports"]):
            for example in group["examples"]:
                if example["frame"] in banks:
                    example["bank"] = banks[example["frame"]]
    if captures:
        report["saved_drawables"] = [
            {"frame": frame, "drawable": drawable, "selection": frames.get(frame), "bank": banks.get(frame)}
            for frame, drawable in sorted(captures.items())
        ]
    if native_wide is not None:
        raster, fitted = native_wide
        refused = [frame for frame, data in frames.items()
                   if data['route'] not in NATIVE_SCANOUT or data['wide'] != '1'
                   or data['raster'] != raster or data['fitted'] != fitted]
        report['native_wide_check'] = {
            'raster': raster, 'fitted': fitted, 'mismatching': len(refused),
            'examples': [{"frame": f, **frames[f]} for f in sorted(refused)[:8]],
            'passed': not refused and not report['missing'],
        }
    return report


def open_log(path):
    # PowerShell 5 redirects native output to UTF-16LE with a BOM.
    with path.open("rb") as raw:
        bom = raw.read(2)
    return path.open(encoding="utf-16" if bom in (b"\xff\xfe", b"\xfe\xff") else "utf-8-sig", errors="replace")


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("log", type=Path)
    p.add_argument("--frames", required=True, help="same inclusive FIRST,LAST as the runtime")
    p.add_argument("--require-complete", action="store_true")
    p.add_argument("--require-native-wide", metavar='WxH->WxH+X,Y',
                   help="require a complete wide PC scene with exact raster and actual fitted rect for every selected source")
    args = p.parse_args(argv)
    try:
        expected = interval(args.frames)
        native_wide = None
        if args.require_native_wide is not None:
            if not re.fullmatch(r'[1-9][0-9]*x[1-9][0-9]*->[1-9][0-9]*x[1-9][0-9]*\+[0-9]+,[0-9]+',
                                args.require_native_wide):
                raise ValueError('native wide target must be WxH->WxH+X,Y')
            native_wide = args.require_native_wide.split('->')
        with open_log(args.log) as log:
            report = summarize(log, expected, native_wide)
    except (OSError, ValueError) as exc:
        p.error(str(exc))
    print(json.dumps(report, indent=2))
    if not report["recorded"] or (args.require_complete and report["missing"]):
        return 1
    if native_wide and not report['native_wide_check']['passed']:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
