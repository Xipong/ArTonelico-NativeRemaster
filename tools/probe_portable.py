#!/usr/bin/env python3
"""Exercise the relocated native player with imported component game data.
Use through agent-storage. No host keyboard, foreground switching or production saves.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import ntpath
import os
from pathlib import Path
import re
import shutil
import subprocess
import time
import zipfile
from compare_frame_timing import load as load_frame_timing
from summarize_pc_scene_audit import interval as scene_interval, summarize as summarize_scene_audit

NEMO_ARRIVAL = '[at1-story] nemo-arrival source=Event/44.evd:dialogue/0 status=published'


def nemo_arrival_seen(text: str) -> bool:
    return text.splitlines().count(NEMO_ARRIVAL) == 1


def winpath(path: Path) -> str:
    return subprocess.check_output(['wslpath', '-w', str(path.resolve())], text=True).strip()


def launcher_dry_run(launcher: Path, argv: list[str]) -> subprocess.CompletedProcess[str]:
    cmd = [str(launcher), *argv, '--dry-run']

    def request(command: list[str]) -> subprocess.CompletedProcess[str]:
        return subprocess.run(command, capture_output=True, text=True,
                              encoding='utf-8', errors='replace', timeout=30)

    def interop_available() -> bool:
        return Path('/init').is_file() and (bool(os.environ.get('WSL_INTEROP')) or
                                            'microsoft' in os.uname().release.lower())

    def request_native() -> subprocess.CompletedProcess[str]:
        # /init needs the executable selector followed by Windows argv[0].
        # Otherwise the first argument (possibly --dry-run) can be consumed.
        return request(['/init', cmd[0], *cmd])

    try:
        result = request(cmd)
    except PermissionError:
        # The packaged PE can be readable from Windows without a POSIX exec bit.
        if not interop_available():
            raise
        return request_native()
    # WSL did not deliver the native launch on this connection. Repeating a
    # dry-run is safe; never retry the actual GUI, which might already exist.
    if (result.returncode and not result.stdout and 'UtilAcceptVsock:' in result.stderr and
            interop_available()):
        result = request_native()
    return result


def boot_source(root: Path, game_data: Path | None = None) -> Path:
    source = game_data if game_data is not None else root / 'game-data'
    if source.is_symlink() or not source.is_dir():
        raise ValueError('bundled game-data directory required; no ISO fallback')
    for name in ('boot.elf', 'disc.at1layout', 'manifest.json'):
        path = source / name
        if path.is_symlink() or not path.is_file():
            raise ValueError('game-data requires real ' + name)
    return source.resolve(strict=True)


def source_plan_matches(plan: dict) -> bool:
    return plan.get('source_kind') == 'game-data'


def installed_source_args(override: Path | None) -> list[str]:
    # A bundled-install test must not tell the launcher where its own data is.
    return ['--game-data', winpath(override)] if override is not None else []


def _windows_path(value: str) -> str:
    return ntpath.normcase(ntpath.normpath(value))


def planned_files_match(plan: dict, source: str) -> bool:
    return source_plan_matches(plan) and all(
        isinstance(plan.get(key), str) and
        _windows_path(plan[key]) == _windows_path(ntpath.join(source, name))
        for key, name in [('boot_elf', 'boot.elf'), ('disc_layout', 'disc.at1layout')])


def mounted_from(text: str, source: str) -> bool:
    mounted = re.findall(r'^\[disc\] (.+): [0-9]+ installed files, [0-9]+ compatibility sectors\s*$', text, re.M)
    return bool(mounted) and all(_windows_path(p) == _windows_path(ntpath.join(source, 'disc.at1layout')) for p in mounted)


def first_save_ready(card: Path, windows_name: str, text: str) -> bool:
    """Check the actual card mounted on a clean PC boot; a dry-run flag alone isn't evidence."""
    if card.is_symlink() or not card.is_file() or card.stat().st_size != 16384 * 528:
        return False
    with card.open('rb') as f:
        if not f.read(40).startswith(b'Sony PS2 Memory Card Format 1.2.0.0'):
            return False
    for event in ('created an empty formatted PC card', 'card in slot 1'):
        paths = re.findall(r'^\[mc\] ' + event + r': ([^\r\n]+)\r?$', text, re.M)
        if not paths or any(_windows_path(path) != _windows_path(windows_name) for path in paths):
            return False
    return True


def read_qa_card(archive_path: Path) -> bytes:
    with zipfile.ZipFile(archive_path) as archive:
        if sorted(archive.namelist()) != ['card-receipt.json', 'card.ps2']:
            raise ValueError('expected an isolated QA card evidence ZIP, not a save directory')
        if archive.getinfo('card.ps2').file_size != 16384 * 528 or archive.getinfo('card-receipt.json').file_size > 4096:
            raise ValueError('unexpected QA card or receipt size')
        card = archive.read('card.ps2')
        receipt = json.loads(archive.read('card-receipt.json'))
    if (not isinstance(receipt, dict) or receipt.get('card_persisted') is not True or
        receipt.get('bytes') != len(card) or receipt.get('sha256') != hashlib.sha256(card).hexdigest() or
        not card.startswith(b'Sony PS2 Memory Card Format 1.2.0.0')):
        raise ValueError('QA card evidence does not match its original run receipt')
    return card


