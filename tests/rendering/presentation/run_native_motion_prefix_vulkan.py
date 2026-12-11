#!/usr/bin/env python3
"""Run native prefix retention and independent attachment pixel oracles on headless Vulkan."""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import os
from pathlib import Path
import re
from statistics import median
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from native_renderer_build import build_painter


FRAME_KEY = ('route', 'source', 'next', 'serial')
BUCKET_KEY = ('flush', 'block', 'bucket')
OBJECT_KEY = ('lifetime', 'instance')
POSITION = ('stream', 'ordinal')
FRAME_NUMBERS = ('source', 'next', 'sample_offset', 'sample_span', 'submissions', 'source_objects',
                 'visible_objects', 'direct_draw_calls', 'indirect_api_calls', 'indirect_backend_calls',
                 'indirect_draws')


def trace_records(output, kind, *, numbers, strings=()):
    prefix = f'[{kind}]'
    result = []
    for line in output.splitlines():
        if line != prefix and not line.startswith(prefix + ' '):
            continue
        row = {}
        for word in line.split()[1:]:
            name, separator, value = word.partition('=')
            if not name or not separator or not value or name in row:
                raise RuntimeError(f'{prefix} malformed or duplicate field: {word!r}')
            row[name] = value
        missing = (set(numbers) | set(strings)) - row.keys()
        if missing:
            raise RuntimeError(f'{prefix} missing fields: {sorted(missing)}')
        for field in numbers:
            value = row[field]
            if not value.isascii() or not value.isdecimal():
                raise RuntimeError(f'{prefix} {field} must be a nonnegative integer: {value!r}')
            row[field] = int(value)
        result.append({field: row[field] for field in numbers + strings})
    return result


def unique_records(rows, fields):
    result = {}
    for row in rows:
        key = tuple(row[field] for field in fields)
        if key in result:
            raise RuntimeError(f'duplicate draw trace identity {fields}={key}')
        result[key] = row
    return result


def verify_draw_frame(stdout, stderr):
    frames = trace_records(stderr, 'draw-frame', numbers=FRAME_NUMBERS +
                           ('serial', 'indirect_candidates', 'material_buckets', 'coverage_passes'), strings=('route',))
    witnesses = trace_records(stdout, 'draw-frame-witness', numbers=FRAME_NUMBERS + ('indirect_visible',),
                              strings=('route',))
    if len(frames) != 1 or len(witnesses) != 1:
        raise RuntimeError(f'expected one full draw frame and its independent witness, got {len(frames)} and {len(witnesses)}')
    actual, expected = frames[0], witnesses[0]
    indirect_visible = expected.pop('indirect_visible')
    differences = {name: (value, actual[name]) for name, value in expected.items() if actual[name] != value}
    if differences:
        raise RuntimeError(f'frame telemetry disagrees with renderer inputs and Vulkan calls: {differences}')
    # Only the mixed-alpha leaves are authored for direct drawing. Count their
    # coverage work from Vulkan calls independently of how each leaf was split.
    if actual['coverage_passes'] != expected['direct_draw_calls']:
        raise RuntimeError(f"coverage telemetry reports {actual['coverage_passes']} draws, "
                           f"Vulkan received {expected['direct_draw_calls']} coverage draws")

    authored = unique_records(trace_records(stdout, 'draw-object-witness', numbers=OBJECT_KEY + ('visible',)), OBJECT_KEY)
    if (len(authored) != expected['source_objects'] or any(row['visible'] not in (0, 1) for row in authored.values()) or
            sum(row['visible'] for row in authored.values()) != expected['visible_objects']):
        raise RuntimeError('authored object records disagree with the complete-frame visibility witness')

    identity_numbers = ('source', 'next', 'serial')
    objects = trace_records(stderr, 'world-object-path',
                            numbers=identity_numbers + POSITION + OBJECT_KEY + ('indirect', 'gpu_cull'), strings=('route',))
    boundaries = trace_records(stderr, 'world-bucket-boundary',
                               numbers=identity_numbers + POSITION + BUCKET_KEY + ('records',), strings=('route', 'kind'))
    gpu_buckets = trace_records(stderr, 'draw-indirect-bucket',
                                numbers=identity_numbers + BUCKET_KEY + ('visible', 'draws', 'first_candidate'),
                                strings=('route', 'visible_candidates'))
    if len(boundaries) != actual['material_buckets'] or any(
        any(row[field] != actual[field] for field in FRAME_KEY) for row in objects + boundaries + gpu_buckets
    ):
        raise RuntimeError('object and bucket records must match their complete frame')
    if unique_records(objects, OBJECT_KEY).keys() != authored.keys() or any(
        row['indirect'] not in (0, 1) for row in objects
    ):
        raise RuntimeError('object trace must cover the authored identities with a valid draw route')
    if any(row['kind'] not in ('direct', 'instanced', 'indirect') or not row['records'] for row in boundaries):
        raise RuntimeError('boundary must describe a nonempty World material bucket')

    candidates = unique_records([row for row in objects if row['indirect']], POSITION)
    for boundary in boundaries:
        if boundary['kind'] == 'instanced':
            for ordinal in range(boundary['ordinal'], boundary['ordinal'] + boundary['records']):
                candidate = candidates.pop((boundary['stream'], ordinal), None)
                if candidate is None or candidate['gpu_cull']:
                    raise RuntimeError('fixed instance range contains an unknown or cullable candidate')
    indirect = unique_records([row for row in boundaries if row['kind'] == 'indirect'], BUCKET_KEY)
    gpu = unique_records(gpu_buckets, BUCKET_KEY)
    if indirect.keys() != gpu.keys():
        raise RuntimeError('each submitted indirect bucket must have one GPU result')
    if not len(candidates) == sum(row['records'] for row in indirect.values()) == actual['indirect_candidates']:
        raise RuntimeError('indirect buckets must account for the full input roster')

    covered_positions = set()
    culled = 0
    for key, bucket in gpu.items():
        boundary = indirect[key]
        first = bucket['first_candidate']
        wanted = []
        for offset in range(boundary['records']):
            position = (boundary['stream'], boundary['ordinal'] + offset)
            if position not in candidates or position in covered_positions:
                raise RuntimeError(f'indirect bucket {key} must cover its own candidate positions once')
            covered_positions.add(position)
            candidate = candidates[position]
            identity = tuple(candidate[field] for field in OBJECT_KEY)
            if authored[identity]['visible']:
                wanted.append(first + offset)
            else:
                culled += 1
        reported = bucket['visible_candidates']
        tokens = [] if reported == '-' else reported.split(',')
        if any(not token.isascii() or not token.isdecimal() for token in tokens):
            raise RuntimeError(f'indirect bucket {key} has a malformed visibility roster: {reported!r}')
        roster = [int(token) for token in tokens]
        if roster != wanted or bucket['visible'] != len(wanted) or bucket['draws'] > bucket['visible']:
            raise RuntimeError(f'indirect bucket {key} did not retain the expected visible object order: '
                               f'expected {wanted}, got {roster}')
    if not culled or not indirect_visible:
        raise RuntimeError('fixture must submit both surviving and culled GPU candidates')

    if (sum(bucket['draws'] for bucket in gpu_buckets) != expected['indirect_draws'] or
            sum(bucket['visible'] for bucket in gpu_buckets) != indirect_visible):
        raise RuntimeError('GPU bucket counts must agree with the independent executed Vulkan arguments')


