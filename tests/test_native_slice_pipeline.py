"""Retail AOT through the native builder, with a simulated Windows compiler and linker."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import zipfile
import pytest

import test_build_windows as bw
from test_build_windows import fixture_repo, build_inputs
from test_native_only_package import fixture as package_case, edit_archive, arguments as export_args
import test_package_port as ep

ROOT = Path(__file__).resolve().parents[1]

R = ROOT/'upstream/runtime'
build = bw.module


def write_zip(target,payload,manifest):
    with zipfile.ZipFile(target,'w',compression=zipfile.ZIP_DEFLATED) as z:
        for n,b in payload.files.items():z.writestr(n,b.read_bytes() if isinstance(b,Path) else b)
        z.writestr('package-manifest.json',json.dumps(manifest))


def test_actual_builder_executes_complete_native_profile(build_inputs, tmp_path, monkeypatch, raw_aot):
    # Keep the committed gitlink at its real prefix. Copying core/.git would
    # point the fixture back at the original checkout's submodule metadata.
    checkout = tmp_path / 'project'
    runtime = checkout / 'upstream/runtime'
    for source, target in ((ROOT, checkout), (R / 'core', runtime / 'core')):
        subprocess.run(['git', 'clone', '--quiet', '--shared', '--no-checkout', source, target], check=True)
        subprocess.run(['git', '-C', target, 'read-tree', 'HEAD'], check=True)
    # Preserve the exact build inputs even if Git's default checkout EOL differs.
    shutil.copytree(R, runtime, ignore=shutil.ignore_patterns('.git'), dirs_exist_ok=True)
    build_inputs['runtime'] = runtime
    build_inputs['elf'] = Path(os.environ['AT1_ELF'])
    units = sorted(raw_aot.glob('*.cpp'))
    build_inputs['compile']['units'] = {p.name: bw.FIXTURE_FLAGS.copy() for p in units}
    argv, _, destination, _ = bw.install_fake_windows_boundary(
        build_inputs, tmp_path, monkeypatch, real_transforms=True)
    assert build.main() == 0
    receipt = json.loads((destination / 'build-receipt.json').read_text())
    assert receipt['runtime_source']['root_prefix'] == 'upstream/runtime'
    assert 'core/runtime/src/ee/kernel.cpp' in receipt['runtime_source']['source_files']
    final = Path(receipt['generated'])
    record = build.read_native_compilation(final, receipt)
    assert list(record['stages']) == list(ep.port.compilation_tools().NATIVE_STAGES)
    original = json.loads((raw_aot / 'at1-raw-ee-translation.json').read_text())
    assert record['input'] == record['raw']['files'] == original['files']
    assert any((final / unit.name).read_bytes() != unit.read_bytes() for unit in units)
    with (final / units[0].name).open('ab') as unit:
        unit.write(b'\n// changed after publication\n')
    with pytest.raises(ValueError, match='final generated inventory drift'):
        build.read_native_compilation(final, receipt)


def test_player_archive_preserves_native_resource_bytes(package_case):
    args = export_args(package_case, True)
    args.native_resources = ROOT / 'game-data'
    ep.port.export(args)
    assert ep.port.verify_archive(package_case.destination)['kind'] == 'player'
    member = 'game-data/fonts.at1res'
    with zipfile.ZipFile(package_case.destination) as archive:
        original = archive.read(member)
    assert original == (args.native_resources / 'fonts.at1res').read_bytes()
    with pytest.raises(ValueError):
        ep.port.verify_archive(edit_archive(package_case, {member: original + b'x'}))
