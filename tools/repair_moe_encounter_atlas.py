#!/usr/bin/env python3
"""Prepare native HUD overrides for the exact MOE AT_ENCOUNT atlas build.

Read the existing MOE replacements. Write two fixes under the destination to
be selected as ``texture_fixes``; the original pack remains read-only.
"""
import argparse
import hashlib
from pathlib import Path

KEYS = (
    '2c591f363cf6b934-32de65a27158e53-00005e13.dds',  # T8
    '1ec636e79a91cf28-32de65a27158e53-00005e1b.dds',  # T8H
)
ORIGINAL_SHA256 = '592f442f4816a14821345200baf896c767f7049abb64459aab115da595f46a19'
ALPHA_BLOCK = 273856  # Base-level BC3 block containing (851, 267).
ORIGINAL_ALPHA = bytes.fromhex('81004992e4499414')


def repair(data: bytes) -> bytes:
    if hashlib.sha256(data).hexdigest() != ORIGINAL_SHA256:
        raise ValueError('unsupported MOE encounter atlas revision')
    if data[ALPHA_BLOCK:ALPHA_BLOCK + 8] != ORIGINAL_ALPHA:
        raise ValueError('MOE encounter atlas BC3 alpha block changed')
    # One endpoint is 129, outside the source HUD's GS alpha domain 0..128.
    # Preserve selectors and RGB; interpolated alpha in this block can move
    # down by at most one. No other BC3 block is encoded again.
    return data[:ALPHA_BLOCK] + bytes([128]) + data[ALPHA_BLOCK + 1:]


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('moe_replacements', type=Path)
    parser.add_argument('fixes', type=Path)
    args = parser.parse_args()
    try:
        source = args.moe_replacements.resolve(strict=True)
        destination = args.fixes.resolve()
        if not source.is_dir() or source == destination or source in destination.parents:
            raise ValueError('destination must be outside the supplied MOE directory')
        for key in KEYS:
            src, target = source / key, destination / key
            if not src.is_file() or src.is_symlink():
                raise ValueError(f'expected a regular source file: {src}')
            if target.exists() or target.is_symlink():
                raise ValueError(f'destination already populated: {target}')
        fixed = {key: repair((source / key).read_bytes()) for key in KEYS}
        destination.mkdir(parents=True, exist_ok=True)
        for key, data in fixed.items():
            with (destination / key).open('xb') as stream:
                stream.write(data)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))


if __name__ == '__main__':
    main()
