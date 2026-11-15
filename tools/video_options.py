#!/usr/bin/env python3
"""Validate/output native video settings without launching the game (stdlib only)."""
from __future__ import annotations

import argparse
import json
import os
import re
import shlex

PRESETS = {'FHD': (1920, 1080), 'QHD': (2560, 1440), '4K': (3840, 2160)}
ALIASES = {'1080P': 'FHD', 'FULLHD': 'FHD', '1440P': 'QHD', '2K': 'QHD', '2160P': '4K', 'UHD': '4K'}
MAX_DIMENSION = 2147483647
MAX_SCALE = 6
MIB = 1 << 20


def decimal(text: str, maximum: int, name: str) -> int:
    # Bound text length before int(): accepts leading zeros without unbounded integer conversion.
    if not isinstance(text, str) or not re.fullmatch(r'[0-9]+', text):
        raise ValueError(f'{name}: expected decimal integer in 1..{maximum}')
    digits = text.lstrip('0') or '0'
    if len(digits) > len(str(maximum)) or not 1 <= int(digits) <= maximum:
        raise ValueError(f'{name}: expected decimal integer in 1..{maximum}')
    return int(digits)


def resolution(text: str) -> tuple[int, int]:
    key = text.upper()
    key = ALIASES.get(key, key)
    if key in PRESETS:
        return PRESETS[key]
    match = re.fullmatch(r'([0-9]+)[xX]([0-9]+)', text)
    if not match:
        raise ValueError('resolution: use FHD, QHD/2K, 4K or custom WxH (for example 5120x2880)')
    return tuple(decimal(part, MAX_DIMENSION, 'client dimension') for part in match.groups())


