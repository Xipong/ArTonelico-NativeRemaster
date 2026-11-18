#!/usr/bin/env python3
"""Exercise a relocated public launcher with native component game data.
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
import subprocess
import time
import zipfile


def winpath(path: Path) -> str:
    return subprocess.check_output(['wslpath', '-w', str(path.resolve())], text=True).strip()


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


def external_hd_disabled(plan: dict, text: str) -> bool:
    """A locale-only replacement index is not an external HD pack."""
    env = plan.get('environment', {})
    if env.get('PS2_NATIVE_TEXTURES') or env.get('PS2_PCSX2_GS_TEXTURES') or '[hd-texture]' in text:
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


def accepted(private: dict, public: dict, text: str, frames: int, snapshot_present: bool, transport_code: int, renderer: str = 'pcsx2', language: str = 'japanese', presentation_required: bool = False) -> bool:
    stopped = re.findall(r'\[ee\] stopped after ([0-9]+) frames', text)
    bad_halts = [line for line in text.splitlines() if '[ee] halted:' in line and 'frame limit reached' not in line]
    # '[pace] ... (pace: off)' is optional picture-repeat/cadence processing,
    # NOT the 60Hz clock limiter. no_limit() logs the following exact marker on
    # its first executed frame when speed limiting is disabled.
    configured='[at1-text] configured' in text
    ui=[dict((k,int(v)) for k,v in re.findall(r'([a-z_]+)=([0-9]+)(?= |$)',line)) for line in text.splitlines() if '[at1-ui]' in line and 'targets=' in line]
    language_ok=(not configured) if language=='japanese' else (language=='ru-opening' and configured and bool(ui) and ui[-1].get('draw',0)>0 and ui[-1].get('metrics',0)>0 and ui[-1].get('refusals',-1)==0)
    stats=presentation_statistics(text)
    presentation_ok=(not presentation_required or
        bool(stats and stats.get('presents',0)>=min(10,max(1,frames//120)) and
             stats.get('failed',0)-stats.get('capped',0)<=stats.get('presents',0)))
    return bool(language_ok and presentation_ok and transport_code == 0 and private.get('child_exit_code') == 0 and not private.get('timed_out')
                and public.get('launched') is True and public.get('ok') is True
                and public.get('child_exit_code') == 0 and stopped and int(stopped[-1]) == frames
                and not bad_halts and '[sys] unhandled' not in text and snapshot_present
                and (renderer != 'native' or '[window] presenting through WebGPU' in text)
                and '[pace] PS2_NO_LIMIT is set:' not in text)


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root', required=True, type=Path)
    p.add_argument('--game-data', type=Path, help='native component tree; defaults to root/game-data')
    p.add_argument('--frames', type=int, default=1200)
    p.add_argument('--timeout', type=int, default=150)
    p.add_argument('--route', action='store_true', help='explicit bounded controller route through the first battle, up to 30000 frames')
    p.add_argument('--renderer', choices=['native', 'pcsx2'], help='explicit override; otherwise read actual public dry-run plan')
    p.add_argument('--check-first-save', action='store_true', help='require native initialization and mounting of a fresh default save file (use a route that reaches the card)')
    p.add_argument('--language', choices=['japanese', 'ru-opening'], default='japanese')
    p.add_argument('--no-hd', action='store_true', help='exercise launcher HD disable override against configured INI')
    p.add_argument('--fps-limit', type=int, help='explicit native presentation-cap consumer smoke')
    p.add_argument('--cursor-scale', choices=['auto','100','150','200'], help='explicit cursor policy in public plan')
    p.add_argument('--width', type=int, default=1280, help='actual QA client width, not a performance fallback')
    p.add_argument('--height', type=int, default=800, help='actual QA client height')
    raster = p.add_mutually_exclusive_group()
    raster.add_argument('--scale', type=int, choices=range(1,7), help='explicit legacy GS sample grid')
    raster.add_argument('--render-percent', type=int, choices=(50,75,100,125,150,200), help='public output-relative raster setting')
    p.add_argument('--widescreen', choices=('0','1'), help='public projection override')
    p.add_argument('--press', action='append', default=[], help='bounded original native input timeline')
    a = p.parse_args()
    max_frames, max_timeout = (30000,900) if a.route else (14400,600)
    if not os.environ.get('AGENT_RUN_DIR') or not 1 <= a.frames <= max_frames or not 1 <= a.timeout <= max_timeout:
        p.error(f'use agent-storage; bounded frames 1..{max_frames} and timeout 1..{max_timeout}')
    if a.fps_limit is not None and not 0 <= a.fps_limit <= 2147483647:
        p.error('fps-limit must be 0..2147483647')
    if not 1 <= a.width <= 2147483647 or not 1 <= a.height <= 2147483647:
        p.error('width/height must be positive int32')
    root = a.root.resolve(strict=True)
    try:
        source = boot_source(root, a.game_data)
    except ValueError as error:
        p.error(str(error))
    runner = root / 'ArTonelico.exe'
    manifest = root / 'package-manifest.json'
    provenance = json.loads(manifest.read_text(encoding='utf-8')).get('provenance', {}) if manifest.is_file() else {}
    embedded = provenance.get('entrypoint') == {'format': 'at1-embedded-windows-v1', 'public': runner.name}
    launcher = runner if embedded else root / 'ArTonelicoLauncher.exe'
    if not launcher.is_file() or not runner.is_file():
        p.error('root must contain public launcher and native runtime')
    out = Path(os.environ['AGENT_OUT_DIR'])
    data = Path(os.environ['AGENT_RUN_DIR']) / 'isolated-user-data'
    data.mkdir()
    native = [winpath(launcher), '--non-interactive', *installed_source_args(source if a.game_data is not None else None),
              '--profile', 'custom', '--width', str(a.width), '--height', str(a.height),
              '--user-data', winpath(data)]
    if a.render_percent is not None:
        native += ['--render-percent', str(a.render_percent)]
    else:
        native += ['--scale', str(a.scale or 2)]
    if a.widescreen is not None:
        native += ['--widescreen', a.widescreen]
    if a.renderer:
        native += ['--renderer', a.renderer]
    if a.language!='japanese':
        native += ['--language', a.language]
    if a.no_hd:
        native += ['--no-hd']
    if a.fps_limit is not None:
        native += ['--fps-limit', str(a.fps_limit)]
    if a.cursor_scale is not None:
        native += ['--cursor-scale', a.cursor_scale]
    planned = subprocess.run([str(launcher), *native[1:], '--dry-run'], capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=30)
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
    renderer = plan.get('renderer')
    if renderer not in ('native', 'pcsx2'):
        raise RuntimeError('unknown renderer from public plan')
    if a.check_first_save and (renderer != 'native' or any(data.iterdir())):
        raise RuntimeError('first-save check requires a native plan and an empty isolated player directory after dry-run')
    snapshot = data / ('closing.ppm' if renderer == 'native' else 'closing.bmp')
    native += ['--frames', str(a.frames), '--snapshot', winpath(snapshot), '--silent']
    for press in a.press:
        native += ['--press', press]
    config = {'executable': native[0], 'command_line': subprocess.list2cmdline(native),
              # Deliberately not the payload cwd: the launcher must resolve itself.
              'cwd': winpath(data), 'log': winpath(out / 'launcher.log'), 'timeout_seconds': a.timeout,
              'environment': {'PS2_NO_LIMIT': '1', 'PS2_EE_LIVE': '1',
                              'PS2_AT1_TEXT_PACKAGE': 'intentional-inherited-bad-package',
                              'PS2_AT1_UI_PACKAGE': 'intentional-inherited-bad-ui-package',
                              'SDL_VIDEODRIVER': 'intentional-inherited-bad-driver'}}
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
    text = ''
    log_name = public.get('log')
    if log_name:
        actual = Path(subprocess.check_output(['wslpath', '-u', log_name], text=True).strip())
        # Never collect an unrelated log returned by a broken or stale fixture.
        if not actual.resolve().is_relative_to(data.resolve()):
            raise RuntimeError('public launcher log escaped isolated user data')
        text = actual.read_text(encoding='utf-8', errors='replace')
        (out / 'native.log').write_text(text, encoding='utf-8')
    frames = re.findall(r'\[ee\] stopped after ([0-9]+) frames', text)
    halts = [line for line in text.splitlines() if '[ee] halted:' in line]

    pace = [line for line in text.splitlines() if '[pace]' in line]
    ok = accepted(private, public, text, a.frames, snapshot.is_file(), result.returncode, renderer, a.language,
                  presentation_required=renderer=='native')
    if not source_plan_matches(public) or not mounted_from(text, winpath(source)):
        ok = False
    fresh_save = None
    if a.check_first_save:
        card = data / 'card.ps2'
        fresh_save = first_save_ready(card, winpath(card), text)
        ok = ok and fresh_save
    if a.no_hd and not external_hd_disabled(plan, text):
        ok = False
    capture = None
    if snapshot.is_file():
        from PIL import Image
        with Image.open(snapshot) as im:
            im.save(out / 'last-frame.png')
            capture = {'file': 'last-frame.png', 'size': list(im.size), 'domain': 'native GPU display_frame' if renderer == 'native' else 'actual GS internal frame before display aspect-fit'}
    report = {'scope': 'public entry -> cold boot -> private HWND -> paced frame; dummy audio',
              'public_entrypoint': launcher.name, 'single_process_entry': embedded,
              'boot_source': {'kind': 'game-data', 'path': str(source),
                              'inside_player': source.is_relative_to(root), 'explicit_override': a.game_data is not None},
              'renderer': renderer, 'language': a.language,
              'first_save_ready': fresh_save,
              'hd_disabled': a.no_hd,
              'presentation_statistics': presentation_statistics(text),
              'root': str(root), 'launcher_sha256': hashlib.sha256(launcher.read_bytes()).hexdigest(),
              'runner_sha256': hashlib.sha256(runner.read_bytes()).hexdigest(),
              'requested_frames': a.frames, 'observed_frames': int(frames[-1]) if frames else None,
              'elapsed_seconds': round(time.monotonic() - start, 3), 'private_launch': private,
              'public_result': public, 'capture': capture, 'picture_cadence': pace,
              'speed_limiter': 'enabled' if '[pace] PS2_NO_LIMIT is set:' not in text else 'disabled', 'halt_lines': halts,
              'summary_lines': [s for s in text.splitlines() if any(x in s for x in ['[video]', '[external-gs]', '[native-snapshot]', '[window]', '[gpu]', '[mc]', '[ee]', '[at1-text]'])][-30:],
              'exit_code': 0 if ok else 2}
    (out / 'public-probe.json').write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    with zipfile.ZipFile(out / 'public-probe.zip', 'w', zipfile.ZIP_DEFLATED) as archive:
        for name in ['public-probe.json', 'private-launch.json', 'private-launch.log', 'launcher.log', 'native.log', 'last-frame.png']:
            if (out / name).is_file(): archive.write(out / name, name)
    print(json.dumps(report, ensure_ascii=False, indent=2), flush=True)
    return report['exit_code']


if __name__ == '__main__':
    raise SystemExit(main())
