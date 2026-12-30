"""A/B acceptance must reject changes in the job or its observations before reporting a speedup."""
import json
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import compare_native_recording_bench as bench


def transcript():
    lines = ['BENCH_COUNTS instances=1100 buckets=9 passes=1 dispatches=9 draws=10 descriptor_sets=1 '
             'descriptor_entries=2 sealed_pages=1 sealed_bytes=88560 buffer_refs=9 set_refs=9 visibility_dependencies=1']
    for index, value in enumerate([1, 2, 3, 4, 5, 3, 4, 5]):
        lines.append(f'BENCH_PLANES index={index} rgba={value:016x} d32={value + 1:016x}')
    for index in range(3):
        lines.append(f'BENCH_RECORD index={index} quarter={index+1} record_us=10 finish_submit_us=4 '
                     'record_cpu_us=8 finish_submit_cpu_us=2 completed_us=20')
    lines.append('BENCH_ACCEPT samples=3 warmup=1 original_oracles=2 sampled_oracles=6 '
                 'dimensions=64x48 texture_run=0 homogeneous=0 visibility_batches=0')
    return '\n'.join(lines)


DEVICE = '[gpu] Vulkan: test adapter (software device)\n[gpu] graphics API: Vulkan\n'


@pytest.mark.parametrize('before,after', [
    ('warmup=1', 'warmup=2'), ('texture_run=0', 'texture_run=1'), ('instances=1100', 'instances=110'),
    ('index=2 quarter=3', 'index=1 quarter=3'), ('quarter=3', 'quarter=2'), ('draws=10', 'draws=0'),
    ('completed_us=20', 'completed_us=13'), ('index=6 rgba=0000000000000004', 'index=6 rgba=0000000000000003'),
    ('BENCH_COUNTS', 'PARTIAL'), ('BENCH_ACCEPT', '[at1-vulkan-validation] ERROR:\nBENCH_ACCEPT'),
])
def test_bad_workload_is_rejected(before, after):
    args = SimpleNamespace(samples=3, warmup=1, instances=1100, texture_run=0, homogeneous=False, visibility_batches=0)
    with pytest.raises(ValueError):
        bench.parse_run(transcript().replace(before, after), DEVICE, args)


def test_visibility_retains_phase_and_batch_identity():
    args = SimpleNamespace(samples=3, warmup=1, instances=1100, texture_run=0, homogeneous=False, visibility_batches=4)
    output = transcript().replace('visibility_batches=0', 'visibility_batches=4')
    for index in range(3):
        output += f'\nBENCH_VISIBILITY index={index} batches=4 completed_us={index+1}'
    rows, _, _ = bench.parse_run(output, DEVICE, args)
    assert rows[-1] == dict(index=2, quarter=3, visibility_us=3)
    with pytest.raises(ValueError):
        bench.parse_run(output.replace('index=1 batches=4', 'index=2 batches=4'), DEVICE, args)


@pytest.mark.parametrize('mode', ['success', 'slower', 'pixel', 'adapter'])
def test_alternating_pairs_with_output_contract(monkeypatch, tmp_path, mode):
    calls = []
    def run(command, **kwargs):
        candidate = command[0] == str(tmp_path / 'new')
        calls.append(candidate)
        text, device = transcript(), DEVICE
        if candidate:
            text = text.replace('record_cpu_us=8', 'record_cpu_us=9' if mode == 'slower' else 'record_cpu_us=7')
            if mode == 'pixel':
                text = text.replace('d32=0000000000000002', 'd32=0000000000000000')
            if mode == 'adapter':
                device = DEVICE.replace('test adapter', 'different adapter')
        return subprocess.CompletedProcess(command, 0, text, device)
    monkeypatch.setattr(bench.subprocess, 'run', run)
    for name in ('old', 'new'):
        (tmp_path / name).touch()
    out = tmp_path / 'comparison'
    monkeypatch.setattr(sys, 'argv', [__file__, '--baseline', str(tmp_path / 'old'), '--candidate',
        str(tmp_path / 'new'), '--output', str(out), '--samples', '3', '--warmup', '1',
        '--pairs', '2', '--max-cpu-p95-ratio', '1'])
    if mode in ('pixel', 'adapter'):
        with pytest.raises(RuntimeError, match='outputs differ'):
            bench.main()
        assert not (out / 'summary.json').exists()
        return
    if mode == 'slower':
        with pytest.raises(SystemExit, match='exceeds'):
            bench.main()
    else:
        bench.main()
    assert calls == [False, True, True, False]
    summary = json.loads((out / 'summary.json').read_text())
    assert summary['exceeded_cpu_limit'] == (mode == 'slower')
    paired = summary['paired_candidate_over_baseline']['total_cpu']['p95_ms']
    assert paired['median'] == pytest.approx(1.1 if mode == 'slower' else .9)
    assert paired['candidate_faster'] == (0 if mode == 'slower' else 2)
    assert summary['statistics']['candidate']['completed']['n'] == 6