def viewport(width: int, height: int, aspect: str = '4:3') -> dict[str, int]:
    if aspect not in ('4:3', '16:9'):
        raise ValueError('aspect: expected 4:3 or 16:9')
    if type(width) is not int or type(height) is not int or not 1 <= width <= MAX_DIMENSION or not 1 <= height <= MAX_DIMENSION:
        raise ValueError('viewport dimensions out of range')
    n, d = (16, 9) if aspect == '16:9' else (4, 3)
    w, h = width, height
    if width * d > height * n:
        w = max(1, height * n // d)
    else:
        h = max(1, width * d // n)
    return {'x': (width - w) // 2, 'y': (height - h) // 2, 'width': w, 'height': h}


def resources(scale: int) -> dict[str, int]:
    if type(scale) is not int or not 1 <= scale <= MAX_SCALE:
        raise ValueError('scale: expected integer in 1..6')
    return {'vram_bytes': 4 * MIB * scale * scale, 'scratch_bytes': 8 * MIB * scale * scale,
            'readback_bytes': 4 * MIB * scale * scale}


def supported_scale(storage_binding: int, max_buffer: int) -> int:
    if type(storage_binding) is not int or type(max_buffer) is not int or min(storage_binding, max_buffer) < 0:
        raise ValueError('device bounds must be nonnegative integer bytes')
    for scale in range(MAX_SCALE, 0, -1):
        r = resources(scale)
        if max(r['vram_bytes'], r['scratch_bytes']) <= storage_binding and max(r.values()) <= max_buffer:
            return scale
    return 0


def environment_settings(env: dict[str, str], widescreen: bool = False) -> tuple[int, int, int, bool]:
    has_width, has_height = 'PS2_WINDOW_WIDTH' in env, 'PS2_WINDOW_HEIGHT' in env
    if has_width != has_height:
        raise ValueError('PS2_WINDOW_WIDTH and PS2_WINDOW_HEIGHT must be set together')
    width, height = (1280 if widescreen else 960), 720
    if has_width:
        width = decimal(env['PS2_WINDOW_WIDTH'], MAX_DIMENSION, 'PS2_WINDOW_WIDTH')
        height = decimal(env['PS2_WINDOW_HEIGHT'], MAX_DIMENSION, 'PS2_WINDOW_HEIGHT')
    scale = decimal(env.get('PS2_SCALE', '1'), MAX_SCALE, 'PS2_SCALE')
    full = env.get('PS2_FULLSCREEN', '0')
    if full not in ('0', '1'):
        raise ValueError('PS2_FULLSCREEN must be 0 or 1')
    return width, height, scale, full == '1'


def settings(width: int, height: int, scale: int, fullscreen: bool, aspect: str,
             storage_binding: int | None = None, max_buffer: int | None = None) -> dict:
    rect = viewport(width, height, aspect)
    required = resources(scale)
    if (storage_binding is None) != (max_buffer is None):
        raise ValueError('supply both --storage-binding-bytes and --max-buffer-bytes')
    highest = None if storage_binding is None else supported_scale(storage_binding, max_buffer)
    if highest is not None and scale > highest:
        raise ValueError(f'internal scale {scale}x requires scratch {required["scratch_bytes"]} bytes; '
                         f'highest scale fitting supplied bounds is {highest}x; no automatic fallback')
    return {
        'environment': {'PS2_WINDOW_WIDTH': str(width), 'PS2_WINDOW_HEIGHT': str(height),
                        'PS2_FULLSCREEN': '1' if fullscreen else '0', 'PS2_SCALE': str(scale)},
        'native_args': ['--window'] + (['--widescreen'] if aspect == '16:9' else []),
        'requested_sdl_client': {'width': width, 'height': height},
        'aspect': aspect, 'predicted_viewport_at_1_to_1_dpi': rect,
        'internal_scale': scale, 'scale_resources': required,
        'device_bounds_checked': highest is not None, 'highest_scale_fitting_supplied_bounds': highest,
        'notes': ['Client size and internal supersampling are independent.',
                  'Actual drawable/desktop size is logged by native SDL; DPI/OS/fullscreen may change it.',
                  'Bounds do not prove VRAM availability, shader correctness or performance.'],
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--resolution', help='FHD, QHD (2K alias), 4K, or custom WxH; default FHD')
    parser.add_argument('--scale', help='internal GPU supersampling 1..6; default 1; NOT an output-size preset')
    parser.add_argument('--aspect', choices=['4:3', '16:9'], default='4:3', help='16:9 emits native --widescreen (opt-in)')
    parser.add_argument('--fullscreen', action='store_true', help='borderless desktop, not an exclusive video mode')
    parser.add_argument('--from-env', action='store_true', help='validate explicit native environment; keys.ini is not read')
    parser.add_argument('--storage-binding-bytes', type=int, help='granted maxStorageBufferBindingSize, if known')
    parser.add_argument('--max-buffer-bytes', type=int, help='granted maxBufferSize, if known')
    parser.add_argument('--format', choices=['json', 'sh', 'powershell', 'cmd'], default='json')
    args = parser.parse_args(argv)
    try:
        if args.from_env:
            if args.resolution is not None or args.scale is not None or args.fullscreen:
                raise ValueError('--from-env cannot be combined with --resolution, --scale or --fullscreen')
            width, height, scale, full = environment_settings(dict(os.environ), args.aspect == '16:9')
        else:
            width, height = resolution(args.resolution if args.resolution is not None else 'FHD')
            scale = decimal(args.scale if args.scale is not None else '1', MAX_SCALE, 'scale')
            full = args.fullscreen
        result = settings(width, height, scale, full, args.aspect, args.storage_binding_bytes, args.max_buffer_bytes)
    except ValueError as error:
        parser.error(str(error))
    if args.format == 'json':
        print(json.dumps(result, ensure_ascii=False, indent=2))
    else:
        # All values have been reduced to validated ASCII decimal strings: no shell input interpolation.
        for name, value in result['environment'].items():
            if args.format == 'sh':
                print(f'export {name}={shlex.quote(value)}')
            elif args.format == 'powershell':
                print(f"$env:{name}='{value}'")
            else:
                print(f'set "{name}={value}"')
        comment = 'REM' if args.format == 'cmd' else '#'
        print(f'{comment} append native arguments: {" ".join(result["native_args"])}')
        print(f'{comment} internal scale {scale}x; output client {width}x{height}; GPU/SDL validation still required')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
