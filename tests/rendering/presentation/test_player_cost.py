"""Exercise real probe archives and the acceptance gate independently of WSL."""
import hashlib
import io
import json
from pathlib import Path
import sys
import zipfile

from PIL import Image
import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / 'tools'))
import benchmark_player_cost as cost


def test_rendered_outputs_and_complete_work_determine_the_ratio(tmp_path):
    builds = {}
    paths = {'cpu': {}, 'gpu': {}}
    for label, factor in (('before', 10), ('after', 1)):
        root = tmp_path / label
        root.mkdir()
        exe = root / 'ArTonelico.exe'
        exe.write_bytes(label.encode())
        sha = 'b' * 40 if label == 'before' else 'a' * 40
        (root / 'build-receipt.json').write_text(json.dumps(
            {'source_sha': sha, 'files': {exe.name: cost.digest(exe)}}))
        builds[label] = cost.checked_build(root, sha)
        for mode in ('capture', 'cpu', 'gpu'):
            report = dict(route={'inputs': ['2:start:1']}, exit_code=0, evidence_error=None,
                          requested_frames=2, observed_frames=2, speed_limiter='enabled',
                          runner_sha256=cost.digest(exe), gpu_backend={'actual': 'vulkan'}, adapter='Radeon',
                          surface_presentation={}, presentation_settings={}, audio_output={'requested': 'normal'},
                          language='japanese', hd_disabled=True, resource_pack=None, qa_card_seed_sha256=None,
                          presentation_statistics={'ee': 2, 'presents': 2}, presented_frames=[],
                          pipeline_timing={'mode': mode, 'adapter': 'Radeon'},
                          private_launch={'cpu_times_valid': True, 'cpu_seconds': factor, 'wall_seconds': 2})
            log = ('[native-source-ack-route] begin\n[native-source-ack] frame=1 nanoseconds=1\n'
                   '[native-source-ack] frame=2 nanoseconds=2\n[native-source-ack-route] end records=2\n')
            archive = root / (mode + '.zip')
            with zipfile.ZipFile(archive, 'w') as out:
                if mode == 'capture':
                    png = io.BytesIO()
                    Image.new('RGB', (2, 2), (3, 5, 7)).save(png, 'PNG')
                    out.writestr('present_00001.png', png.getvalue())
                    report['presented_frames'] = [dict(source_frame=1, size=[2, 2], source_size=[2, 2],
                                                       viewport=[0, 0, 2, 2], file='present_00001.png')]
                elif mode == 'gpu':
                    log += (f'[at1-gpu-queue] begin samples=1 period_ns=1\n'
                            f'[at1-gpu-queue] submit=1 elapsed_ns={factor * 1000000}\n'
                            '[at1-gpu-queue] end samples=1\n')
                out.writestr('native.log', log)
                out.writestr('public-probe.json', json.dumps(report))
            if mode != 'capture':
                paths[mode][label] = archive
    settings, pixels, _ = cost.output_evidence(tmp_path / 'before/capture.zip', builds['before'], [1])
    assert pixels[1][-1] == hashlib.sha256(bytes([3, 5, 7]) * 4).hexdigest()
    pair = cost.check_pair(paths, builds, settings)
    assert cost.cost_ratios([pair]) == {'process_cpu_seconds': 10, 'gpu_queue_sum_ms': 10}

    archive = paths['gpu']['after']
    with zipfile.ZipFile(archive) as original:
        text = original.read('native.log').replace(b'frame=2 ', b'frame=3 ')
        receipt = original.read('public-probe.json')
    with zipfile.ZipFile(archive, 'w') as altered:
        altered.writestr('native.log', text)
        altered.writestr('public-probe.json', receipt)
    with pytest.raises(ValueError, match='source-frame sequences'):
        cost.check_pair(paths, builds, settings)
