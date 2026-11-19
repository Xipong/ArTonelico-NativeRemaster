#!/usr/bin/env python3
"""Compare saved graphics-memory dumps without launching a renderer.

    python scripts/hwjudge.py diff <a.raw> <b.raw>

Prints how many 32-bit words differ and which 8 KiB pages contain them.
"""
import argparse
import sys
from pathlib import Path


def diff(a):
    x, y = Path(a.a).read_bytes(), Path(a.b).read_bytes()
    if len(x) != len(y):
        sys.exit("the dumps differ in size")
    pages = {}
    words = 0
    for i in range(0, len(x), 4):
        if x[i:i + 4] != y[i:i + 4]:
            words += 1
            pages[i // 8192] = pages.get(i // 8192, 0) + 1
    print(f"{words} words differ in {len(pages)} pages" + (": " + " ".join(f"{p}({n})" for p, n in sorted(pages.items())[:40]) if pages else ""))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    d = sub.add_parser("diff")
    d.add_argument("a")
    d.add_argument("b")
    a = ap.parse_args()
    diff(a)


if __name__ == "__main__":
    main()
