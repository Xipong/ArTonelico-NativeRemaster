"""Rebuild only the reviewed bank probes in the already verified Windows plan."""

import argparse
from difflib import SequenceMatcher
import json
from pathlib import Path
from runpy import run_path
import shutil
import subprocess


def stage_hal(configure, checkout, out, label, header_before, archive, expected_sha, binding, game_inputs, earlier_receipt):
    header_rel = Path('hal/include/at1/hal.h')
    if any(name.endswith('/hal.h') for name in game_inputs['runtime_headers']):
        raise ValueError('The public HAL header belongs to the prebuilt game header closure')
    stage_native = Path(next(arg.split('=', 1)[1] for arg in configure if arg.startswith('-DAT1_NATIVE_SOURCE_DIR=')))
    staged_header = stage_native / header_rel
    new_header = checkout / 'native' / header_rel
    if binding(staged_header) not in (binding(header_before), binding(new_header), earlier_receipt.get('hal_header')):
        raise ValueError('Unexpected public HAL header in the staged runtime')
    before = header_before.read_text(encoding='utf-8').splitlines()
    after = new_header.read_text(encoding='utf-8').splitlines()
    difference = SequenceMatcher(a=before, b=after, autojunk=False)
    if any(edit not in ('equal', 'insert') for edit, *_ in difference.get_opcodes()):
        raise ValueError('The public HAL change is not additive')
    if binding(archive)['sha256'] != expected_sha.lower():
        raise ValueError('Windows HAL bytes differ from the reviewed build')
    local_archive = out / f'{label}-hal.a'
    shutil.copyfile(archive, local_archive)
    if binding(local_archive) != binding(archive):
        raise ValueError('The local HAL copy differs from the reviewed build')
    if binding(staged_header) != binding(new_header):
        shutil.copyfile(new_header, staged_header)
    configure = [f'-DAT1_HAL_LIBRARY={local_archive.as_posix()}' if arg.startswith('-DAT1_HAL_LIBRARY=')
                 else arg for arg in configure]
    return configure, staged_header


