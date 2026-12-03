#!/usr/bin/env python3
"""Run native prefix retention and independent attachment pixel oracles on headless Vulkan."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from vulkan_test_support import G, R, ROOT, painter_sources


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
        raise RuntimeError(f'frame telemetry disagrees with renderer inputs and HAL calls: {differences}')
    # Only the mixed-alpha leaves are authored for direct drawing. Count their
    # coverage work from HAL calls independently of how each leaf was split.
    if actual['coverage_passes'] != expected['direct_draw_calls']:
        raise RuntimeError(f"coverage telemetry reports {actual['coverage_passes']} draws, "
                           f"HAL received {expected['direct_draw_calls']} coverage draws")

    authored = unique_records(trace_records(stdout, 'draw-object-witness', numbers=OBJECT_KEY + ('visible',)), OBJECT_KEY)
    if (len(authored) != expected['source_objects'] or any(row['visible'] not in (0, 1) for row in authored.values()) or
            sum(row['visible'] for row in authored.values()) != expected['visible_objects']):
        raise RuntimeError('authored object records disagree with the complete-frame visibility witness')

    identity_numbers = ('source', 'next', 'serial')
    objects = trace_records(stderr, 'world-object-path',
                            numbers=identity_numbers + POSITION + OBJECT_KEY + ('indirect',), strings=('route',))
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
    if any(row['kind'] not in ('direct', 'indirect') or not row['records'] for row in boundaries):
        raise RuntimeError('boundary must describe a nonempty direct or indirect material bucket')

    candidates = unique_records([row for row in objects if row['indirect']], POSITION)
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
        raise RuntimeError('GPU bucket counts must agree with the independent executed HAL arguments')


def verify_world_pso_diagnostics(stdout, stderr, enabled):
    site = ('frame', 'command', 'primitive', 'setup', 'color')
    witness = trace_records(stdout, 'world-pso-diagnostic-input', numbers=site + ('attempts',))
    lines = [line for line in stderr.splitlines() if line.startswith('[hw-pipeline] site=')]
    if len(witness) != 1:
        raise RuntimeError(f'expected one world PSO diagnostic workload receipt\n{stdout}{stderr}')
    if not enabled:
        if lines:
            raise RuntimeError(f'disabled world PSO diagnostics emitted cold-miss records\n{stderr}')
        return

    expected = witness[0]
    rows = trace_records('\n'.join(lines), 'hw-pipeline', numbers=site, strings=('create_ms', 'result'))
    scoped = [row for row in rows if row['frame'] == expected['frame']]
    if not 2 <= len(scoped) <= len(rows) < expected['attempts']:
        raise RuntimeError(f'world PSO diagnostics did not report both outcomes within a bounded log\n{stdout}{stderr}')
    if (any(row[key] != expected[key] for row in scoped for key in site) or
            any(not 0 <= float(row['create_ms']) < float('inf') for row in scoped) or
            [row['result'] for row in scoped[:2]] != ['failed', 'ok'] or
            any(row['result'] != 'failed' for row in scoped[2:])):
        raise RuntimeError(f'world PSO diagnostic attribution or retry outcomes do not match the caller\n{stdout}{stderr}')

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--optimize', action='store_true', help='compile the production renderer with -O2')
    parser.add_argument('--pc-material-only', action='store_true', help='exclude unrelated fixtures when comparing old production revisions')
    parser.add_argument('--build-only', action='store_true', help='build the fixture binary without running a case')
    parser.add_argument('fixtures', nargs='*')
    args = parser.parse_args()
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    obj.mkdir(parents=True, exist_ok=True)
    sdk = Path(os.environ['AT1_LINUX_VULKAN_ROOT'])
    library = (sdk / 'lib/libat1_vulkan_hal.so').resolve(strict=True)
    engine = R.parent / 'engine'
    sources = [Path(__file__).with_name('native_motion_prefix_wgpu.cpp'), G / 'authored_painter.cpp',
               *(p for p in painter_sources(obj) if p != G / 'hwdraw.cpp'),
               *(engine / f'{name}.cpp' for name in ('wgpu_scene', 'material_pipeline', 'texture_resource_manager',
                                                    'wgpu_effect', 'scene_renderer', 'hse_geometry'))]
    cxx = os.environ.get('CXX', 'clang++')
    flags = ['-std=c++20', '-O2' if args.optimize else '-O0', '-UNDEBUG', '-ffp-contract=off', '-DPS2_GPU', '-ffunction-sections',
             '-fdata-sections', '-pthread', *['-I' + str(p) for p in
             (obj, G, R / 'src', R / 'include', ROOT / 'native', ROOT / 'tests', engine / 'include', sdk / 'include')]]

    if args.pc_material_only:
        flags.append('-DAT1_NATIVE_PC_ONLY')

    def compile_one(source):
        target = obj / f'{source.stem}.o'
        subprocess.run([cxx, *flags, '-c', source, '-o', target], check=True, timeout=240 if args.optimize else 150)
        return target

    with ThreadPoolExecutor(3) as pool:
        objects = list(pool.map(compile_one, sources))
    binary = obj / 'native-motion-prefix'
    wraps = ('at1HalEncoderBeginRenderPass', 'at1HalSubmit', 'at1HalDeviceCreateTexture', 'at1HalEncoderCopyTextureToTexture',
             'at1HalDeviceGetLimits', 'at1HalDeviceHasFeature',
             'at1HalDeviceCreateBuffer', 'at1HalEncoderCopyBufferToBuffer', 'at1HalEncoderCopyTextureToBuffer',
             'at1HalQueueWriteRgba8MipChain',
             'at1HalComputePassDispatchWorkgroups', 'at1HalRenderPassDrawWithState',
             'at1HalRenderPassDrawIndirectWithState', 'at1HalRenderPassDrawIndirectCountWithState',
             'at1HalDeviceCreateRenderPipeline')
    subprocess.run([cxx, *objects, '-Wl,--gc-sections', *['-Wl,--wrap=' + name for name in wraps],
                    '-pthread', library, '-Wl,-rpath,' + str(library.parent), '-o', binary], check=True, timeout=90)
    if args.build_only:
        print(binary, flush=True)
        return
    env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    env.update(XDG_RUNTIME_DIR=str(obj), XDG_CACHE_HOME=str(obj / 'cache'), PS2_GPU_BACKEND='vulkan',
               AT1_TEST_SOFTWARE_ADAPTER='1', PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0')
    def run_fixture(fixture):
        output = []
        args = [binary, fixture] if fixture is not None else [binary]
        selected = env
        if fixture == 'native-surface-capture-2x':
            selected = env | {'PS2_SCALE': '2'}
        if fixture in ('native-draw-frame', 'native-draw-sample'):
            source = '531'
            args.append(source)
            selected = env | {'AT1_RENDER_TAIL_TRACE': f'{source}:{source}', 'AT1_WORLD_DRAW_SPLIT_TRACE': '1'}
        if fixture == 'native-depth-owner-snapshot':
            selected = env | {'AT1_AUTHORED_DEPTH_SNAPSHOT_QA': '1'}
        if fixture == 'native-hip-snapshot-bounds':
            selected = env | {'AT1_NATIVE_SNAPSHOT_COMPARE_QA': '1'}
        submit_modes = ('0', '1') if fixture == 'resident-materials' else ('0',)
        configs = [(mode, {}) for mode in submit_modes]
        if fixture == 'native-qmap-raster-depth':
            configs.append(('0', {'AT1_QMAP_RASTER_DEPTH_QA': '1'}))
        if fixture == 'native-map-interlock':
            configs.append(('0', {'AT1_VULKAN_MAP_PASS_COALESCE_QA': '1'}))
        if fixture == 'native-world-pso-diagnostics':
            configs.extend(('0', setting) for setting in ({'PS2_HW_PIPELINE_LOG': '1'}, {'PS2_HITCH_LOG': '30'}))
        for submit_mode, diagnostic_env in configs:
            run_env = selected | {'PS2_GPU_SUBMIT_THREAD': submit_mode} | diagnostic_env
            run = subprocess.run(args, env=run_env, capture_output=True, text=True, timeout=120)
            if run.returncode or 'Validation Error' in run.stderr or 'on Vulkan' not in run.stdout + run.stderr:
                raise RuntimeError(f'prefix ({fixture or "all"}, submit={submit_mode}) '
                                   f'exit {run.returncode}\n{run.stdout}{run.stderr}')
            if fixture in ('native-draw-frame', 'native-draw-sample'):
                verify_draw_frame(run.stdout, run.stderr)
            if fixture == 'native-world-pso-diagnostics':
                verify_world_pso_diagnostics(run.stdout, run.stderr, bool(diagnostic_env))
            output.extend(line + '\n' for line in run.stdout.splitlines()
                          if not line.startswith('[draw-object-witness] '))
            output.extend(line + '\n' for line in run.stderr.splitlines()
                          if '[motion-authored-depth]' in line)
        return ''.join(output)

    workers = min(2, max(1, int(os.environ.get('AT1_TEST_CASE_JOBS', '1'))))
    with ThreadPoolExecutor(max_workers=workers) as pool:
        for log in pool.map(run_fixture, args.fixtures or [None]):
            print(log, end='', flush=True)


if __name__ == '__main__':
    main()
