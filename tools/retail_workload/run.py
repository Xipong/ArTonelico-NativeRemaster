#!/usr/bin/env python3
"""Compare native Linux retail runners on an identical recorded Vulkan and audio workload."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import bisect
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import signal
import statistics
import subprocess
import sys
import time
import threading

from build import sha256, tree_files, write_json

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from compare_visual_timing import load as load_visual
from native_state_layout import prepare_qa_resume
from probe_portable import native_failure_lines, present_capture_info, presentation_settings, presentation_statistics


from drawable_proof import consume


def checked_build(directory):
    receipt = json.loads((directory / 'build-receipt.json').read_text())
    if sha256(directory / 'ps2run') != receipt['binary_sha256']:
        raise ValueError(f'Executable differs from build receipt in {directory}')
    if receipt.get('cursor_storage') != 'embedded':
        raise ValueError(f'Expected an embedded cursor in {directory}')
    if not receipt.get('font_assets') or tree_files(directory / 'assets/fonts') != receipt['font_assets']:
        raise ValueError(f'Font assets differ from build receipt in {directory}')
    return receipt


def server_cpu(pid):
    if not pid:
        return 0.0
    fields = Path(f'/proc/{pid}/stat').read_text().rsplit(') ', 1)[1].split()
    return (int(fields[11]) + int(fields[12])) / os.sysconf('SC_CLK_TCK')


def measure(command, env, folder, args):
    before = [server_cpu(p) for p in (args.x_server_pid, args.pulse_pid)]
    with (folder / 'native.log').open('wb') as log:
        start = time.monotonic()
        game = subprocess.Popen(command, env=env, cwd=folder, stdout=log, stderr=log, start_new_session=True)
        def timeout(signum, frame):
            os.killpg(game.pid, signal.SIGKILL)
        old_handler = signal.signal(signal.SIGALRM, timeout)
        signal.alarm(args.timeout)
        try:
            _, status, usage = os.wait4(game.pid, 0)
            game.returncode = os.waitstatus_to_exitcode(status)
        finally:
            signal.alarm(0)
            signal.signal(signal.SIGALRM, old_handler)
        lifetime = time.monotonic() - start
    if args.x_server_pid:
        subprocess.run(['xdpyinfo'], env=env, stdout=subprocess.DEVNULL, check=True)
    if args.pulse_pid:
        for _ in range(300):
            reply = subprocess.check_output(['pactl', '-f', 'json', 'list', 'sink-inputs'], env=env)
            if json.loads(reply) == []:
                break
            time.sleep(.02)
        else:
            raise ValueError('The private PulseAudio server still has a client stream')
    if args.x_server_pid:
        time.sleep(2 / 60)
        subprocess.run(['xdpyinfo'], env=env, stdout=subprocess.DEVNULL, check=True)
    cpu = usage.ru_utime + usage.ru_stime
    external = [server_cpu(pid) - initial for pid, initial in zip((args.x_server_pid, args.pulse_pid), before)]
    result = dict(exit_code=game.returncode, wall_seconds=lifetime, retired_wall_seconds=time.monotonic()-start,
                  cpu_seconds=cpu, user_seconds=usage.ru_utime, system_seconds=usage.ru_stime,
                  x_server_seconds=external[0], pulse_server_seconds=external[1],
                  combined_cpu_seconds=cpu + sum(external))
    write_json(folder / 'process.json', result)
    if game.returncode:
        raise RuntimeError(f'{folder}/native.log: game exited {game.returncode}')
    return result


def check_journal(text, stem, begin, footer, row, name):
    lines = [line for line in text.splitlines() if line.startswith(stem)]
    if len(lines) < 3:
        raise ValueError(f'Missing {name} journal')
    first, last = re.fullmatch(begin, lines[0]), re.fullmatch(footer, lines[-1])
    rows = [re.fullmatch(row, line) for line in lines[1:-1]]
    if (not first or not last or len(rows) != int(last[1]) or not all(rows)
            or (first.groups() and first[1] != last[1])):
        raise ValueError(f'Incomplete {name} journal')
    return rows


def decoder_witness(folder, tape):
    pattern = (r'^\[source-audio-clock\] lane=(music|voice) ready=(\d+) empty=(\d+) '
               r'waited=(\d+) held=(\d+) events=(\d+)$')
    lanes = re.findall(pattern, (folder/'native.log').read_text(errors='replace'), re.M)
    counts, changes = {}, {}
    for name, *values in lanes:
        ready, empty, waited, held, events = map(int, values)
        if name in counts or ready + empty != events or waited > ready or held > empty:
            raise ValueError('Invalid native decoder availability totals')
        counts[name] = {'ready':ready, 'empty':empty}
        changes[name] = {'waited':waited, 'held':held}
    if set(counts) != {'music','voice'}:
        raise ValueError('Missing native decoder availability evidence')
    with tape.open() as stream:
        rows = sum(1 for _ in stream)
    if rows != sum(sum(side.values()) for side in counts.values()):
        raise ValueError('Decoder tape length differs from native mixer decision count')
    return {'source_audio':counts, 'decoder_alignment':changes, 'decoder_tape_sha256':sha256(tape)}


def guest_witness(folder, frames, advanced):
    # The PLAYER's ordinary recorder hashes one EE RAM slice per tick, the
    # scratchpad, GPR/FPU, guest cycle clock and frame. It records the complete
    # effective pad state at the boundary the game actually consumes.
    lines = (folder / 'guest.inputs').read_text().splitlines()
    if lines[:2] != ['ps2-inputs 2', 'check-every 15 slices 64'] or lines[-1] != f'e {frames}':
        raise ValueError('Incomplete native pad/state recording')
    checks = [line for line in lines if line.startswith('h ')]
    pads = [line for line in lines if line.startswith(('p1 ', 'p2 '))]
    if not pads or any(line.startswith('pace') for line in lines):
        raise ValueError('Invalid native recording')
    for line in pads:
        if not re.fullmatch(r'p[12] [0-9]+ [0-9A-F]{4}( [0-9]{1,3}){6} [01]( [0-9]{1,3}){2}', line):
            raise ValueError('Invalid native controller observations')
        fields = line.split()
        if int(fields[1]) > frames or any(int(value) > 255 for value in fields[3:]):
            raise ValueError('Native controller observation out of range')
    observed = [re.fullmatch(r'h ([0-9]+) [0-9a-f]{8}', line) for line in checks]
    first = (frames - advanced) // 15 * 15 + 15
    if not all(observed) or [int(row[1]) for row in observed] != list(range(first,frames+1,15)):
        raise ValueError('Missing native guest checkpoints')
    def fingerprint(rows):
        return hashlib.sha256(('\n'.join(rows)+'\n').encode()).hexdigest()
    return {'pad_sha256':fingerprint(pads), 'ee_checkpoint_sha256':fingerprint(checks),
            'ee_checkpoints':len(checks), 'pad_changes':len(pads)}


def queue_cost(times, visuals, from_source=None):
    durations = [int(row[2]) for row in times]
    if [int(row[1]) for row in times] != list(range(1, len(times) + 1)) or visuals[-1]['submit'] > len(times):
        raise ValueError('Missing Vulkan submission interval')
    total = sum(durations)
    if total <= 0:
        raise ValueError('Vulkan timestamps contain no measured work')
    result = {'gpu_ns': total}
    if from_source is not None:
        previous = 0
        for output in visuals:
            if output['source'] >= from_source:
                break
            previous = output['submit']
        else:
            raise ValueError('No displayed source reached the requested GPU interval')
        result['gpu_from_source_ns'] = sum(durations[previous:])
        if not result['gpu_from_source_ns']:
            raise ValueError('Requested GPU interval contains no measured work')
    return result


def wsi_accounting(text, outputs):
    marks = re.findall(r'^\[workload-wsi-retired\] acquired=(\d+) presented=(\d+) returned=(\d+)$', text, re.M)
    if len(marks) != 1:
        raise ValueError('Missing or duplicated final WSI retirement')
    acquired, presented, returned = map(int, marks[0])
    lines = [line for line in text.splitlines() if line.startswith('[workload-wsi-return]')]
    pattern = r'\[workload-wsi-return\] return=(\d+) acquisition=(\d+) phase=(\w+) reason=(\w+)'
    events = [re.fullmatch(pattern, line) for line in lines]
    if len(events) != returned or not all(events):
        raise ValueError('Incomplete returned-acquisition journal')
    identities = [int(event[2]) for event in events]
    allowed = {('discarding', 'shutdown'), ('discarding', 'cancelled'),
               ('configuring', 'configure'), ('replacing', 'replace')}
    if ([int(event[1]) for event in events] != list(range(1, returned + 1))
            or len(set(identities)) != returned
            or any(not 1 <= identity <= acquired for identity in identities)
            or any((event[3], event[4]) not in allowed for event in events)):
        raise ValueError('Invalid returned-acquisition identity or reason')
    if acquired != presented + returned or presented != len(outputs):
        raise ValueError('Vulkan acquisitions are not fully presented or explicitly returned')
    return {'wsi_acquired':acquired, 'wsi_presented':presented, 'wsi_returned':returned,
            'wsi_returns':[dict(acquisition=int(event[2]), phase=event[3], reason=event[4]) for event in events]}


def retired_queue_cost(text, outputs, from_source=None):
    times = check_journal(text, '[at1-gpu-queue]', r'\[at1-gpu-queue\] begin samples=(\d+) period_ns=[\d.eE+-]+',
                          r'\[at1-gpu-queue\] end samples=(\d+)', r'\[at1-gpu-queue\] submit=(\d+) elapsed_ns=(\d+)',
                          'Vulkan retirements')
    marks = re.findall(r'^\[workload-queue-retired\] visual=(\d+) final=(\d+) acquired=(\d+) presented=(\d+) returned=(\d+)$', text, re.M)
    if len(marks) != 1:
        raise ValueError('Missing or duplicated final Vulkan retirement')
    visual, final, acquired, presented, returned = map(int, marks[0])
    if final != len(times) or visual > final or any(int(row[1]) != i for i, row in enumerate(times, 1)):
        raise ValueError('Vulkan timestamps do not cover every retired submission')
    wsi = wsi_accounting(text, outputs)
    if (acquired, presented, returned) != tuple(wsi[name] for name in ('wsi_acquired', 'wsi_presented', 'wsi_returned')):
        raise ValueError('Vulkan queue and WSI retirement receipts differ')
    if outputs[-1]['submit'] > visual:
        raise ValueError('Displayed output exceeds the visual retirement')
    # The final journal covers all queue work, including any shutdown drain.
    costs = queue_cost(times, outputs, from_source)
    return {**costs, **wsi, 'gpu_submissions':final, 'gpu_shutdown_submissions':final - visual}


def inspect(folder, frames, advanced, gpu, from_source=None, render_percent=100):
    log = folder / 'native.log'
    text = log.read_text(errors='replace')
    stats = presentation_statistics(text)
    rows, _ = load_visual(log)
    if (native_failure_lines(text) or f'[ee] stopped after {frames} frames' not in text
            or stats.get('ee') != advanced or stats.get('presents') != len(rows) or not rows
            or not all(row['success'] for row in rows) or stats.get('failed') != 0):
        raise ValueError(f'Incomplete real window or source execution in {log}')
    settings = presentation_settings(text)
    if settings.get('requested_cap') != 60:
        raise ValueError(f'Unexpected presentation cap in {log}')
    output = re.search(r'^\[audio\] default output (.+callback PCM16 stereo 48000 Hz)$', text, re.M)
    adapter = re.search(r'^\[gpu\] Vulkan: (.+)$', text, re.M)
    size = re.search(r'^\[video\] requested SDL client .*actual client (\d+x\d+), drawable (\d+x\d+);', text, re.M)
    raster = re.search(rf'^\[video\] native PC scene: render {render_percent}%, fitted (\d+x\d+), raster target (\d+x\d+)$', text, re.M)
    expected_raster = ('x'.join(str((int(size) * render_percent + 99) // 100) for size in raster[1].split('x'))
                       if raster else None)
    if not raster or raster[2] != expected_raster:
        raise ValueError(f'Native scene did not use the requested fitted raster scale in {log}')
    audio_clock = re.search(r'^\[game-clock-replay\] audio_events=(\d+) delivered_bytes=(\d+) checked=(\d+)$', text, re.M)
    if not (output and adapter and size and audio_clock) or '(dummy)' in output[1]:
        raise ValueError(f'Missing native audio or drawable evidence in {log}')
    ack_lines = [line for line in text.splitlines() if line.startswith('[native-source-ack')]
    if not ack_lines or ack_lines[0] != '[native-source-ack-route] begin':
        raise ValueError('Missing native source acknowledgements')
    footer = re.fullmatch(r'\[native-source-ack-route\] end records=(\d+)', ack_lines[-1])
    acks = [re.fullmatch(r'\[native-source-ack\] frame=(\d+) nanoseconds=\d+', line) for line in ack_lines[1:-1]]
    if not footer or not acks or not all(acks) or len(acks) != int(footer[1]):
        raise ValueError('Incomplete source acknowledgement journal')
    schedule = ''.join(f'{r["source"]} {r["epoch"]} {r["game_ns"]}\n' for r in rows)
    (folder / 'image-clock.tsv').write_text(schedule)
    result = dict(backend=adapter[1], audio_output=output[1], client=size[1], drawable=size[2], raster=raster[2],
                  presentation=settings, source_acks=[int(r[1]) for r in acks], outputs=len(rows),
                  audio_events=int(audio_clock[1]), audio_bytes=int(audio_clock[2]), pcm_checked=bool(int(audio_clock[3])),
                  clock_sha256=sha256(folder / 'image-clock.tsv'))
    if result['pcm_checked']:
        whole_pcm = re.findall(r'^\[game-clock-replay\] pcm_sha256=([a-f0-9]{64})$', text, re.M)
        if len(whole_pcm) != 1:
            raise ValueError('Missing whole-stream PCM checksum')
        result['pcm_sha256'] = whole_pcm[0]
        producer = re.findall(r'^\[game-clock-replay\] spu_pcm_sha256=([a-f0-9]{64})$', text, re.M)
        if len(producer) != 1:
            raise ValueError('Missing guest SPU stream checksum')
        result['spu_pcm_sha256'] = producer[0]
    if gpu:
        result.update(retired_queue_cost(text, rows, from_source))
    else:
        result.update(wsi_accounting(text, rows))
    return result, rows


def run(args, build, label, mode, fixture, reference=None, shader_seed=None):
    folder = args.out / label
    folder.mkdir()
    user, cache = folder / 'user', folder / 'cache'
    user.mkdir()
    if shader_seed is None:
        cache.mkdir()
    else:
        shutil.copytree(shader_seed, cache)
    stop, advanced = args.frames, args.frames
    exe = build / 'ps2run'
    command = [exe, args.game_data, '--window', '--frames', str(stop), '--rtc', str(args.rtc),
               '--user-data', user, '--memcard', user / 'card.ps2', '--record', folder / 'guest.inputs']
    if args.state:
        prepared = prepare_qa_resume(args.state, args.card, user, stop)
        write_json(folder / 'resume.json', prepared)
        advanced = prepared['planned_advance_frames']
        command += ['--load-state', user / 'resume.state']
    else:
        command += ['--widescreen', '--skip-title-opening']
        if args.card:
            shutil.copyfile(args.card, user / 'card.ps2')
    for press in args.press:
        command += ['--press', press]
    env = {k:v for k,v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(PS2_NO_LIMIT='0', PS2_PRESENT_MODE='fifo', PS2_PRESENT_FPS='60', PS2_RENDER_PERCENT=str(args.render_percent),
               PS2_FRAME_LATENCY='0', PS2_FULLSCREEN='0', PS2_AUDIO_BUFFER='1024',
               PS2_WINDOW_WIDTH=str(args.width), PS2_WINDOW_HEIGHT=str(args.height), PS2_AUDIO_BACKGROUND='play',
               PS2_MASTER_VOLUME='100', PS2_PLAYER_LANGUAGE='japanese', PS2_PLAYER_SETTINGS=str(user / 'player-settings.ini'),
               AT1_SOURCE_ACK_ROUTE='1', AT1_VISUAL_TIMING='1', AT1_VK_QUEUE_TIMING='1' if mode=='gpu' else '0',
               XDG_CACHE_HOME=str(cache), MESA_SHADER_CACHE_DIR=str(cache))
    if args.software:
        env['AT1_TEST_SOFTWARE_ADAPTER'] = '1'
    if reference is None:
        env['AT1_TEST_AUDIO_RECORD'] = str(folder / 'audio-clock.tsv')
    else:
        env.update(AT1_TEST_AUDIO_REPLAY=str(args.out / 'seed/audio-clock.tsv'),
                   AT1_TEST_VISUAL_REPLAY=str(args.out / 'seed/image-clock.tsv'))
    ordinals = []
    if mode == 'capture':
        count = reference['outputs']
        sampled = {1, count, max(1,count//3), max(1,count//2), max(1,count-1)}
        sources = [int(line.split()[0]) for line in (args.out / 'seed/image-clock.tsv').read_text().splitlines()]
        for press in args.press:
            first_affected = bisect.bisect_left(sources, int(press.split(':',1)[0]))
            if first_affected < count:
                sampled.add(first_affected+1)
        ordinals = args.outputs or sorted(sampled)
        if any(i < 1 or i > count for i in ordinals):
            raise ValueError(f'Expected display ordinals in 1..{count}')
        pictures = folder / 'pictures'
        pictures.mkdir()
        for index in range(1, count+1):
            (pictures / str(index)).mkdir()
        env.update(AT1_TEST_AUDIO_VALIDATE='1', AT1_TEST_OUTPUT_CAPTURE_DIR=str(pictures),
                   AT1_TEST_EVERY_OUTPUT='1')
    command = list(map(str, command))
    print(f'{label}: {exe}', flush=True)
    write_json(folder / 'invocation.json', {'binary_sha256': sha256(exe), 'command': command,
               'environment': {k:v for k,v in env.items() if k.startswith(('PS2_', 'AT1_', 'SDL_', 'MESA_', 'LP_', 'VK_')) or k=='MALLOC_ARENA_MAX'}})
    private_inputs = [p for p in user.iterdir() if p.is_file()]
    # Release the host between complete runs so other benchmarks and builds
    # can make progress without contending with either side of a measured pair.
    with args.lock.open('a') as owner:
        fcntl.flock(owner, fcntl.LOCK_EX)
        for path in private_inputs:
            with path.open('rb') as input_file:
                os.fdatasync(input_file.fileno())
        clock_names = ['image-clock.tsv', 'audio-clock.tsv', 'audio-clock.tsv.sources.tsv']
        clock_files = [args.out / 'seed' / name for name in clock_names] if reference else []
        for path in [exe, *fixture, *clock_files, *private_inputs]:
            with path.open('rb') as input_file:
                os.posix_fadvise(input_file.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)
        outputs = {}
        if ordinals:
            stopped = threading.Event()
            with ThreadPoolExecutor(max_workers=1) as readers:
                reader = readers.submit(consume, folder, sources, set(ordinals), args.width, args.height, stopped)
                try:
                    cost = measure(command, env, folder, args)
                finally:
                    stopped.set()
                outputs = reader.result()
        else:
            cost = measure(command, env, folder, args)
    results, rows = inspect(folder, stop, advanced, mode == 'gpu', getattr(args, 'gpu_from_source', None), args.render_percent)
    results.update(decoder_witness(folder, args.out/'seed/audio-clock.tsv.sources.tsv'))
    results['guest'] = guest_witness(folder, stop, advanced)
    results['final_card_sha256'] = sha256(user / 'card.ps2')
    if (results['client'], results['drawable']) != (f'{args.width}x{args.height}',)*2:
        raise ValueError('Actual SDL client and drawable differ from requested size')
    if reference:
        for key in ('backend','audio_output','client','drawable','raster','presentation','source_acks','outputs',
                    'audio_events','audio_bytes','clock_sha256','final_card_sha256','guest','source_audio','decoder_tape_sha256'):
            if results[key] != reference[key]:
                raise ValueError(f'{label}: {key} differs from the free-running baseline')
    if ordinals:
        if not results['pcm_checked'] or any(results[k]!=reference[k] for k in ('pcm_sha256','spu_pcm_sha256')):
            raise ValueError('Rendered device PCM differs from the original whole stream')
        results.update(outputs)
    waits = re.findall(r'^\[workload-cost\] limiter_cpu_ns=(\d+)$', (folder/'native.log').read_text(errors='replace'), re.M)
    if len(waits) != 1:
        raise ValueError(f'{label}: missing or duplicated source clock wait measurement')
    limiter = int(waits[0]) / 1e9
    if limiter >= cost['cpu_seconds']:
        raise ValueError(f'{label}: source clock wait exceeds process CPU')
    cost.update(limiter_cpu_seconds=limiter, active_cpu_seconds=cost['cpu_seconds'] - limiter,
                combined_active_cpu_seconds=cost['combined_cpu_seconds'] - limiter)
    results.update(cost)
    write_json(folder / 'result.json', results)
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('before','after','game-data','out'):
        parser.add_argument('--'+name, type=Path, required=True)
    parser.add_argument('--frames', type=int, required=True, help='Absolute final EE tick')
    parser.add_argument('--state', type=Path, help='Optional genuine classic-mode state')
    parser.add_argument('--card', type=Path, help='Original card paired with the state, or an initial card')
    parser.add_argument('--press', action='append', default=[], help='Native input frame:button:duration')
    parser.add_argument('--outputs', type=int, nargs='+', help='Keep PPM files for these ordinals in addition to all-output RGB hashes')
    parser.add_argument('--width', type=int, default=2560)
    parser.add_argument('--height', type=int, default=1440)
    parser.add_argument('--render-percent', type=int, choices=(50, 75, 100, 125, 150, 200), default=100)
    parser.add_argument('--rtc', type=int, default=1660000000)
    parser.add_argument('--pairs', type=int, default=3)
    parser.add_argument('--factor', type=float, default=10)
    parser.add_argument('--gpu-only', action='store_true',
                        help='Compare whole-run Vulkan queue timestamp totals on the replayed workload')
    parser.add_argument('--warm-shader-cache', action='store_true',
                        help='Start every measured run with the driver cache populated by that build’s capture replay')
    parser.add_argument('--gpu-from-source', type=int,
                        help='Also require the GPU reduction from the first display at or after this EE tick')
    parser.add_argument('--timeout', type=int, default=3600, help='Seconds per whole game process')
    parser.add_argument('--x-server-pid', type=int, help='CPU accounting for a private X server')
    parser.add_argument('--pulse-pid', type=int, help='CPU accounting for a private PulseAudio server')
    parser.add_argument('--lock', type=Path, help='Shared host lock for other builds and benchmarks')
    args = parser.parse_args()
    if sys.platform != 'linux':
        parser.error('Whole-process wait4 and input-cache accounting require a Linux native host')
    if (min(args.frames,args.width,args.height,args.pairs,args.timeout) <= 0 or not 0 < args.factor < float('inf')
            or (args.state and not args.card)):
        parser.error('Use positive extents, count, timeout, factor and the matching card for a resume')
    if args.gpu_from_source is not None and not 0 <= args.gpu_from_source <= args.frames:
        parser.error('The first source of the GPU interval must fall within the replay')
    for key in ('before','after','game_data','out','state','card'):
        if value := getattr(args,key):
            setattr(args,key,value.resolve())
    if args.out.is_relative_to(args.game_data) or not (args.game_data / 'disc.at1layout').is_file():
        parser.error('Use an installed native game-data tree and an output directory outside it')
    args.out.mkdir(parents=True, exist_ok=False)
    builds = [checked_build(directory) for directory in (args.before,args.after)]
    for key in ('generated','compiler_version','software_adapter_probe','observer','cursor_assets','font_assets','physical_planes_patch'):
        if builds[0][key] != builds[1][key]:
            raise ValueError(f'Mismatched build input: {key}')
    args.software = builds[0]['software_adapter_probe']
    args.lock = args.lock or args.out.parent / '.retail-workload.lock'
    with args.lock.open('a') as owner:
        fcntl.flock(owner, fcntl.LOCK_EX)
        inputs = tree_files(args.game_data)
    files = [args.game_data / name for name in inputs]
    source = Path(__file__).resolve()
    harness = {source.name:sha256(source), 'drawable_proof.py':sha256(source.with_name('drawable_proof.py'))}
    write_json(args.out / 'inputs.json', {'files': inputs, 'builds': builds, 'harness':harness, 'rtc': args.rtc,
               'presses': args.press, 'stop': args.frames, 'state_sha256': sha256(args.state) if args.state else None,
               'card_sha256': sha256(args.card) if args.card else None})
    reference = run(args, args.before, 'seed', 'seed', files)
    before = run(args, args.before, 'before-capture', 'capture', files, reference)
    after = run(args, args.after, 'after-capture', 'capture', files, reference)
    if before['all_output_sha256'] != after['all_output_sha256'] or before['pixels'] != after['pixels']:
        raise ValueError('Decoded display pixels or native source metadata differ')
    modes = ('gpu',) if args.gpu_only else ('cpu', 'gpu')
    pairs = []
    for index in range(args.pairs):
        pair = {}
        for mode in modes:
            sides = [('before',args.before),('after',args.after)]
            if (index + (mode == 'gpu')) % 2:
                sides.reverse()
            results = {name: run(args, build, f'{name}-{mode}-{index+1}', mode, files, reference,
                                 args.out / f'{name}-capture/cache' if args.warm_shader_cache else None)
                       for name, build in sides}
            metrics = ('active_cpu_seconds','combined_active_cpu_seconds') if mode == 'cpu' else ('gpu_ns',)
            if mode == 'gpu' and args.gpu_from_source is not None:
                metrics += ('gpu_from_source_ns',)
            for key in metrics:
                pair[key] = [results[name][key] for name in ('before','after')]
        pairs.append(pair)
    with args.lock.open('a') as owner:
        fcntl.flock(owner, fcntl.LOCK_EX)
        if tree_files(args.game_data) != inputs:
            raise ValueError('Game-data contents changed during the comparison')
    ratios = {k:statistics.median(p[k][0]/p[k][1] for p in pairs) for k in pairs[0]}
    result = {'pairs':pairs, 'median_paired_factors':ratios, 'required':args.factor,
              'shader_cache':'warm' if args.warm_shader_cache else 'cold', 'gpu_from_source':args.gpu_from_source,
              'checked_drawables':before['checked_drawables'], 'all_output_sha256':before['all_output_sha256'],
              'passed':min(ratios.values()) >= args.factor}
    write_json(args.out/'comparison.json', result)
    print(json.dumps(result, indent=2))
    return 0 if result['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