def read_native_log(data: Path, private: dict, public: dict) -> str:
    log_name = public.get('log')
    if log_name:
        actual = Path(subprocess.check_output(['wslpath', '-u', log_name], text=True).strip())
    elif type(private.get('pid')) is int and private['pid'] > 0:
        # Fatal exits may never return the public JSON. The private launcher has
        # the exact owned PID, and this user-data directory started empty.
        owned_logs = list((data/'logs').glob(f'launcher-{private["pid"]}-*.log'))
        if len(owned_logs) != 1:
            return ''
        actual = owned_logs[0]
    else:
        return ''
    if not actual.resolve().is_relative_to(data.resolve()):
        raise RuntimeError('public launcher log escaped isolated user data')
    with actual.open('rb') as native_log:
        limit = 4 * 1024 * 1024
        if not log_name and os.fstat(native_log.fileno()).st_size > limit:
            native_log.seek(-limit, os.SEEK_END)
            native_log.readline(limit)  # discard partial line at the tail boundary
        return native_log.read().decode('utf-8', errors='replace')


def external_hd_disabled(plan: dict, text: str) -> bool:
    """A locale-only replacement index is not an external HD pack."""
    env = plan.get('environment', {})
    if env.get('PS2_NATIVE_TEXTURES') or '[hd-texture]' in text:
        return False
    for line in text.splitlines():
        if '[native-hd] indexed=' not in line:
            continue
        row = re.search(r'\[native-hd\] indexed=([0-9]+)(?: hd=([0-9]+) locale=([0-9]+))?(?= |$)', line)
        if not row:
            return False
        if int(row[2] if row[2] is not None else row[1]):
            return False
    return True


def presentation_statistics(text: str) -> dict:
    lines = [line for line in text.splitlines() if line.startswith('[window-stats] ')]
    if not lines:
        return {}
    return {key: float(value) if '.' in value else int(value)
            for key, value in re.findall(r'\b([a-z][a-z0-9_]*)=([0-9]+(?:\.[0-9]+)?)(?= |$)', lines[-1])}


def presentation_settings(text: str) -> dict:
    row = re.search(r'^\[present-settings\] requested_cap=(\d+) requested_motion_hz=(\d+) '
                    r'motion_grid_hz=(\d+) desktop_mode_hz=(\d+)\r?$', text, re.M)
    if not row:
        return {}
    return dict(zip(('requested_cap', 'requested_motion_hz', 'motion_grid_hz', 'desktop_mode_hz'),
                    map(int, row.groups())))


def presentation_deadline(text: str) -> dict | None:
    rows = [line for line in text.splitlines() if line.startswith('[present-deadline] ')]
    if not rows:
        return None
    match = re.fullmatch(r'\[present-deadline\] recent_slots=(\d{1,3}) late_p95_ms=(\d{1,16}\.\d{3}) late_p99_ms=(\d{1,16}\.\d{3}) resyncs=(\d{1,20})', rows[-1])
    if not match:
        return None
    count, p95, p99, resyncs = int(match[1]), float(match[2]), float(match[3]), int(match[4])
    if not 1 <= count <= 240 or p95 > p99:
        return None
    return dict(recent_slots=count, late_p95_ms=p95, late_p99_ms=p99, resyncs=resyncs)


def retain_frame_timing(source: Path, saved: Path, frames: int, generated: list[str]) -> dict:
    # Preserve a bounded raw trace even if a crash left an incomplete row;
    # the parser and acceptance gate below still require complete evidence.
    if source.stat().st_size > 256 * (frames + 1):
        raise ValueError('oversized frame log')
    shutil.copyfile(source, saved)
    generated.append(saved.name)
    rows = load_frame_timing(saved)
    return {'first_frame': next(iter(rows)), 'last_frame': next(reversed(rows)), 'samples': len(rows)}


def present_capture_info(path: Path, frame: int) -> dict:
    with path.open('rb') as source:
        magic, metadata, dimensions, depth = (source.readline(256).rstrip(b'\n') for _ in range(4))
        fields = re.fullmatch(rb'# native-wgpu-drawable source_frame=(\d+) source=(\d+)x(\d+) viewport=(\d+),(\d+),(\d+),(\d+) blit_flags=0x([0-9a-fA-F]{1,8})', metadata)
        extent = re.fullmatch(rb'(\d+) (\d+)', dimensions)
        if magic != b'P6' or not fields or not extent or depth != b'255':
            raise ValueError(f'invalid native drawable header: {path.name}')
        token, source_w, source_h, x, y, w, h = map(int, fields.groups()[:-1])
        flags = int(fields.group(8), 16)
        width, height = map(int, extent.groups())
        if (token != frame or min(w, h, width, height, source_w, source_h) < 1 or
            x+w > width or y+h > height or path.stat().st_size-source.tell() != width*height*3):
            raise ValueError(f'mismatched source token, viewport or pixel extent: {path.name}')
    return {'source_frame': token, 'source_size': [source_w, source_h], 'viewport': [x, y, w, h],
            'size': [width, height], 'blit_flags': f'0x{flags:08x}'}


