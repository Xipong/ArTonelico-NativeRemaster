"""Retail AOT through the native builder, with a simulated Windows compiler and linker."""
import json
import os
from pathlib import Path
import shutil
import zipfile
import pytest

import test_build_windows as bw
from test_build_windows import fixture_repo, build_inputs
from test_native_only_package import fixture as package_case, edit_archive
import test_package_port as ep

ROOT = Path(__file__).resolve().parents[1]

R = ROOT/'upstream/runtime'
build = bw.module


def export_args(test,player):
    a=ep.port.parser().parse_args(['--player' if player else '--source-only'])
    for key,value in dict(project=test.project,runtime_source=test.runtime,
        runtime_build=test.nb,mingw_root=test.mingw,
        sdl_root=test.sdl,vulkan_notices=test.notices,destination=test.destination,
        runtime_binding=test.project/'config/runtime-text-binding.json').items():setattr(a,key,value)
    return a


def write_zip(target,payload,manifest):
    with zipfile.ZipFile(target,'w',compression=zipfile.ZIP_DEFLATED) as z:
        for n,b in payload.files.items():z.writestr(n,b.read_bytes() if isinstance(b,Path) else b)
        z.writestr('package-manifest.json',json.dumps(manifest))


def test_actual_builder_executes_complete_native_profile(build_inputs, tmp_path, monkeypatch, raw_aot):
    runtime = build_inputs['runtime']
    shutil.copytree(R, runtime, dirs_exist_ok=True)
    bw.stage_complete_native_runtime(runtime)
    build_inputs['elf'] = Path(os.environ['AT1_ELF'])
    units = sorted(raw_aot.glob('*.cpp'))
    build_inputs['compile']['units'] = {p.name: bw.FIXTURE_FLAGS.copy() for p in units}
    argv, _, destination, _ = bw.install_fake_windows_boundary(
        build_inputs, tmp_path, monkeypatch, real_transforms=True)
    assert build.main() == 0
    receipt = json.loads((destination / 'build-receipt.json').read_text())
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
