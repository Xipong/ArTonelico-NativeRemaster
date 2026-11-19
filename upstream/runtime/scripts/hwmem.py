#!/usr/bin/env python3
"""Summarize previously captured GPU memory logs without launching a renderer.

    python3 scripts/hwmem.py table scene-a.log scene-b.log

Prints values at regular time intervals and the slope per minute after warm-up.
"""
import argparse


def parse(path):
    rows = []
    for line in open(path, errors="replace"):
        if not line.startswith("[memlog] "):
            continue
        row = {}
        for kv in line[9:].split():
            k, _, v = kv.partition("=")
            try:
                row[k] = float(v.split("/")[0])  # w_buf=24/24: allocated / kept by us
            except ValueError:
                pass
        rows.append(row)
    return rows


KEYS = ["rss", "rss_anon", "rss_file", "rss_shmem", "threads", "submits", "inflight", "max_inflight", "card_tex", "card_tex_mb", "card_buf", "card_buf_mb", "card_bg", "card_rpipe", "w_buf", "w_tex", "w_view", "w_bg", "w_rpipe", "w_cpipe", "w_cmdbuf", "w_shader",
        "w_layout", "w_playout", "live_targets", "live_retired", "live_heights", "live_pictures_mb", "live_pipes", "live_vtx_mb", "live_setups_mb", "live_params_mb", "live_ops", "live_runs_mb",
        "made_tex", "made_buf", "made_bg", "made_rpipe", "made_enc", "made_rp", "made_cp"]


def table(a):
    import glob
    for path in [p for pattern in a.logs for p in (sorted(glob.glob(pattern)) or [pattern])]:  # the shell on Windows does not expand run-*.log
        rows = parse(path)
        if len(rows) < 2:
            print(f"{path}: {len(rows)} lines")
            continue
        total = rows[-1]["t"]
        marks = [0.0]
        step = a.step
        while marks[-1] + step < total:
            marks.append(marks[-1] + step)
        picks = []
        for m in marks:
            picks.append(min(rows, key=lambda r: abs(r["t"] - m)))
        picks.append(rows[-1])
        print(f"\n{path}: {len(rows)} lines, {total:.0f} s, frames {rows[0]['frame']:.0f} to {rows[-1]['frame']:.0f}")
        print(f"{'':18}" + "".join(f"{('t=%.0f' % p['t']):>9}" for p in picks) + f"{'slope/min':>11}")
        late = [r for r in rows if r["t"] >= a.after]
        for k in KEYS:
            if k not in rows[-1]:
                continue
            vals = [p.get(k, 0.0) for p in picks]
            slope = 0.0
            if len(late) >= 3:  # least-squares slope per minute over the lines after the warm-up
                xs, ys = [r["t"] for r in late], [r.get(k, 0.0) for r in late]
                mx, my = sum(xs) / len(xs), sum(ys) / len(ys)
                den = sum((x - mx) ** 2 for x in xs)
                slope = sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / den * 60 if den else 0.0
            print(f"{k:18}" + "".join(f"{v:9.1f}" if v != int(v) or "mb" in k or k == "rss" else f"{int(v):9d}" for v in vals) + f"{slope:11.2f}")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    t = sub.add_parser("table")
    t.add_argument("logs", nargs="+")
    t.add_argument("--step", type=float, default=60.0, help="seconds between columns")
    t.add_argument("--after", type=float, default=60.0, help="the slope is fitted over the lines after this many seconds")
    a = p.parse_args()
    table(a)


if __name__ == "__main__":
    main()
