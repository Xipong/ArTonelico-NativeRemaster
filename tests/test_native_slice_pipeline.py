"""Retail AOT through the native builder, with a simulated Windows compiler and linker."""
import json
import os
from pathlib import Path
import shutil
import zipfile
import pytest

import test_build_windows as bw
from test_build_windows import fixture_repo, game_cache
from test_native_only_package import fixture as package_case, edit_archive
from retail_test_inputs import private_path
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


def test_real_historical_retained_cache(tmp_path):
    prior = private_path('native-windows/retail-2f0a3fe2-native-remaster-v16i')
    runtime = private_path('runtime-desktop-v2')
    elf = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
    if prior is None or runtime is None or elf is None:
        pytest.skip('explicit AT1_PRIVATE_ROOT required for historical retained-cache inputs')
    required = (prior/'build-receipt.json', prior/'build-cache/libps2game.a',
                runtime/'runtime/include/ps2/generated.hpp', elf)
    missing = [str(path) for path in required if not path.is_file()]
    if missing:
        pytest.skip('historical retained-cache inputs unavailable: ' + ', '.join(missing))
    receipt = json.loads((prior/'build-receipt.json').read_text())
    compiler = Path(receipt['compiler'])
    if not compiler.is_file():
        pytest.skip('historical retained-cache compiler unavailable: ' + str(compiler))
    historical = Path(receipt['generated'])
    if not historical.is_dir():
        pytest.skip('historical generated inputs unavailable: ' + str(historical))
    delta = tmp_path / 'historical-delta'
    shutil.copytree(historical, delta)
    changed = delta / 'unit_0012.cpp'
    changed.write_bytes(changed.read_bytes() + b'\n// owned cache delta witness\n')
    admitted = build.validate_game_cache(prior,runtime,elf,delta,
        compiler,receipt['game_compile'],allow_cpp_delta=True)
    assert admitted['rebuilt_units'] == ['unit_0012.cpp']
    assert admitted['reused_units']


@pytest.mark.parametrize('patch_cache', [False, True], ids=['fresh', 'patch'])
def test_actual_builder_executes_complete_native_profile(game_cache, tmp_path, monkeypatch, raw_aot, patch_cache):
    runtime = game_cache['runtime']
    shutil.copytree(R, runtime, dirs_exist_ok=True)
    bw.stage_complete_native_runtime(runtime)
    game_cache['old'] = raw_aot
    game_cache['elf'] = Path(os.environ['AT1_ELF'])
    units = sorted(raw_aot.glob('*.cpp'))
    game_cache['compile']['units'] = {p.name: bw.FIXTURE_FLAGS.copy() for p in units}
    if patch_cache:
        source = build.source_identity(runtime, None)
        game_cache['receipt'].update(
            runtime_revision=source['revision'],
            runtime_source=source,
            elf_sha256=build.digest(game_cache['elf']),
            generated=str(raw_aot),
            bootstrap_entries={k: hex(v) for k, v in build.bootstrap_entries(game_cache['elf']).items()},
            game_compile=game_cache['compile'],
            game_inputs=build.game_inputs(raw_aot, runtime),
        )
        members = [(p.name + '.obj', ('old:' + p.name).encode()) for p in units]
        bw.prepare_patch_archive(game_cache, members)
    argv, _, destination, _ = bw.install_fake_windows_boundary(
        game_cache, tmp_path, monkeypatch, real_transforms=True, translation_source=raw_aot)
    if patch_cache:
        argv.extend(['--game-cache-patch', str(game_cache['prior'])])
    assert build.main() == 0
    receipt = json.loads((destination / 'build-receipt.json').read_text())
    final = Path(receipt['generated'])
    assert receipt['native_slices'] == build.validate_slice_receipts(final, runtime, receipt)
    assert any((final / unit.name).read_bytes() != unit.read_bytes() for unit in units)
    if patch_cache:
        assert receipt['game_cache']['mode'] == 'patched'
        assert receipt['game_cache']['rebuilt_units'] and receipt['game_cache']['reused_units']
    else:
        with (final / units[0].name).open('ab') as unit:
            unit.write(b'\n// changed after publication\n')
        with pytest.raises(ValueError, match='selected generated tree'):
            build.validate_slice_receipts(final, runtime, receipt)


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