def retain_motion_witness(data: Path, out: Path, interval: tuple[int, int]) -> dict:
    """Private RGB textures and a small receipt; never add these to the public ZIP."""
    receipt = data / 'motion-witness.json'
    if receipt.is_symlink() or not receipt.is_file() or receipt.stat().st_size > 1024:
        raise ValueError('missing or unbounded motion witness receipt')
    value = json.loads(receipt.read_bytes())
    fields = ('left', 'right', 'slot', 'numerator', 'denominator', 'width', 'height')
    if (not isinstance(value, dict) or value.get('format') != 'at1-motion-witness-v1' or
            value.get('presented') is not True or value.get('stage') != 'native-scene-before-window-hud' or
            value.get('window_hud') not in ('absent', 'frozen-left', 'frozen-held') or
            any(type(value.get(k)) is not int for k in fields)):
        raise ValueError('invalid motion witness receipt')
    left, right, slot, n, d, w, h = (value[k] for k in fields)
    gap = right - left
    max_ordinal = 11 if gap == 2 else 5
    if (not interval[0] <= left < right <= interval[1] or gap not in (1, 2) or not 1 <= slot <= max_ordinal or
            (value['window_hud'] == 'frozen-held' and gap != 2) or
            not 0 < n < d or not 1 <= w <= 8192 or not 1 <= h <= 8192 or ((4*w+255)&~255)*h > 32<<20):
        raise ValueError('motion witness tokens, fraction, slot or texture extent refused')
    header = f'P6\n# native-wgpu-scene-before-window-hud\n{w} {h}\n255\n'.encode('ascii')
    images = [data / f'motion-{kind}.ppm' for kind in ('left', 'middle', 'right')]
    digests = {}
    for path in images:
        if path.is_symlink() or not path.is_file() or path.stat().st_size != len(header)+w*h*3:
            raise ValueError('missing or incomplete motion witness texture')
        with path.open('rb') as source:
            if source.read(len(header)) != header:
                raise ValueError('invalid motion witness texture header')
            digests[path.name] = hashlib.file_digest(source, 'sha256').hexdigest()
    if len(set(digests.values())) != 3:
        raise ValueError('motion witness did not produce three distinct RGB textures')
    target = out / 'motion-witness'
    target.mkdir()
    for path in (*images, receipt):
        with path.open('rb') as src, (target / path.name).open('xb') as dst:
            shutil.copyfileobj(src, dst)
    return {k: value[k] for k in ('format', 'presented', 'stage', 'window_hud', *fields)} | {'rgb_sha256': digests}


def native_failure_lines(text: str, *, include_notices: bool = True) -> list[str]:
    """Keep native GPU failures in the receipt even if captures are missing."""
    notices = r'device lost reason=|' if include_notices else ''
    messages = re.compile(r'^(?:\[crash\] |\[gpu\] (?:terminal device loss:|terminal surface present failure:|'
                          + notices + r'fatal error \d+:)|'
                          r'Error in (?:at1Hal|wgpu)\w+:|[ \t]+(?:Parent device is lost|Not enough memory left\.)\s*$)')
    return [line.strip()[:512] for line in text.splitlines() if messages.match(line)][-12:]