@pytest.mark.parametrize('jobs', [2, 4])
def test_prepared_builder_keeps_objects_dependencies_and_wrappers(monkeypatch, tmp_path, jobs):
    import build_native_recording_bench as builder

    root = tmp_path / 'source'
    source = root / 'tests/rendering/materials/native_prepared_vertex_residency.cpp'
    source.parent.mkdir(parents=True)
    source.write_text('oracle source')
    support = root / 'support.cpp'
    support.write_text('support source')
    header = root / 'header.hpp'
    header.write_text('header')
    boundary = root / 'boundaries.cpp'
    boundary.write_text('controlled boundary')
    library = tmp_path / 'libfixture.so'
    library.write_bytes(b'fixture library')
    monkeypatch.setattr(builder, 'painter_boundary', lambda *args: boundary)
    monkeypatch.setattr(builder, 'painter_support_sources', lambda *args: [boundary, support])
    timings = []

    def compile_units(sources, compiler, flags, directory, **kwargs):
        assert sources == [source, boundary, support]
        assert compiler == ['clang++-22']
        assert kwargs['jobs'] == jobs and kwargs['dependencies'] is True
        assert '-O2' in flags and '-UNDEBUG' in flags
        result = []
        for index, src in enumerate(sources):
            obj = directory / f'{index}.o'
            obj.write_bytes(src.read_bytes())
            obj.with_suffix('.d').write_text(f'{obj}: {src} {header}\n')
            result.append(obj)
        return result

    monkeypatch.setattr(builder, 'compile_objects', compile_units)
    monkeypatch.setattr(builder.subprocess, 'check_output',
                        lambda command, **kwargs: ' U __real_at1VkZ\n U __real_at1VkA\n U __real_at1VkZ\n')
    commands = []

    def link(command, **kwargs):
        assert kwargs['check'] is True
        commands.append(command)
        Path(command[-1]).write_bytes(b'linked fixture')

    monkeypatch.setattr(builder.subprocess, 'run', link)
    binary, flags, observers, rows = builder.build_benchmark(
        root, root, tmp_path / 'objects', tmp_path / 'output', ['clang++-22'],
        root / 'headers', library, jobs, 'prepared-vertices',
        timing=lambda phase, elapsed: timings.append((phase, elapsed)))
    assert binary.read_bytes() == b'linked fixture'
    assert observers == ['at1VkA', 'at1VkZ']
    assert [row['source'] for row in rows] == [str(source), str(boundary), str(support)]
    for row in rows:
        assert row['source_sha256'] == builder.sha(Path(row['source']))
        assert row['object_sha256'] == builder.sha(Path(row['object']))
        assert row['dependencies'][str(header)] == builder.sha(header)
        assert row['dependencies'][row['source']] == row['source_sha256']
    assert '-Wl,--wrap=at1VkA' in commands[0] and '-Wl,--wrap=at1VkZ' in commands[0]
    assert [phase for phase, _ in timings] == [
        'stage-and-inventory', 'compile-total', 'resolve-observers', 'link', 'dependency-receipt']


def test_prepared_builder_compile_failure_never_links(monkeypatch, tmp_path):
    import build_native_recording_bench as builder

    monkeypatch.setattr(builder, 'painter_boundary', lambda *args: tmp_path / 'boundary.cpp')
    monkeypatch.setattr(builder, 'painter_support_sources', lambda *args: [])

    def fail(*args, **kwargs):
        raise subprocess.CalledProcessError(1, ['clang++-22'])

    monkeypatch.setattr(builder, 'compile_objects', fail)
    monkeypatch.setattr(builder.subprocess, 'check_output',
                        lambda *args, **kwargs: pytest.fail('must not inspect incomplete objects'))
    monkeypatch.setattr(builder.subprocess, 'run',
                        lambda *args, **kwargs: pytest.fail('must not link incomplete objects'))
    with pytest.raises(subprocess.CalledProcessError):
        builder.build_benchmark(tmp_path, tmp_path, tmp_path / 'objects', tmp_path / 'output',
                                ['clang++-22'], tmp_path, tmp_path / 'library.so', 4, 'prepared-vertices')
