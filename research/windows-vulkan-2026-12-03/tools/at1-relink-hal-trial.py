"""Link the verified bank probe objects against a separately reviewed HAL archive."""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess


def binding(path):
    with path.open('rb') as file:
        return {'size': path.stat().st_size, 'sha256': hashlib.file_digest(file, 'sha256').hexdigest()}


def relink(run, archive, expected_sha, revision, marker):
    out = run / 'out'
    bank = out / 'bank-probe-player'
    work = run / 'resumed-runtime'
    original = json.loads((out / 'continued-player/build-receipt.json').read_text(encoding='utf-8'))
    bank_receipt = json.loads((bank / 'build-receipt.json').read_text(encoding='utf-8'))
    if binding(bank / 'ArTonelico.exe') != bank_receipt['player']:
        raise ValueError('Bank probe executable changed')
    if binding(archive)['sha256'] != expected_sha.lower():
        raise ValueError('HAL archive differs from the reviewed build')
    local_archive = out / 'vulkan-hint-trial-hal.a'
    shutil.copyfile(archive, local_archive)
    if binding(local_archive) != binding(archive):
        raise ValueError('HAL archive changed during copying')

    opts = original['configure']
    if sum(arg.startswith('-DAT1_HAL_LIBRARY=') for arg in opts) != 1:
        raise ValueError('Unexpected HAL link configuration')
    configure = [f'-DAT1_HAL_LIBRARY={local_archive.as_posix()}' if arg.startswith('-DAT1_HAL_LIBRARY=')
                 else arg for arg in opts]
    build_inputs = ('compile_commands.json', 'libps2runtime.a')
    before = {name: binding(work / name) for name in build_inputs}
    game_archive = Path(original['game_import']['archive_windows'])
    if binding(game_archive) != bank_receipt['game_archive']:
        raise ValueError('The verified game archive was altered')
    with (out / 'vulkan-hint-trial-build.log').open('wb') as log:
        subprocess.run(configure, cwd=work, stdout=log, stderr=subprocess.STDOUT, check=True)
        if binding(work / 'compile_commands.json') != before['compile_commands.json']:
            raise ValueError('C++ compiler inputs changed when selecting the HAL archive')
        subprocess.run([configure[0], '--build', '.', '--parallel', '4', '--target', 'ps2run'],
                       cwd=work, stdout=log, stderr=subprocess.STDOUT, check=True)
    if any(binding(work / name) != expected for name, expected in before.items()):
        raise ValueError('Compiled C++ inputs changed during HAL relink')
    if binding(game_archive) != bank_receipt['game_archive'] or binding(local_archive)['sha256'] != expected_sha.lower():
        raise ValueError('A link archive changed during the build')
    ninja = (work / 'build.ninja').read_text(encoding='utf-8')
    hal_link = local_archive.as_posix().replace(':', '$:')
    if hal_link not in ninja and local_archive.as_posix() not in ninja:
        raise ValueError('Candidate HAL archive is absent from the final link plan')
    destination = out / 'vulkan-hint-trial-player'
    shutil.copytree(bank, destination, ignore=shutil.ignore_patterns('ArTonelico.exe', 'build-receipt.json'))
    shutil.copy2(work / 'ps2run.exe', destination / 'ArTonelico.exe')
    receipt = {'method': 'Link only with independently verified Vulkan HAL archive',
               'base_receipt': binding(bank / 'build-receipt.json'), 'runtime_cpp': before,
               'hal_revision': revision, 'hal_archive': binding(local_archive), 'game_archive': binding(game_archive),
               'player': binding(destination / 'ArTonelico.exe'), 'configure': configure}
    (destination / 'build-receipt.json').write_text(json.dumps(receipt, indent=2) + '\n', encoding='utf-8')
    marker.write_text(str(destination) + '\n', encoding='utf-8')
    print(destination, flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run', type=Path)
    parser.add_argument('archive', type=Path)
    parser.add_argument('sha256')
    parser.add_argument('revision')
    parser.add_argument('marker', type=Path)
    args = parser.parse_args()
    relink(args.run, args.archive, args.sha256, args.revision, args.marker)