def accepted(private: dict, public: dict, text: str, frames: int, snapshot_present: bool, transport_code: int, language: str = 'japanese', presentation_required: bool = False) -> bool:
    stopped = re.findall(r'\[ee\] stopped after ([0-9]+) frames', text)
    bad_halts = [line for line in text.splitlines() if '[ee] halted:' in line and 'frame limit reached' not in line]
    # Source display-change diagnostics are independent of the 60Hz clock
    # limiter. no_limit() logs the following exact marker on its first
    # executed frame when speed limiting is disabled.
    configured='[at1-text] configured' in text
    ui=[dict((k,int(v)) for k,v in re.findall(r'([a-z_]+)=([0-9]+)(?= |$)',line)) for line in text.splitlines() if '[at1-ui]' in line and 'targets=' in line]
    language_ok=(not configured) if language=='japanese' else (language=='ru-opening' and configured and bool(ui) and ui[-1].get('draw',0)>0 and ui[-1].get('metrics',0)>0 and ui[-1].get('refusals',-1)==0)
    stats=presentation_statistics(text)
    presentation_ok=(not presentation_required or
        bool(stats and stats.get('presents',0)>=min(10,max(1,frames//120)) and
             stats.get('failed',0)-stats.get('capped',0)<=stats.get('presents',0)))
    native_gpu = '[window] presenting through the native HAL renderer' in text
    return bool(language_ok and presentation_ok and transport_code == 0 and private.get('child_exit_code') == 0 and not private.get('timed_out')
                and public.get('launched') is True and public.get('ok') is True
                and public.get('child_exit_code') == 0 and stopped and int(stopped[-1]) == frames
                and not bad_halts and '[sys] unhandled' not in text and snapshot_present
                and native_gpu and not native_failure_lines(text, include_notices=False)
                and '[pace] PS2_NO_LIMIT is set:' not in text)


def collect_frame_evidence(a, out, timing_path, present_dir, snapshot):
    """Keep usable frames on partial failure; only the requested mode can pass."""
    timing, capture = None, None
    generated, presents, problems = [], [], []
    try:
        if a.frame_timing:
            timing = retain_frame_timing(timing_path, out / timing_path.name, a.frames, generated)
            # The first refresh primes the clock and has no delta.
            if timing != {'first_frame': 2, 'last_frame': a.frames, 'samples': a.frames-1}:
                raise ValueError(f'incomplete frame log: {timing}')
        elif a.present_frame:
            from PIL import Image
            for frame in a.present_frame:
                ppm = present_dir / f'present_{frame:05d}.ppm'
                png = ppm.with_suffix('.png').name
                try:
                    info = present_capture_info(ppm, frame)
                    with Image.open(ppm) as image:
                        image.save(out / png)
                except (ValueError, OSError) as error:
                    problems.append(f'{frame}: {error}')
                    continue
                presents.append(dict(info, file=png))
                generated.append(png)
        else:
            from PIL import Image
            with Image.open(snapshot) as image:
                image.save(out / 'last-frame.png')
                capture = {'file': 'last-frame.png', 'size': list(image.size), 'domain': 'native GPU display_frame'}
            generated.append(capture['file'])
    except (ValueError, OSError) as error:
        problems.append(str(error))
    return timing, presents, capture, generated, '; '.join(problems) or None


def parse_args():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root', required=True, type=Path)
    p.add_argument('--game-data', type=Path, help='native component tree; defaults to root/game-data')
    p.add_argument('--frames', type=int, default=1200)
    p.add_argument('--timeout', type=int, default=150)
    p.add_argument('--route', action='store_true', help='explicit bounded campaign route, up to 60000 frames')
    p.add_argument('--check-first-save', action='store_true', help='require native initialization and mounting of a fresh default save file (use a route that reaches the card)')
    resources = p.add_mutually_exclusive_group()
    resources.add_argument('--language', choices=['japanese', 'ru-opening'])
    resources.add_argument('--resource-pack', type=Path, help='use the public launcher manifest, e.g. localization/ru-opening/nemo.at1pack')
    p.add_argument('--no-hd', action='store_true', help='exercise launcher HD disable override against configured INI')
    p.add_argument('--require-nemo-arrival', action='store_true', help='require publication of the first translated arrival line; no map/menu approximation')
    p.add_argument('--fps-limit', type=int, help='explicit native presentation-cap consumer smoke')
    p.add_argument('--interpolation-hz', type=int, choices=(0,120,144,165,200,240,360),
                   help='one-run source-motion rate; 0 explicitly disables interpolation')
    p.add_argument('--present-mode', choices=('auto','fifo','mailbox','immediate','relaxed'), help='request an exact mode from the public player')
    p.add_argument('--gpu-backend', choices=('vulkan','dx12'), help='request an exact native backend for this run')
    p.add_argument('--frame-latency', type=int, choices=range(9), help='driver frame-latency hint; 0 is automatic')
    p.add_argument('--cursor-scale', choices=['auto','100','150','200'], help='explicit cursor policy in public plan')
    p.add_argument('--width', type=int, default=1280, help='actual QA client width, not a performance fallback')
    p.add_argument('--height', type=int, default=800, help='actual QA client height')
    p.add_argument('--render-percent', type=int, choices=(50,75,100,125,150,200), default=100, help='public output-relative raster setting')
    p.add_argument('--fullscreen', choices=('0','1'), help='public borderless-fullscreen override')
    p.add_argument('--widescreen', choices=('0','1'), help='public projection override')
    p.add_argument('--skip-opening', choices=('0','1'), help='use the original title-opening skip')
    p.add_argument('--qa-card-evidence', type=Path, help='copy a verified archived QA card to the isolated run; never a live save')
    p.add_argument('--press', action='append', default=[], help='bounded original native input timeline')
    diagnostics = p.add_mutually_exclusive_group()
    diagnostics.add_argument('--present-frame', action='append', type=int, default=[], help='capture the final drawable at this exact source frame (repeatable)')
    diagnostics.add_argument('--frame-timing', action='store_true', help='save per-refresh timing instead of GPU readbacks')
    p.add_argument('--pipeline-timing', choices=('cpu', 'gpu'),
                   help='record an A/B route receipt with source ACKs; gpu adds HAL queue timestamps')
    diagnostics.add_argument('--qa-motion-witness', type=scene_interval, metavar='FIRST,LAST',
                             help='privately retain one actually shown interior and exact pre-window-HUD endpoints')
    p.add_argument('--scene-audit', type=scene_interval, metavar='FIRST,LAST',
                   help='audit the sealed PC/GS route, optionally with exact presented images')
    p.add_argument('--real-audio', action='store_true',
                   help='time with a verified normal audio backend; mute only the player output')
    p.add_argument('--hitch-ms', type=int, help='diagnose stalls above this threshold (40..1000, with --frame-timing)')
    p.add_argument('--qa-clut-observe', action='store_true', help='count locale CLUT reuse opportunities; requires --hitch-ms')
    p.add_argument('--qa-rgb24-pair-audit', action='store_true', help='log the bound original New Game background transfers (diagnostic only)')
    a = p.parse_args()
    max_frames, max_timeout = (60000,1050) if a.route else (14400,600)
    if not os.environ.get('AGENT_RUN_DIR') or not 1 <= a.frames <= max_frames or not 1 <= a.timeout <= max_timeout:
        p.error(f'use agent-storage; bounded frames 1..{max_frames} and timeout 1..{max_timeout}')
    a.encounter_source = os.environ.get('AT1_QA_ENCOUNTER_SOURCE')
    if a.encounter_source is not None:
        bounds = re.fullmatch(r'([0-9]{1,20}):([0-9]{1,20})', a.encounter_source)
        if not bounds:
            p.error('AT1_QA_ENCOUNTER_SOURCE expects FIRST:LAST')
        first, last = map(int, bounds.groups())
        if not 1 <= first <= last <= a.frames or last-first >= 120:
            p.error('AT1_QA_ENCOUNTER_SOURCE must cover 1..120 source frames within --frames')
    if a.resource_pack and (a.no_hd or not a.resource_pack.is_file()):
        p.error('--resource-pack requires an existing manifest and owns the HD choice')
    if a.require_nemo_arrival and not a.resource_pack:
        p.error('--require-nemo-arrival requires the actual translation manifest via --resource-pack')
    if a.fps_limit is not None and not 0 <= a.fps_limit <= 2147483647:
        p.error('fps-limit must be 0..2147483647')
    if not 1 <= a.width <= 2147483647 or not 1 <= a.height <= 2147483647:
        p.error('width/height must be positive int32')
    if len(a.present_frame) > 64 or len(set(a.present_frame)) != len(a.present_frame) or any(not 1 <= f <= a.frames for f in a.present_frame):
        p.error('supply up to 64 distinct present-frame values within the run')
    if a.qa_card_evidence and a.check_first_save:
        p.error('a QA card fixture is incompatible with first-save creation')
    if a.frame_timing and a.frames < 2:
        p.error('frame timing requires at least two refreshes')
    if a.pipeline_timing and (not a.frame_timing or not a.real_audio or not a.gpu_backend or
                              not a.present_mode or a.present_mode == 'auto' or a.hitch_ms is not None):
        p.error('--pipeline-timing requires normal audio, frame timing, exact backend/present mode, and no hitch trace')
    if a.scene_audit and (a.frame_timing or a.scene_audit[1] > a.frames):
        p.error('--scene-audit requires a range within --frames and no --frame-timing')
    if a.qa_motion_witness and (a.qa_motion_witness[0] >= a.qa_motion_witness[1] or
                               a.qa_motion_witness[1] > a.frames or a.interpolation_hz == 0):
        p.error('--qa-motion-witness requires a 2..4096 frame range within --frames and enabled interpolation')
    if a.real_audio and not a.frame_timing:
        p.error('--real-audio requires --frame-timing')
    if a.hitch_ms is not None and (not a.frame_timing or not 40 <= a.hitch_ms <= 1000):
        p.error('--hitch-ms requires --frame-timing and a threshold of 40..1000 ms')
    if a.qa_clut_observe and a.hitch_ms is None:
        p.error('--qa-clut-observe requires --hitch-ms')
    return p, a


def main() -> int:
    p, a = parse_args()
    root = a.root.resolve(strict=True)
    try:
        source = boot_source(root, a.game_data)
    except ValueError as error:
        p.error(str(error))
    runner = root / 'ArTonelico.exe'
    manifest = root / 'package-manifest.json'
    provenance = json.loads(manifest.read_text(encoding='utf-8')).get('provenance', {}) if manifest.is_file() else {}
    if manifest.is_file() and provenance.get('entrypoint') != {'format': 'at1-embedded-windows-v1', 'public': runner.name}:
        p.error('retired package entrypoint; build the embedded native player')
    launcher = runner
    if not runner.is_file():
        p.error('root must contain ArTonelico.exe')
    out = Path(os.environ['AGENT_OUT_DIR'])
    data = Path(os.environ['AGENT_RUN_DIR']) / 'isolated-user-data'
    data.mkdir()
    native = [winpath(launcher), *installed_source_args(source if a.game_data is not None else None),
              '--profile', 'custom', '--width', str(a.width), '--height', str(a.height),
              '--user-data', winpath(data)]
    native += ['--render-percent', str(a.render_percent)]
    if a.widescreen is not None:
        native += ['--widescreen', a.widescreen]
    if a.skip_opening is not None:
        native += ['--skip-opening', a.skip_opening]
    if a.resource_pack:
        native += ['--resource-pack', winpath(a.resource_pack)]
    elif a.language:
        native += ['--language', a.language]
    if a.no_hd:
        native += ['--no-hd']
    if a.fps_limit is not None:
        native += ['--fps-limit', str(a.fps_limit)]
    if a.fullscreen is not None:
        native += ['--fullscreen', a.fullscreen]
    if a.interpolation_hz is not None:
        native += ['--interpolation-hz', str(a.interpolation_hz)]
    if a.present_mode is not None:
        native += ['--present-mode', a.present_mode]
    if a.gpu_backend is not None:
        native += ['--gpu-backend', a.gpu_backend]
    if a.frame_latency is not None:
        native += ['--frame-latency', str(a.frame_latency)]
    if a.cursor_scale is not None:
        native += ['--cursor-scale', a.cursor_scale]
    if a.scene_audit:
        native += ['--scene-audit', ','.join(map(str, a.scene_audit))]
    witness_range = None if not a.qa_motion_witness else ','.join(map(str,a.qa_motion_witness))
    if witness_range:
        native += ['--qa-motion-witness', witness_range]
    # Validate the real launcher grammar before starting a private game or
    # copying a QA save. In particular chords use '+', not a CSV separator.
    native += ['--frames', str(a.frames)]
    if a.real_audio:
        native += ['--master-volume', '0']
    for press in a.press:
        native += ['--press', press]
    planned = launcher_dry_run(launcher, native[1:])
    try:
        plan = json.loads(planned.stdout)
    except ValueError as error:
        raise RuntimeError('public dry-run returned no JSON: ' + json.dumps({
            'returncode': planned.returncode, 'stdout': planned.stdout[-2000:],
            'stderr': planned.stderr[-2000:]}, ensure_ascii=False)) from error
    if planned.returncode or not plan.get('ok') or plan.get('launched'):
        raise RuntimeError('public dry-run failed: ' + planned.stdout[-2000:])
    if not planned_files_match(plan, winpath(source)):
        raise RuntimeError('public dry-run chose a different boot source: ' + planned.stdout[-2000:])
    if a.interpolation_hz is not None and plan.get('interpolation_hz') != a.interpolation_hz:
        raise RuntimeError('public dry-run did not apply the requested interpolation rate')
    if witness_range and plan.get('environment', {}).get('PS2_QA_MOTION_WITNESS') != witness_range:
        raise RuntimeError('public dry-run did not arm the requested motion witness range')
    plan_text = plan.get('environment', {}).get('PS2_AT1_TEXT_PACKAGE')
    # The installed INI can select a translation without a CLI override or a
    # manifest. Infer that default from the actual plan; explicit requests still
    # have to match the executed language in accepted().
    expected_language = a.language or ('ru-opening' if plan_text else 'japanese')
    if a.require_nemo_arrival and not plan_text:
        raise RuntimeError('the selected resource manifest did not configure a translation')
    if a.check_first_save and any(data.iterdir()):
        raise RuntimeError('first-save check requires a native plan and an empty isolated player directory after dry-run')
    card_seed = None
    if a.qa_card_evidence:
        card = read_qa_card(a.qa_card_evidence)
        card_seed = hashlib.sha256(card).hexdigest()
        with (data/'card.ps2').open('xb') as destination:
            destination.write(card)
    snapshot = data / 'closing.ppm'
    present_dir = data / 'presented'
    timing_path = data / 'frame-timing.txt'
    if not a.real_audio:
        native += ['--silent']
    if a.frame_timing:
        native += ['--frame-timing', winpath(timing_path)]
        if a.hitch_ms is not None:
            native += ['--hitch-ms', str(a.hitch_ms)]
        if a.qa_clut_observe:
            native += ['--qa-clut-observe']
    elif a.present_frame:
        present_dir.mkdir()
        native += ['--present-dir', winpath(present_dir)]
        for frame in a.present_frame:
            native += ['--present-frame', str(frame)]
    elif not witness_range:
        native += ['--snapshot', winpath(snapshot)]
    config = {'executable': native[0], 'command_line': subprocess.list2cmdline(native),
              # Deliberately not the payload cwd: the launcher must resolve itself.
              'cwd': winpath(data), 'log': winpath(out / 'launcher.log'), 'timeout_seconds': a.timeout,
              # The retired JIT flag must be sanitized too, not propagated to PLAYER.
              'environment': {'PS2_NO_LIMIT': '1', 'PS2_EE_LIVE': '1',
                              'PS2_AT1_TEXT_PACKAGE': 'intentional-inherited-bad-package',
                              'PS2_AT1_UI_PACKAGE': 'intentional-inherited-bad-ui-package',
                              'SDL_VIDEODRIVER': 'intentional-inherited-bad-driver'}}
    # The Windows worker sets this explicitly, and the embedded launcher
    # preserves it. Keep the actual payload in the receipt; no WSLENV needed.
    if a.encounter_source is not None:
        config['environment']['AT1_QA_ENCOUNTER_SOURCE'] = a.encounter_source
    if a.qa_rgb24_pair_audit:
        config['environment']['AT1_RGB24_PAIR_AUDIT'] = '1'
    if a.pipeline_timing:
        config['environment']['AT1_SOURCE_ACK_ROUTE'] = '1'
        config['environment']['AT1_HAL_QUEUE_TIMING'] = '1' if a.pipeline_timing == 'gpu' else '0'
    cfg = out / 'private-launch.json'
    cfg.write_text(json.dumps(config, ensure_ascii=False), encoding='utf-8')
    command = ['/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe', '-NoProfile', '-NoLogo',
               '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File',
               winpath(Path(__file__).with_name('windows_private_launch.ps1')), '-Config', winpath(cfg)]
    start = time.monotonic()
    with (out / 'private-launch.log').open('wb') as log:
        result = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, check=False)
    private_lines = (out / 'private-launch.log').read_text(encoding='utf-8-sig', errors='replace').splitlines()
    public_lines = (out / 'launcher.log').read_text(encoding='utf-8-sig', errors='replace').splitlines() if (out / 'launcher.log').is_file() else []
    def last_json(lines):
        for line in reversed(lines):
            try:
                value = json.loads(line)
                if isinstance(value, dict): return value
            except ValueError:
                pass
        return {}
    private, public = last_json(private_lines), last_json(public_lines)
    text = read_native_log(data, private, public)
    if text:
        (out / 'native.log').write_text(text, encoding='utf-8')
    frames = re.findall(r'\[ee\] stopped after ([0-9]+) frames', text)
    halts = [line for line in text.splitlines() if '[ee] halted:' in line]

    pace = [line for line in text.splitlines() if '[pace]' in line]
    motion_witness = None
    if a.qa_motion_witness:
        timing, presents, capture, generated, evidence_error = None, [], None, [], None
        try:
            motion_witness = retain_motion_witness(data, out, a.qa_motion_witness)
        except ValueError as error:
            evidence_error = str(error)
        except OSError:
            evidence_error = 'cannot publish private motion witness textures'
    else:
        timing, presents, capture, generated, evidence_error = collect_frame_evidence(
            a, out, timing_path, present_dir, snapshot)
    evidence_ok = evidence_error is None
    scene_audit = None
    if a.scene_audit:
        try:
            scene_audit = summarize_scene_audit(text.splitlines(), a.scene_audit)
            if scene_audit['missing']:
                raise ValueError(f"incomplete scene audit: {scene_audit['recorded']} records, "
                                 f"first missing interval {scene_audit['missing'][0]}")
        except ValueError as error:
            evidence_ok = False
            evidence_error = '; '.join(filter(None, (evidence_error, str(error))))
    ok = accepted(private, public, text, a.frames, evidence_ok, result.returncode, expected_language,
                  presentation_required=True)
    nemo_arrival = nemo_arrival_seen(text) if a.require_nemo_arrival else None
    if a.require_nemo_arrival and not nemo_arrival:
        ok = False
    if not source_plan_matches(public) or not mounted_from(text, winpath(source)):
        ok = False
    fresh_save = None
    if a.check_first_save:
        card = data / 'card.ps2'
        fresh_save = first_save_ready(card, winpath(card), text)
        ok = ok and fresh_save
    if a.no_hd and not external_hd_disabled(plan, text):
        ok = False
    surface = re.findall(r'^\[gpu\] presenting with (\w+) \(the surface offers [^\r\n]+\), frame latency ([^\r\n]+)\r?$', text, re.M)
    surface_mode, surface_latency = surface[-1] if surface else (None, None)
    expected_mode = {'fifo':'Fifo','mailbox':'Mailbox','immediate':'Immediate','relaxed':'FifoRelaxed'}.get(a.present_mode or '')
    expected_latency = (None if a.frame_latency is None else
                        'default' if a.frame_latency == 0 else str(a.frame_latency))
    if ((expected_mode and surface_mode != expected_mode) or
            (expected_latency and surface_latency != expected_latency)):
        ok = False
    backend = re.findall(r'^\[gpu\] graphics API: (Vulkan|Direct3D 12)(?: |\r?$)', text, re.M)
    actual_backend = {'Vulkan':'vulkan','Direct3D 12':'dx12'}.get(backend[-1]) if backend else None
    requested_backend = a.gpu_backend
    if requested_backend is not None and actual_backend != requested_backend:
        ok = False
    audio_lines = re.findall(r'^\[audio\] (?:default output |selected output )[^\r\n]*'
                             r'\(([^()\r\n]+)\)(?::|;)[^\r\n]*callback PCM16 stereo 48000 Hz', text, re.M)
    audio_driver = audio_lines[-1] if audio_lines else None
    if a.real_audio and (not audio_driver or audio_driver.casefold() in {'dummy', 'disk'}):
        ok = False
        evidence_error = '; '.join(filter(None, (evidence_error, 'normal audio device not observed')))
    with launcher.open('rb') as binary:
        executable_sha = hashlib.file_digest(binary, 'sha256').hexdigest()
    route = {
        'boot_manifest_sha256': hashlib.sha256((source / 'manifest.json').read_bytes()).hexdigest(),
        'inputs': a.press,
        'viewport': [a.width, a.height, a.render_percent, a.widescreen, a.fullscreen],
        'skip_opening': a.skip_opening,
    }
    adapter = next((line for line in text.splitlines()
                    if line.startswith('[gpu] ') and (' on Vulkan' in line or ' on Direct3D 12' in line)), None)
    pipeline_timing = None
    if a.pipeline_timing:
        pipeline_timing = {
            'mode': a.pipeline_timing,
            'boot_manifest_sha256': hashlib.sha256((source / 'manifest.json').read_bytes()).hexdigest(),
            'inputs': a.press,
            'viewport': [a.width, a.height, a.render_percent, a.widescreen, a.fullscreen],
            'pacing': [a.fps_limit, a.interpolation_hz, a.frame_latency],
            'skip_opening': a.skip_opening,
            'adapter': next((line for line in text.splitlines()
                             if line.startswith('[gpu] ') and (' on Vulkan' in line or ' on Direct3D 12' in line)), None),
        }
    report = {'scope': 'public entry -> cold boot -> private HWND -> paced frame; '
                       + ('normal audio (output muted)' if a.real_audio else 'dummy audio'),
              'audio_output': {'requested': 'normal' if a.real_audio else 'dummy', 'driver': audio_driver},
              'public_entrypoint': launcher.name, 'single_process_entry': True,
              'boot_source': {'kind': 'game-data', 'path': str(source),
                              'inside_player': source.is_relative_to(root), 'explicit_override': a.game_data is not None},
              'renderer': 'native', 'language': expected_language,
              'route': route, 'adapter': adapter,
              'gpu_backend': {'requested': requested_backend, 'actual': actual_backend},
              'resource_pack': {'path': str(a.resource_pack.resolve()),
                                'sha256': hashlib.sha256(a.resource_pack.read_bytes()).hexdigest(),
                                'planned_text_package': plan_text} if a.resource_pack else None,
              'nemo_arrival_published': nemo_arrival,
              'first_save_ready': fresh_save,
              'qa_card_seed_sha256': card_seed,
              'hd_disabled': a.no_hd,
              'presentation_settings': presentation_settings(text),
              'presentation_statistics': presentation_statistics(text),
              'presentation_deadline': presentation_deadline(text),
              'interpolation_hz': {'requested': a.interpolation_hz, 'planned': plan.get('interpolation_hz')},
              'surface_presentation': {'requested_mode': a.present_mode, 'actual_mode': surface_mode,
                                       'requested_latency_hint': a.frame_latency, 'actual_latency_hint': surface_latency},
              'root': str(root), 'launcher_sha256': executable_sha,
              'runner_sha256': executable_sha,
              'requested_frames': a.frames, 'observed_frames': int(frames[-1]) if frames else None,
              'elapsed_seconds': round(time.monotonic() - start, 3), 'private_launch': private,
              'public_result': public, 'capture': capture, 'presented_frames': presents,
              'motion_witness': motion_witness,
              'frame_timing': timing, 'evidence_error': evidence_error, 'picture_cadence': pace,
              'pipeline_timing': pipeline_timing,
              'scene_audit': scene_audit,
              'native_failure_lines': native_failure_lines(text),
              'speed_limiter': 'enabled' if '[pace] PS2_NO_LIMIT is set:' not in text else 'disabled', 'halt_lines': halts,
              'summary_lines': [s for s in text.splitlines() if any(x in s for x in ['[video]', '[native-snapshot]', '[window]', '[gpu]', '[mc]', '[ee]', '[at1-text]'])][-30:],
              'exit_code': 0 if ok else 2}
    (out / 'public-probe.json').write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    with zipfile.ZipFile(out / 'public-probe.zip', 'w', zipfile.ZIP_DEFLATED) as archive:
        for name in ['public-probe.json', 'private-launch.json', 'private-launch.log', 'launcher.log', 'native.log', *generated]:
            if (out / name).is_file(): archive.write(out / name, name)
    print(json.dumps(report, ensure_ascii=False, indent=2), flush=True)
    return report['exit_code']


if __name__ == '__main__':
    raise SystemExit(main())