def map_feedback_queue_summary(output, journal):
    timestamps = {}
    for submit, elapsed in re.findall(r'^\[at1-gpu-queue\] submit=(\d+) elapsed_ns=(\d+)$', journal, re.M):
        if submit in timestamps:
            raise RuntimeError(f'duplicate GPU timestamp for submission {submit}')
        timestamps[submit] = int(elapsed)
    devices = [line for line in output.splitlines() if line.startswith('MAP_FEEDBACK_DEVICE ')]
    if len(devices) != 1:
        raise RuntimeError('map feedback benchmark needs one device capability receipt')
    device = dict(word.split('=', 1) for word in devices[0].split()[1:])
    timing = 'physical-gpu' if int(device['device_type']) in (1, 2) else 'software-or-unknown'
    samples = {}
    seen = set()
    for line in output.splitlines():
        if not line.startswith('MAP_FEEDBACK '):
            continue
        row = dict(word.split('=', 1) for word in line.split()[1:])
        submit, incoming = row['submit'], int(row['initial_z'])
        mode, route = row['mode'], row['route']
        storage, local, gathers = (int(row[key]) for key in ('storage_draws', 'local_passes', 'gathers'))
        witnessed = ('pixel-interlock' if storage else 'ordered-local-read' if local else
                     'gather-fold' if gathers else 'snapshot')
        if (incoming not in (0, 450, 451) or submit in seen or submit not in timestamps or
                route != witnessed or mode not in ('reference', 'tiled', 'ordered') or
                (mode == 'ordered') != bool(storage or local) or
                (mode == 'tiled') != bool(gathers) or
                (storage and device['interlock'] != '1') or (local and device['local_read'] != '1')):
            raise RuntimeError(f'invalid route witness or missing GPU timestamp: {line}')
        seen.add(submit)
        samples.setdefault((mode, route, incoming), []).append(timestamps[submit])
    modes = {key[0] for key in samples}
    for mode in ('reference', 'tiled', 'ordered'):
        if mode not in modes and (mode == 'reference' or f'SKIP {mode} map benchmark:' not in output):
            raise RuntimeError(f'map benchmark omitted {mode} without a capability skip')
    for mode in modes:
        if len([key for key in samples if key[0] == mode]) != 3:
            raise RuntimeError(f'map benchmark needs all visibility cohorts and one stable route for {mode}')
    for (mode, route, incoming), times in samples.items():
        if len(times) != 6:
            raise RuntimeError(f'expected one initial and five warm samples for {mode}/{route} at Z={incoming}, got {len(times)}')
    return ''.join(
        f'MAP_FEEDBACK_QUEUE mode={mode} route={route} timing={timing} initial_z={incoming} '
        f'first_ns={times[0]} warm_p50_ns={median(times[1:])} '
        f'warm_min_ns={min(times[1:])} warm_max_ns={max(times[1:])}\n'
        for (mode, route, incoming), times in sorted(samples.items())
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--optimize', action='store_true', help='compile the production renderer with -O2')
    parser.add_argument('--build-jobs', type=int, choices=range(1, 4), default=3,
                        help='parallel compiler processes (use 1 on memory-constrained hosts)')
    parser.add_argument('--pc-material-only', action='store_true', help='build only the material fixtures')
    parser.add_argument('--all', action='store_true', help='run the compiled pixel registry and standalone no-game cases')
    parser.add_argument('--hardware', action='store_true', help='use the production Vulkan adapter selection')
    parser.add_argument('--build-only', action='store_true', help='build the fixture binary without running a case')
    parser.add_argument('fixtures', nargs='*')
    args = parser.parse_args()
    if args.all and (args.fixtures or args.build_only):
        parser.error('--all runs the full selection and cannot be combined with individual fixtures or --build-only')
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    obj.mkdir(parents=True, exist_ok=True)
    sdk = Path(os.environ['AT1_LINUX_VULKAN_ROOT'])
    library = (sdk / 'lib/libat1_vulkan.so').resolve(strict=True)
    flags = ['-O2' if args.optimize else '-O0', '-UNDEBUG']
    if args.pc_material_only:
        flags.append('-DAT1_NATIVE_PC_ONLY')
    wraps = ('at1VkDeviceRelease', 'at1VkDeviceCreateTexture', 'at1VkEncoderBeginRenderPass', 'at1VkEncoderBeginColorInputPass', 'at1VkEncoderBeginColorInputsPass',
             'at1VkSubmit', 'at1VkEncoderCopyTextureToTexture', 'at1VkEncoderCopyTexturePair', 'at1VkEncoderCopyTextureTriple',
             'at1VkDeviceGetLimits', 'at1VkDeviceHasFeature',
             'at1VkEncoderDispatch', 'at1VkRenderPassDraw', 'at1VkRenderPassDrawWithState',
             'at1VkEncoderClearRenderRectangles', 'at1VkEncoderCopyBufferToBuffer',
             'at1VkRenderPassDrawIndirectWithState', 'at1VkRenderPassDrawIndirectCountWithState',
             'at1VkDeviceCreateRenderPipeline','at1VkCreateRasterMaterial',
             'at1VkDeviceCreateTexture', 'at1VkUploadTexture', 'at1VkUploadRgba8MipChain',
             'at1VkDeviceCreateBuffer', 'at1VkBufferFlush', 'at1VkUploadBuffer', 'at1VkDeviceCreateDescriptorSet')
    if not args.pc_material_only:
        wraps += ('at1VkSubmitWithAdmission', 'at1VkEncoderFinish')
    binary = build_painter(obj / 'native-motion-prefix', Path(__file__).with_name('native_motion_prefix_vulkan.cpp'),
                           library, sdk / 'include', flags=flags, wraps=wraps,
                           jobs=args.build_jobs, compile_timeout=240 if args.optimize else 150, link_timeout=90)
    if args.build_only:
        print(binary, flush=True)
        return
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj / 'cache'))
    if not args.hardware:
        env['AT1_TEST_SOFTWARE_ADAPTER'] = '1'
    if os.environ.get('AT1_VK_VALIDATION') == '1':
        env['AT1_VK_VALIDATION'] = '1'
    if 'AT1_VK_PIXEL_INTERLOCK' in os.environ:
        env['AT1_VK_PIXEL_INTERLOCK'] = os.environ['AT1_VK_PIXEL_INTERLOCK']
    def execute(command, environment):
        return subprocess.run(command, env=environment, capture_output=True, text=True, timeout=120)

    if args.all:
        registry = execute([binary, '--list-pixels'], env)
        names = registry.stdout.splitlines()
        if registry.returncode or not names or len(set(names)) != len(names) or not all(names):
            raise RuntimeError(f'invalid compiled pixel registry: {registry.stdout}{registry.stderr}')
        # These cases select capabilities before initialization or need a
        # separate entry point. The draw witnesses take a fixed source id.
        args.fixtures = names + [
            'native-program-closure', 'native-program-immutable-color', 'native-program-init-failure',
            'native-pc-limited-storage', 'native-pc-no-dynamic-storage', 'native-pc-no-indirect',
            'native-pc-indirect-minimum', 'native-unlit-triangles', 'native-interlock-capabilities',
        ]
        if not args.pc_material_only:
            args.fixtures.extend(['native-draw-frame', 'native-draw-physical', 'native-draw-sample',
                                  'native-cold-states', 'authored-batch', 'authored-capacity'])

    def validation_error(output):
        return 'Validation Error' in output or '[at1-vulkan-validation] ERROR:' in output

    def run_fixture(fixture):
        output = []
        args = [binary, fixture] if fixture is not None else [binary]
        selected = env
        if fixture == 'native-map-feedback-bench':
            selected = env | {'AT1_VK_QUEUE_TIMING': '1'}
        if fixture == 'native-surface-capture-2x':
            selected = env | {'PS2_SCALE': '2'}
        trace_draw = fixture in ('native-draw-frame', 'native-draw-physical', 'native-draw-sample')
        if trace_draw:
            source = '531'
            args.append(source)
            selected = env | {'AT1_RENDER_TAIL_TRACE': f'{source}:{source}', 'AT1_WORLD_DRAW_SPLIT_TRACE': '1'}
        run = execute(args, selected)
        log = run.stdout + run.stderr
        if (run.returncode or validation_error(log)
                or '[gpu] graphics API: Vulkan' not in log):
            raise RuntimeError(f'prefix ({fixture or "all"}) '
                               f'exit {run.returncode}\n{run.stdout}{run.stderr}')
        if fixture == 'native-map-interlock':
            fallback = run
            if 'QHD sparse World feedback:' not in run.stdout:
                # Field interlock omits the portable gather/fold pipelines even
                # when World uses local reads. Exercise that fallback separately.
                fallback = execute(args, selected | {'AT1_VK_PIXEL_INTERLOCK': '0'})
                output.append(fallback.stdout)
            if (fallback.returncode or validation_error(fallback.stdout + fallback.stderr)
                    or 'QHD sparse World feedback:' not in fallback.stdout):
                raise RuntimeError(f'portable map feedback was not verified\n{fallback.stdout}{fallback.stderr}')
        if trace_draw:
            verify_draw_frame(run.stdout, run.stderr)
        if fixture == 'native-unlit-triangles':
            reference = execute([binary, 'native-unlit-triangles-reference'], selected)
            def planes(result):
                return [line for line in result.stdout.splitlines() if line.startswith('UNLIT_TRIANGLE ')]
            observed = planes(run)
            if (reference.returncode or validation_error(reference.stderr) or
                    len(observed) not in (12, 24) or observed != planes(reference)):
                raise RuntimeError(f'rigid and general Model shaders differ\n{log}\n{reference.stdout}{reference.stderr}')
        if fixture == 'native-map-feedback-bench':
            output.append(map_feedback_queue_summary(run.stdout, run.stderr))
            output.extend(line + '\n' for line in run.stderr.splitlines()
                          if line.startswith(('[gpu] Vulkan:', '[at1-gpu-queue]')))
        if fixture and fixture.startswith('retained-feedback-qhd'):
            output.extend(line + '\n' for line in run.stderr.splitlines() if line.startswith('[gpu] Vulkan:'))
        output.extend(line + '\n' for line in run.stdout.splitlines()
                      if not line.startswith('[draw-object-witness] '))
        output.extend(line + '\n' for line in run.stderr.splitlines()
                      if '[motion-authored-depth]' in line)
        return ''.join(output)

    workers = min(2, max(1, int(os.environ.get('AT1_TEST_CASE_JOBS', '1'))))
    failures = []
    with ThreadPoolExecutor(max_workers=workers) as pool:
        cases = {pool.submit(run_fixture, fixture): fixture for fixture in args.fixtures or [None]}
        for future in as_completed(cases):
            fixture = cases[future]
            try:
                result = future.result()
                print(result, end='', flush=True)
                if args.all:
                    print(f'PASS Vulkan fixture {fixture}', flush=True)
            except (RuntimeError, subprocess.SubprocessError) as error:
                failure = f'{fixture or "all"}: {error}'
                print(f'FAIL {failure}', file=sys.stderr, flush=True)
                failures.append(failure)
    if failures:
        raise RuntimeError(f'{len(failures)} Vulkan fixtures failed (see diagnostics above)')
    if args.all:
        print(f'Completed {len(cases)} Vulkan fixtures')


if __name__ == '__main__':
    main()
