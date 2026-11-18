#!/usr/bin/env python3
"""Run an isolated bounded native-game probe and retain a compact factual receipt."""
from __future__ import annotations
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import statistics as frame_statistics
import time
import zipfile

# Exact sibling import also supports callers loading this script by file path.
_layout_spec = importlib.util.spec_from_file_location('_at1_resume_layout', Path(__file__).with_name('native_state_layout.py'))
state_layout = importlib.util.module_from_spec(_layout_spec)
_layout_spec.loader.exec_module(state_layout)


def execution_code(code: int | None, timed_out: bool, text: str) -> int:
    if timed_out:
        return 124
    if code:
        return code
    # Upstream can return zero after an EE stop. Do not turn a missing
    # translation/unhandled syscall into a green acceptance result.
    halts = [line for line in text.splitlines() if '[ee] halted:' in line]
    if any('frame limit reached' not in line for line in halts):
        return 2
    if '[sys] unhandled' in text or '[ee] stopped after' not in text:
        return 2
    return 0


def prepare_qa_resume(state: Path, source_card: Path, run: Path, stop_frame: int) -> dict:
    """Copy an explicitly selected QA checkpoint/card; never launch against sources.

    Versioned header/resource-prefix preflight only. The native reader still
    validates the verified package and full machine state.
    --frames remains the runtime's absolute stopping frame, not a duration.
    """
    state, source_card = state.resolve(strict=True), source_card.resolve(strict=True)
    if not state.is_file() or not source_card.is_file() or state == source_card or not source_card.stat().st_size:
        raise ValueError('explicit distinct QA state and nonempty QA card required')
    with state.open('rb') as f:
        layout = state_layout.read_layout(f)
    loaded_frame = layout.frame
    if stop_frame <= loaded_frame:
        raise ValueError('absolute --frames must exceed checkpoint frame')
    targets = (run/'resume.state', run/'card.ps2', run/'resume.state.ps2')
    if any(p.exists() or p.is_symlink() for p in targets):
        raise ValueError('fresh owned resume targets required; refusing overwrite')
    def copy(source: Path, target: Path) -> str:
        before = source.stat(); digest = hashlib.sha256()
        with source.open('rb') as inp, target.open('xb') as out:
            for chunk in iter(lambda: inp.read(1024*1024), b''):
                out.write(chunk); digest.update(chunk)
        after = source.stat()
        if (before.st_dev,before.st_ino,before.st_size,before.st_mtime_ns) != (after.st_dev,after.st_ino,after.st_size,after.st_mtime_ns):
            raise ValueError('QA source changed while copying')
        return digest.hexdigest()
    state_sha = copy(state, targets[0]); card_sha = copy(source_card, targets[1])
    if copy(targets[1], targets[2]) != card_sha:
        raise ValueError('QA checkpoint card sidecar copy mismatch')
    return {'scope':'explicit QA copies only; native reader owns full validation',
            **layout.metadata(),
            'source_state':str(state),'source_card':str(source_card),
            'state_sha256':state_sha,'card_sha256':card_sha,
            'loaded_frame':loaded_frame,'absolute_stop_frame':stop_frame,
            'planned_advance_frames':stop_frame-loaded_frame,'owned_state':str(targets[0]),
            'owned_card':str(targets[1]),'source_paths_passed_to_runtime':False}