def relink(run, checkout, revision, files, marker, from_bank, label, staged_receipt, hal):
    out = run / 'out'
    old = out / 'continued-player'
    work = run / 'resumed-runtime'
    plan = json.loads((out / 'build-receipt.json').read_text(encoding='utf-8'))
    previous = json.loads((old / 'build-receipt.json').read_text(encoding='utf-8'))
    base = out / 'bank-probe-player' if from_bank else old
    base_receipt = json.loads((base / 'build-receipt.json').read_text(encoding='utf-8'))
    configure = previous['configure']
    staged = Path(configure[configure.index('-S') + 1])
    runtime = checkout / 'upstream/runtime'
    builder = run_path(str(checkout / 'tools/build_windows.py'))
    digest, binding = builder['digest'], builder['file_binding']
    source_files = plan['runtime_source']['source_files'] | base_receipt.get('changed_runtime_files', {})
    earlier_receipt = json.loads(staged_receipt.read_text(encoding='utf-8')) if staged_receipt else {}
    earlier_files = earlier_receipt.get('changed_runtime_files', {})
    changed = frozenset(files)
    host_test_paths = {'host/window.cpp', 'runtime/src/system.cpp', 'runtime/src/iop/sio2.cpp'}
    if not changed <= source_files.keys() or any(not name.startswith('runtime/src/render/') and name not in host_test_paths for name in changed):
        raise ValueError('The candidate can only modify reviewed implementation files')
    if changed.intersection(plan['game_inputs']['runtime_headers']):
        raise ValueError('The bank probe modified an input to the prebuilt game archive')
    patch_binding = {}
    replace = []
    for name, old_sha in source_files.items():
        current_sha = digest(runtime / name)
        staged_sha = digest(staged / name)
        if name in changed:
            if old_sha == current_sha or staged_sha not in (old_sha, current_sha, earlier_files.get(name)):
                raise ValueError(f'Unexpected reviewed probe source state: {name}')
            patch_binding[name] = current_sha
        elif current_sha != old_sha or staged_sha not in (old_sha, earlier_files.get(name)):
            raise ValueError(f'Unexpected change outside the bank probe: {name}')
        if staged_sha != current_sha:
            replace.append(name)
    inputs = previous['game_import']['archive_windows']
    if binding(Path(inputs)) != previous['game_archive']:
        raise ValueError('Previously verified game archive has changed')
    for name in replace:
        shutil.copyfile(runtime / name, staged / name)
    hal_header = None
    if hal:
        configure, hal_header = stage_hal(configure, checkout, out, label, *hal, binding, plan['game_inputs'], earlier_receipt)
    with (out / f'{label}-build.log').open('wb') as log:
        if from_bank or hal:
            subprocess.run(configure, cwd=work, stdout=log, stderr=subprocess.STDOUT, check=True)
        game_import = builder['verify_game_import'](work, inputs)
        subprocess.run([configure[0], '--build', '.', '--parallel', '6', '--target', 'ps2run'],
                       cwd=work, stdout=log, stderr=subprocess.STDOUT, check=True)
    for name, old_sha in source_files.items():
        if digest(staged / name) != patch_binding.get(name, old_sha):
            raise ValueError(f'Compiled source changed: {name}')
    if builder['verify_game_import'](work, inputs) != game_import or binding(Path(inputs)) != previous['game_archive']:
        raise ValueError('Link contract changed')
    destination = out / f'{label}-player'
    shutil.copytree(base, destination, ignore=shutil.ignore_patterns('ArTonelico.exe', 'build-receipt.json'))
    shutil.copy2(work / 'ps2run.exe', destination / 'ArTonelico.exe')
    hal_archive = Path(next(arg.split('=', 1)[1] for arg in configure if arg.startswith('-DAT1_HAL_LIBRARY=')))
    receipt = {'method': 'Incremental C: link with changed implementation files verified separately',
               'base_receipt': binding(base / 'build-receipt.json'),
               'base_runtime_revision': base_receipt.get('reviewed_runtime_revision', previous['runtime_revision']),
               'reviewed_runtime_revision': revision,
               'changed_runtime_files': patch_binding, 'game_import': game_import, 'game_archive': binding(Path(inputs)),
               'hal_archive': binding(hal_archive),
               'player': binding(destination / 'ArTonelico.exe')}
    if hal_header:
        if receipt['hal_archive']['sha256'] != hal[2].lower():
            raise ValueError('The ordered HAL archive changed during link')
        receipt['hal_header'] = binding(hal_header)
    (destination / 'build-receipt.json').write_text(json.dumps(receipt, indent=2) + '\n', encoding='utf-8')
    marker.write_text(str(destination) + '\n', encoding='utf-8')
    print(destination, flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path)
    parser.add_argument('checkout', type=Path)
    parser.add_argument('revision')
    parser.add_argument('marker', type=Path)
    parser.add_argument('files', nargs='+')
    parser.add_argument('--from-bank', action='store_true')
    parser.add_argument('--label', default='bank-probe')
    parser.add_argument('--staged-receipt', type=Path)
    parser.add_argument('--hal-base-header', type=Path)
    parser.add_argument('--hal-archive', type=Path)
    parser.add_argument('--hal-sha256')
    args = parser.parse_args()
    if not args.label.replace('-', '').isalnum():
        parser.error('label must contain only letters, digits and hyphens')
    hal = (args.hal_base_header, args.hal_archive, args.hal_sha256)
    if any(hal) and not all(hal):
        parser.error('specify the HAL base header, archive and archive SHA-256 together')
    relink(args.run, args.checkout, args.revision, args.files, args.marker, args.from_bank, args.label,
           args.staged_receipt, hal if all(hal) else None)