def presented_ppm(path: Path, frame: int) -> dict:
    with path.open('rb') as stream:
        magic, provenance, extent, maxval = (stream.readline(256) for _ in range(4))
        pixel_bytes = os.fstat(stream.fileno()).st_size - stream.tell()
    meta = re.fullmatch(rb'# native-wgpu-drawable source_frame=(\d+) gs=(\d+)x(\d+) viewport=(\d+),(\d+),(\d+),(\d+) blit_flags=0x([0-9a-f]+)\n', provenance)
    extent = re.fullmatch(rb'([1-9]\d*) ([1-9]\d*)\n', extent)
    if magic != b'P6\n' or maxval != b'255\n' or not meta or not extent or int(meta[1]) != frame:
        raise ValueError('wrong PPM provenance')
    width, height = map(int, extent.groups())
    x, y, w, h = map(int, meta.groups()[3:7])
    if pixel_bytes != width * height * 3 or not w or not h or x + w > width or y + h > height:
        raise ValueError('wrong PPM payload or viewport')
    return {'source_frame': frame, 'drawable': [width, height], 'gs': [int(meta[2]), int(meta[3])],
            'viewport': [x, y, w, h], 'blit_flags': int(meta[8], 16)}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runner', type=Path, required=True)
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--disc', type=Path, required=True, help='native disc.at1layout index')
    parser.add_argument('--frames', type=int, default=600)
    parser.add_argument('--timeout', type=int, default=180)
    parser.add_argument('--press', action='append', default=[])
    parser.add_argument('--resume-state', type=Path, help='explicit owned QA v11/v12 checkpoint; preflight only, copied before native validation/load; --frames is absolute')
    parser.add_argument('--resume-card', type=Path, help='required matching QA card, copied into the new isolated run')
    parser.add_argument('--live', action='store_true', help='allow compile-on-demand for a diagnostic run')
    parser.add_argument('--game-dir', type=Path, help='private persistent exploration cache; saves remain isolated')
    parser.add_argument('--trace', action='store_true')
    parser.add_argument('--threaded', action='store_true', help='exercise the window-style render/VU threads without opening a window')
    parser.add_argument('--gs-bundle', type=Path, help='optional PCSX2 GS bundle; uses a real private Win32 window, never headless readback')
    parser.add_argument('--native-window', action='store_true', help='own WGPU renderer in private Win32 HWND; explicit closing PPM required')
    parser.add_argument('--present-at', action='append', default=[], metavar='FRAME',
                        help='require exact post-overlay WGPU drawable capture (repeatable; --native-window only)')
    parser.add_argument('--live-status', type=Path, help='new owned process-identity JSON; .cancel companion stops only that owned child')
    parser.add_argument('--paced', action='store_true', help='leave normal clock/audio speed limiting enabled for window measurement')
    parser.add_argument('--frame-every', type=int, default=300, help='headless capture interval; not window FPS')
    parser.add_argument('--frame-timing', action='store_true', help='retain actual per-frame native clock measurements')
    parser.add_argument('--widescreen', action='store_true', help='request the source-bound projection core, not output stretch')
    parser.add_argument('--skip-opening', action='store_true', help='request only the source-bound title-opening skip')
    parser.add_argument('--require-opening-skip', action='store_true', help='require one skip and original cleanup in this bounded run')
    parser.add_argument('--textures', type=Path, help='original replacement pack directory, read-only; native WGPU or external GS')
    parser.add_argument('--resolution', default='1280x800', help='private window client size')
    raster = parser.add_mutually_exclusive_group()
    raster.add_argument('--scale', type=int, choices=range(1, 7), help='legacy integer GS scale')
    raster.add_argument('--render-percent', type=int, choices=(50, 75, 100, 125, 150, 200),
                        help='native window raster target (default 100; never combined with legacy scale)')
    parser.add_argument('--text-package', type=Path, help='source-bound AT1RU02/03 test package, never enabled implicitly')
    parser.add_argument('--ui-text-package', type=Path, help='explicit source-bound AT1UI01 package')
    parser.add_argument('--require-ui', action='store_true', help='require real translated UI draw, metrics and no UI refusals')
    parser.add_argument('--text-source', type=Path, help='explicit extracted retail ELF/RPK for a text-source diagnostic')
    parser.add_argument('--text-mode', choices=['present', 'observe'], default='present')
    parser.add_argument('--text-font', type=Path, help='explicit bundled primary TTF for this private test')
    parser.add_argument('--fixed-text', action='store_true', help='diagnose V2 without proportional metrics')
    parser.add_argument('--require-text', action='store_true', help='require observed source or actual substitutions/glyphs at this scenario boundary')
    args = parser.parse_args()
    if not os.environ.get('AGENT_OUT_DIR'):
        parser.error('run through agent-storage')
    if args.frames < 1 or args.timeout < 1:
        parser.error('probe frames and timeout must be positive')
    if args.frame_every < 1 or (args.native_window and args.gs_bundle):
        parser.error('positive frame-every and exactly one window backend required')
    if args.render_percent is not None and not args.native_window:
        parser.error('--render-percent requires --native-window')
    if args.present_at and (not args.native_window or len(args.present_at) > 64 or
                            any(not re.fullmatch(r'[1-9][0-9]{0,9}', f) or int(f) > min(args.frames, 0xffffffff)
                                for f in args.present_at)):
        parser.error('--present-at requires --native-window and up to 64 positive frame numbers within --frames and uint32')
    present_frames = sorted(set(map(int, args.present_at)))
    if args.require_opening_skip and not args.skip_opening:
        parser.error('--require-opening-skip requires --skip-opening')
    if args.textures and not (args.gs_bundle or args.native_window):
        parser.error('--textures requires --native-window or --gs-bundle')
    if args.live_status and (not (args.native_window or args.gs_bundle) or args.live_status.exists()):
        parser.error('--live-status requires a private window route and a new output path')
    if args.disc.suffix.lower() != '.at1layout':
        parser.error('--disc requires a native .at1layout index; import ISO/PAK before launching')
    if (args.text_source or args.text_font or args.require_text or args.fixed_text or args.ui_text_package or args.require_ui) and not args.text_package:
        parser.error('text options require --text-package')
    if args.require_ui and not args.ui_text_package:
        parser.error('--require-ui requires --ui-text-package')
    if bool(args.resume_state) != bool(args.resume_card):
        parser.error('--resume-state and --resume-card must be selected together')
    if args.resume_state and (args.text_package or args.widescreen or args.skip_opening):
        parser.error('QA resume preserves native cold-boot refusal for text/projection/opening patches')
    out = Path(os.environ['AGENT_OUT_DIR'])
    shots = out / 'frames'
    shots.mkdir()
    game = args.game_dir.resolve() if args.game_dir else Path(os.environ['AGENT_RUN_DIR']) / 'game'
    game.mkdir(parents=True, exist_ok=True)
    card = Path(os.environ['AGENT_RUN_DIR']) / 'card.ps2'
    resume = prepare_qa_resume(args.resume_state,args.resume_card,Path(os.environ['AGENT_RUN_DIR']),args.frames) if args.resume_state else None
    windows = args.runner.suffix.lower() == '.exe'
    def target_path(path: Path) -> str:
        return (subprocess.check_output(['wslpath', '-w', str(path.resolve())], text=True).strip()
                if windows else str(path.resolve()))
    command = [str(args.runner.resolve(strict=True)), target_path(args.elf.resolve(strict=True))]
    command += ['--disc', target_path(args.disc.resolve(strict=True)), '--frames', str(args.frames),
               '--misses', target_path(out / 'misses.txt'), '--memcard', target_path(card),
               '--game-dir', target_path(game), '--no-record']
    if resume:
        command += ['--load-state', target_path(Path(resume['owned_state']))]
    if args.widescreen:
        command += ['--widescreen']
    if args.skip_opening:
        command += ['--skip-title-opening']
    window_route = bool(args.gs_bundle or args.native_window)
    if window_route:
        if not windows or args.threaded or args.timeout > 3600:
            parser.error('external GS requires Windows/window route and timeout <= 3600; not --threaded')
        command += ['--window']
    else:
        command += ['--frames-dir', target_path(shots), '--frame-every', str(args.frame_every), '--frame-at', '60']
    for press in args.press:
        command += ['--press', press]
    if args.trace:
        command += ['--trace-syscalls', '--trace-io', '--trace-iop']
    environment = os.environ.copy()
    for key in ('PS2_PRESENT_CAPTURE_DIR', 'PS2_PRESENT_CAPTURE_FRAMES'):
        environment.pop(key, None)
    if present_frames:
        environment['PS2_PRESENT_CAPTURE_DIR'] = target_path(shots)
        environment['PS2_PRESENT_CAPTURE_FRAMES'] = ','.join(map(str, present_frames))
    environment['PS2_AT1_UI_PACKAGE'] = target_path(args.ui_text_package.resolve(strict=True)) if args.ui_text_package else ''
    environment['PS2_EE_LIVE'] = target_path(game / 'ee-live') if args.live else '0'
    environment['PS2_VU_LIVE'] = '0'
    if args.frame_timing:
        environment['PS2_FRAME_LOG'] = target_path(out / 'frame-timing.txt')
    environment['PS2_VU_CXX'] = (target_path(Path('/home/xipong/agent-work-main/toolchains/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'))
                                if windows else shutil.which('clang++') or '')
    if args.threaded:
        environment['PS2_THREADS'] = '1'
    if args.text_package:
        font = (args.text_font or Path(__file__).resolve().parents[1] / 'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf').resolve(strict=True)
        environment.update({'PS2_AT1_TEXT_PACKAGE': target_path(args.text_package.resolve(strict=True)),
                            'PS2_AT1_TEXT_SOURCE': target_path(args.text_source.resolve(strict=True)) if args.text_source else '',
                            'PS2_AT1_TEXT_MODE': args.text_mode, 'PS2_AT1_TEXT_FONT': target_path(font),
                            'PS2_AT1_TEXT_FONT_PROFILE': 'mplus-rounded-medium',
                            'PS2_AT1_TEXT_PROPORTIONAL': '0' if args.fixed_text else '1'})
    snapshot = shots / 'external-last.bmp'
    if window_route:
        environment.pop('PS2_RENDER_PERCENT', None)
        environment.pop('PS2_SCALE', None)
    if args.native_window:
        snapshot = shots / 'native-last.ppm'
        match = re.fullmatch(r'([1-9][0-9]{0,9})[xX]([1-9][0-9]{0,9})', args.resolution)
        if not match or any(int(x) > 2147483647 for x in match.groups()):
            parser.error('expected positive WxH resolution')
        environment.update({'PS2_GS_BACKEND': '', 'PS2_GS': 'gpu',
                            'PS2_NATIVE_SNAPSHOT': target_path(snapshot),
                            'PS2_WINDOW_WIDTH': match[1], 'PS2_WINDOW_HEIGHT': match[2],
                            'PS2_NO_LIMIT': '0' if args.paced else '1',
                            'SDL_AUDIODRIVER': 'dummy'})
        environment['PS2_NATIVE_TEXTURES'] = target_path(args.textures.resolve(strict=True)) if args.textures else ''
        if args.scale is None:
            environment['PS2_RENDER_PERCENT'] = str(args.render_percent or 100)
        else:
            environment['PS2_SCALE'] = str(args.scale)
    if args.gs_bundle:
        bundle = args.gs_bundle.resolve(strict=True)
        dll, resources = bundle / 'pcsx2gs.dll', bundle / 'resources'
        if not dll.is_file() or not (resources / 'shaders').is_dir():
            parser.error('--gs-bundle requires pcsx2gs.dll and resources/shaders')
        match = re.fullmatch(r'([1-9][0-9]{0,9})[xX]([1-9][0-9]{0,9})', args.resolution)
        if not match or any(int(x) > 2147483647 for x in match.groups()):
            parser.error('expected positive WxH resolution')
        cache = Path(os.environ['AGENT_RUN_DIR']) / 'gs-cache'
        environment.update({'PS2_GS_BACKEND': 'pcsx2', 'PS2_PCSX2_GS_DLL': target_path(dll),
                            'PS2_PCSX2_GS_RESOURCES': target_path(resources),
                            'PS2_PCSX2_GS_CACHE': target_path(cache),
                            'PS2_PCSX2_GS_TEXTURES': target_path(args.textures.resolve(strict=True)) if args.textures else '',
                            'PS2_PCSX2_GS_SNAPSHOT': target_path(snapshot),
                            'PS2_WINDOW_WIDTH': match[1], 'PS2_WINDOW_HEIGHT': match[2],
                            'PS2_SCALE': str(args.scale or 1), 'PS2_NO_LIMIT': '0' if args.paced else '1',
                            'SDL_AUDIODRIVER': 'dummy', 'DOD_TEXTURE_TRACE': '1'})
    if windows:
        # WSL does not forward arbitrary Linux env vars to a Windows child. In
        # particular, a silent loss of PS2_EE_LIVE would invalidate an AOT probe.
        environment['TEMP'] = target_path(Path(os.environ['AGENT_RUN_DIR']))
        environment['TMP'] = environment['TEMP']
        forward = {key for key in environment if key.startswith('PS2_')} | {'TEMP', 'TMP'}
        inherited = [item for item in environment.get('WSLENV', '').split(':')
                     if item and item.split('/')[0] not in forward]
        environment['WSLENV'] = ':'.join(inherited + sorted(forward))
    started = time.time()
    timed_out = False
    code = None
    log = out / 'native.log'
    launch = None
    print('+', ' '.join(command), flush=True)
    if window_route:
        native_command = [target_path(args.runner), *command[1:]]
        config = {'executable': native_command[0], 'command_line': subprocess.list2cmdline(native_command),
                  'cwd': target_path(game), 'log': target_path(log), 'timeout_seconds': args.timeout,
                  'environment': {k: v for k, v in environment.items() if k.startswith(('PS2_', 'SDL_', 'DOD_'))}}
        if args.live_status:
            config['live_status'] = target_path(args.live_status)
        config_path = out / 'private-launch.json'
        config_path.write_text(json.dumps(config, ensure_ascii=False), encoding='utf-8')
        launcher = ['/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe', '-NoProfile', '-NoLogo',
                    '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File',
                    target_path(Path(__file__).with_name('windows_private_launch.ps1')), '-Config', target_path(config_path)]
        with (out / 'private-launch.log').open('wb') as stream:
            result = subprocess.run(launcher, stdout=stream, stderr=subprocess.STDOUT, env=environment, check=False)
        lines = (out / 'private-launch.log').read_text(encoding='utf-8-sig', errors='replace').splitlines()
        try:
            launch = json.loads(lines[-1])
            code, timed_out = int(launch['child_exit_code']), bool(launch['timed_out'])
        except (ValueError, KeyError, IndexError):
            code = result.returncode or 2
        if not log.exists():
            log.write_text('private launch failed; see private-launch.log\n')
    else:
        with log.open('wb') as stream:
            try:
                code = subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT, env=environment,
                                      timeout=args.timeout, check=False).returncode
            except subprocess.TimeoutExpired:
                timed_out = True
    text = log.read_text(errors='replace')
    pictures = sorted(shots.glob('*.ppm'))
    if window_route:
        pictures = [snapshot] if snapshot.is_file() else []
    captures = []
    if pictures:
        from PIL import Image, ImageStat
        for path in pictures:
            with Image.open(path) as image:
                statistics = ImageStat.Stat(image)
                retained = 'last-frame.png' if path == pictures[-1] else 'frames/' + path.stem + '.png'
                image.save(out / retained)
                captures.append({'name': path.name, 'image': retained, 'size': list(image.size),
                                 'channel_extrema': statistics.extrema, 'channel_stddev': statistics.stddev})
    misses = (out / 'misses.txt').read_text().split() if (out / 'misses.txt').exists() else []
    if not (out / 'misses.txt').exists():
        (out / 'misses.txt').write_text('')
    receipt = {'runner': str(args.runner), 'runner_sha256': hashlib.sha256(args.runner.read_bytes()).hexdigest(),
               'elf_sha256': hashlib.sha256(args.elf.read_bytes()).hexdigest(), 'command': command,
               'exit_code': code, 'timed_out': timed_out, 'elapsed_seconds': round(time.time() - started, 3),
               'requested_frames': args.frames, 'allow_live_compilation': args.live,
               'halt_lines': [line for line in text.splitlines() if 'halted:' in line or '[sys] unhandled' in line],
               'misses': misses, 'captures': captures,
               'summary_lines': [line for line in text.splitlines() if any(x in line for x in ['[run]', '[ee]', '[stats]', '[disc]', '[gs]', '[iop] missing'])][-35:]}
    if args.gs_bundle:
        receipt['external_gs'] = {'dll': str(dll), 'dll_sha256': hashlib.sha256(dll.read_bytes()).hexdigest(),
                                  'textures': str(args.textures) if args.textures else None,
                                  'requested_client': args.resolution, 'internal_scale': args.scale,
                                  'capture_domain': 'actual-external-GS-internal-frame, not desktop screenshot',
                                  'private_launch': launch,
                                  'audio': 'SDL dummy; audio acceptance not exercised',
                                  'summary_lines': [line for line in text.splitlines() if any(x in line for x in
                                                   ['[external-gs]', '[video]', '[hd-texture]', '[snapshot-aspect]'])][-40:]}
    if args.native_window:
        receipt['native_renderer'] = {'backend': 'own WGPU', 'internal_scale': args.scale,
                                      'requested_client': args.resolution, 'paced': args.paced,
                                      'textures': str(args.textures) if args.textures else None,
                                      'capture_domain': 'closing native GS display readback, not the final drawable',
                                      'shader_startup': [line for line in text.splitlines() if '[shader-startup]' in line],
                                      'hd_summary_lines': [line for line in text.splitlines() if '[native-hd]' in line][-60:],
                                      'summary_lines': [line for line in text.splitlines() if any(x in line for x in ['[gpu]', '[video]', '[window]', '[native-snapshot]', '[hitch]'])][-30:]}
    receipt['probe_exit_code'] = execution_code(code, timed_out, text)
    presented_images = []
    if present_frames:
        observations, failures = [], []
        for frame in present_frames:
            path = shots / f'present_{frame:05d}.ppm'
            try:
                info = presented_ppm(path, frame)
            except (OSError, ValueError) as error:
                failures.append({'source_frame': frame, 'error': str(error)})
                continue
            image = path.relative_to(out).as_posix()
            observations.append({**info, 'image': image})
            presented_images.append(image)
        receipt['present_capture'] = {'domain': 'native WGPU drawable submitted for presentation',
                                      'requested_frames': present_frames, 'captures': observations, 'failures': failures,
                                      'native_log': [line for line in text.splitlines() if '[present-capture]' in line][-128:]}
        if failures:
            receipt['probe_exit_code'] = receipt['probe_exit_code'] or 2
    stops = re.findall(r'\[ee\] stopped after ([0-9]+) frames', text)
    receipt['observed_frames'] = int(stops[-1]) if stops else None
    if resume:
        loaded = re.findall(r'\[state\] loaded frame ([0-9]+)',text)
        receipt['resume'] = {**resume,'native_loaded_frame':int(loaded[-1]) if loaded else None,
                             'observed_advance_frames':receipt['observed_frames']-resume['loaded_frame'] if receipt['observed_frames'] is not None else None}
        if not loaded or int(loaded[-1]) != resume['loaded_frame']:
            receipt['probe_exit_code'] = receipt['probe_exit_code'] or 2
    if receipt['probe_exit_code'] == 0 and (receipt['observed_frames'] != args.frames or (window_route and not captures)):
        receipt['probe_exit_code'] = 2
    if args.native_window and '[window] presenting through WebGPU' not in text:
        receipt['probe_exit_code'] = receipt['probe_exit_code'] or 2
    if args.frame_timing:
        table = out / 'frame-timing.txt'
        rows = [line.split() for line in table.read_text().splitlines()[1:]] if table.is_file() else []
        if not rows or any(len(row) != 8 for row in rows):
            receipt['probe_exit_code'] = receipt['probe_exit_code'] or 2
            receipt['frame_timing'] = {'status': 'missing-or-malformed'}
        else:
            wall = [float(row[1]) for row in rows]
            receipt['frame_timing'] = {'samples': len(wall), 'measured_seconds': sum(wall) / 1000,
                'refreshes_per_second': len(wall) * 1000 / sum(wall) if sum(wall) > 0 else None,
                'frame_ms_median': frame_statistics.median(wall),
                'frame_ms_p95': frame_statistics.quantiles(wall, n=100, method='inclusive')[94] if len(wall) > 1 else wall[0],
                'frame_ms_max': max(wall), 'scope': 'actual refresh clock after first frame, excludes pre-frame startup; not unique-picture FPS'}
    if args.widescreen:
        lines = [line for line in text.splitlines() if '[at1-wide]' in line]
        stats = [dict((k, int(v)) for k, v in re.findall(r'([a-z0-9_]+)=([0-9]+)(?= |$)', line)) for line in lines if '3d_hits=' in line]
        presentation = [line for line in text.splitlines() if '[at1-wide-frame]' in line]
        receipt['widescreen'] = {'summary_lines': lines, 'statistics': stats[-1] if stats else {}, 'presentation': presentation[-30:]}
        world = bool(stats and any(stats[-1].get(key, 0) > 0 for key in ['3d_hits', '2d_hits']))
        movie = any(re.search(r'dar=4:3\b.*movie_strips=[1-9][0-9]*\b', line) for line in presentation)
        receipt['widescreen'].update({'world_projection_observed': world, 'native_movie_aspect_observed': movie})
        if any('unsupported_mixed' in line or 'missing content stamp' in line for line in presentation):
            receipt['probe_exit_code'] = receipt['probe_exit_code'] or 2
        if not world and not movie:
            receipt['probe_exit_code'] = receipt['probe_exit_code'] or 2
    if args.skip_opening:
        lines = [line for line in text.splitlines() if '[at1-fastboot]' in line]
        stats = [dict((k, int(v)) for k, v in re.findall(r'([a-z_]+)=([0-9]+)(?= |$)', line)) for line in lines if 'skip_requests=' in line]
        receipt['opening_skip'] = {'summary_lines': lines, 'statistics': stats[-1] if stats else {}}
        if args.require_opening_skip and (not stats or stats[-1].get('skip_requests') != 1 or stats[-1].get('cleanups_seen') != 1):
            receipt['probe_exit_code'] = receipt['probe_exit_code'] or 2
    if args.text_package:
        text_lines = [line for line in text.splitlines() if '[at1-text]' in line]
        summaries = [dict((k, int(v)) for k, v in re.findall(r'([a-z_]+)=([0-9]+)(?= |$)', line))
                     for line in text_lines if 'parser_entries=' in line]
        text_stats = summaries[-1] if summaries else {}
        receipt['native_text'] = {'package': str(args.text_package),
                                  'package_sha256': hashlib.sha256(args.text_package.read_bytes()).hexdigest(),
                                  'mode': args.text_mode, 'proportional': not args.fixed_text,
                                  'font': str(font), 'font_sha256': hashlib.sha256(font.read_bytes()).hexdigest(),
                                  'statistics': text_stats, 'summary_lines': text_lines[-25:]}
        matched = text_stats.get('source_matches', 0) > 0 and text_stats.get('dialogues', 0) > 0
        if args.text_mode == 'present':
            matched = matched and text_stats.get('substitutions', 0) > 0 and text_stats.get('glyphs', 0) > 0 and text_stats.get('refusals', 0) == 0
        if args.require_text and not matched:
            receipt['probe_exit_code'] = receipt['probe_exit_code'] or 2
    if args.ui_text_package:
        lines = [line for line in text.splitlines() if '[at1-ui]' in line]
        values = [dict((k, int(v)) for k, v in re.findall(r'([a-z_]+)=([0-9]+)(?= |$)', line)) for line in lines if 'targets=' in line]
        ui = values[-1] if values else {}
        receipt['native_ui'] = {'package': str(args.ui_text_package),
                                'package_sha256': hashlib.sha256(args.ui_text_package.read_bytes()).hexdigest(),
                                'statistics': ui, 'summary_lines': lines[-5:]}
        if args.require_ui and not (ui.get('draw', 0)>0 and ui.get('metrics', 0)>0 and ui.get('refusals', -1)==0):
            receipt['probe_exit_code'] = receipt['probe_exit_code'] or 2
    receipt['execution_status'] = 'bounded-run-complete' if receipt['probe_exit_code'] == 0 else 'blocked'
    (out / 'probe-receipt.json').write_text(json.dumps(receipt, indent=2) + '\n')
    with zipfile.ZipFile(out / 'probe-evidence.zip', 'w', zipfile.ZIP_DEFLATED) as archive:
        names = ['native.log', 'probe-receipt.json', 'misses.txt', 'frame-timing.txt'] + [item['image'] for item in captures] + presented_images
        if window_route:
            names += ['private-launch.json', 'private-launch.log']
        for name in names:
            if (out / name).is_file():
                archive.write(out / name, name)
    print(json.dumps(receipt, indent=2), flush=True)
    print('\nLog tail:\n' + '\n'.join(text.splitlines()[-35:]), flush=True)
    return receipt['probe_exit_code']


if __name__ == '__main__':
    raise SystemExit(main())
