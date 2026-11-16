"""Shared native slice seams: real transforms/receipts/export, CPU only.
Windows compiler/PE execution is an explicit fixture boundary, not a PLAYER build.
"""
import copy
import json
import os
from pathlib import Path
import shutil
import sys
import zipfile
import pytest

import test_build_windows as bw
from test_build_windows import game_cache, fixture_repo
from test_instrumentation_composition import composed, PRIVATE, ROOT
import test_package_port as ep

R = ROOT/'upstream/runtime'
build = bw.module


def export_args(test,player):
    a=ep.port.parser().parse_args(['--player' if player else '--source-only'])
    for key,value in dict(project=test.project,runtime_source=test.runtime,gs_source=test.gs,
        runtime_build=test.nb,gs_build=test.gb,launcher_build=test.lb,mingw_root=test.mingw,
        sdl_root=test.sdl,wgpu_notices=test.notices,destination=test.destination,
        runtime_binding=test.project/'config/runtime-text-binding.json',
        gs_binding=test.project/'config/gs-portable-source-binding.json').items():setattr(a,key,value)
    return a


def write_zip(target,payload,manifest):
    with zipfile.ZipFile(target,'w',compression=zipfile.ZIP_DEFLATED) as z:
        for n,b in payload.files.items():z.writestr(n,b.read_bytes() if isinstance(b,Path) else b)
        z.writestr('package-manifest.json',json.dumps(manifest))


def native_record(stages):
    native = {'elf_sha256': ep.port.RESOURCE_ELF_SHA, 'generated': str(stages['audio']),
              'resource_manifest': build.resource_manifest_binding(ROOT),
              'canonical_native_sources': {n:build.digest(ROOT/n) for n in build.SLICE_NATIVE_SOURCES}}
    for mode, prior in (('resource','name_text'),('audio','resource')):
        native[mode+'_hooks'] = {
            'script': build.file_binding(ROOT/('tools/instrument_'+mode+'_units.py')),
            'raw_inputs': build.game_inputs(stages[prior],R),
            'receipt': build.file_binding(stages['audio']/build.SLICE_RECEIPTS[mode])}
    native['native_slices'] = build.validate_slice_receipts(stages['audio'],R,native)
    return native


@pytest.mark.parametrize('failure',['missing','tampered','symlink','cmake','decoder'])
def test_atomic_canonical_slice_source_maps(fixture_repo,failure):
    for public,staged in build.SLICE_NATIVE_SOURCES.items():
        path=fixture_repo/staged;path.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(ROOT/public,path)
    for name in build.ADX_SOURCES:
        path=fixture_repo/name;path.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(R/name,path)
    cmake=fixture_repo/'CMakeLists.txt'
    cmake.write_text('\n'.join(n for n in (*build.SLICE_NATIVE_SOURCES.values(),*build.ADX_SOURCES) if n.endswith('.cpp')))
    expected={n:build.digest(ROOT/n) for n in build.SLICE_NATIVE_SOURCES}
    assert build.validate_native_sources(fixture_repo)==expected
    path=fixture_repo/build.SLICE_NATIVE_SOURCES['native/at1_native_music.hpp']
    if failure=='missing':path.unlink()
    elif failure=='tampered':path.write_bytes(path.read_bytes()+b'// drift')
    elif failure=='symlink':path.unlink();path.symlink_to(ROOT/'native/at1_native_music.hpp')
    elif failure=='cmake':cmake.write_text('')
    else:(fixture_repo/build.ADX_SOURCES[0]).unlink()
    with pytest.raises(ValueError,match='canonical|CMake|runtime source missing'):build.validate_native_sources(fixture_repo)


def test_real_selected_receipts_and_strict_generated_tree(composed):
    _, _, stages, report = composed
    native = native_record(stages)
    assert native['native_slices']['format']=='at1-native-slices-v1'
    # Missing receipt, stale script/adapters and tampered selected payload fail
    # even when no compiler is invoked. Restore only our OWNED generated files.
    for mode,filename in build.SLICE_RECEIPTS.items():
        missing = copy.deepcopy(native); del missing[mode+'_hooks']
        with pytest.raises(ValueError,match='missing producer'): build.validate_slice_receipts(stages['audio'],R,missing)
        stale = copy.deepcopy(native); stale[mode+'_hooks']['script']['sha256']='0'*64
        with pytest.raises(ValueError,match='stale instrumenter'): build.validate_slice_receipts(stages['audio'],R,stale)
        path=stages['audio']/filename; original=path.read_bytes()
        try:
            path.unlink()
            with pytest.raises(ValueError,match='missing/tampered'): build.validate_slice_receipts(stages['audio'],R,native)
            path.write_bytes(original+b'\n')
            with pytest.raises(ValueError,match='missing/tampered'): build.validate_slice_receipts(stages['audio'],R,native)
        finally: path.write_bytes(original)
    path=stages['audio']/'unit_0012.cpp'; original=path.read_bytes()
    try:
        path.write_bytes(original+b'// foreign\n')
        with pytest.raises(ValueError,match='selected generated tree'): build.validate_slice_receipts(stages['audio'],R,native)
    finally: path.write_bytes(original)
    report['selected_receipt_refusals']='PASS'


def test_real_historical_retained_cache(composed):
    # This assertion genuinely needs the frozen Windows archive and toolchain.
    # Fresh generated sources must not impersonate that historical oracle.
    _, _, stages, report = composed
    prior = PRIVATE/'native-windows/retail-2f0a3fe2-native-remaster-v16i'
    runtime = PRIVATE/'runtime-desktop-v2'
    elf = PRIVATE/'retail-files/SLPS_256.04'
    required = (prior/'build-receipt.json', prior/'build-cache/libps2game.a',
                runtime/'runtime/include/ps2/generated.hpp', elf)
    missing = [str(path) for path in required if not path.is_file()]
    if missing:
        pytest.skip('historical retained-cache inputs unavailable: ' + ', '.join(missing))
    receipt = json.loads((prior/'build-receipt.json').read_text())
    compiler = Path(receipt['compiler'])
    if not compiler.is_file():
        pytest.skip('historical retained-cache compiler unavailable: ' + str(compiler))
    admitted = build.validate_game_cache(prior,runtime,elf,stages['audio'],
        compiler,receipt['game_compile'],allow_cpp_delta=True)
    assert {'unit_0000.cpp','unit_0012.cpp','unit_00A9.cpp','unit_00AA.cpp'} <= set(admitted['rebuilt_units'])
    assert admitted['reused_units']
    report['real_retained_cache'] = {'rebuilt_units':admitted['rebuilt_units'], 'reused_count':len(admitted['reused_units'])}


def test_actual_builder_executes_both_last_without_global_include(game_cache,tmp_path,monkeypatch,composed):
    _,_,stages,_=composed
    cache=game_cache; runtime=cache['runtime']
    shutil.copytree(R/'runtime/include',runtime/'runtime/include',dirs_exist_ok=True)
    sources={**build.TEXT_NATIVE_SOURCES,**build.RU_NATIVE_SOURCES,**build.SYSTEM_NATIVE_SOURCES,**build.NAME_NATIVE_SOURCES,
             **build.BATTLE_NATIVE_SOURCES,**build.DESKTOP_NATIVE_SOURCES,**build.SLICE_NATIVE_SOURCES,
             **build.GAME_DATA_NATIVE_SOURCES}
    for public,staged in sources.items():
        target=runtime/staged; target.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(ROOT/public,target)
    for name in (*build.ADX_SOURCES,'CMakeLists.txt','runtime/src/kernel.cpp',
                 'runtime/src/disc.cpp','host/game_data_boot.hpp'):
        target=runtime/name;target.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(R/name,target)
    # The retained private runtime predates the new System module. Extend only
    # this owned fixture so its current UI hook has the same CMake consumer.
    cmake = runtime/'CMakeLists.txt'
    system_source = build.SYSTEM_NATIVE_SOURCES['native/at1_system_menu.cpp']
    if system_source not in cmake.read_text():
        cmake.write_text(cmake.read_text() + '\ntarget_sources(ps2runtime PRIVATE ' + system_source + ')\n')
    bw.bind_fixture_runtime(cache)
    # The fixture archive models only Windows compilation/linking. Its inputs
    # are the freshly translated retail tree, not a substitute historical build.
    cache['old']=stages['raw']
    cache['elf']=Path(os.environ.get('AT1_ELF', ROOT/'game-data/boot.elf'))
    cache['compile']['units']={p.name:build.LEGACY_FLAGS.copy() for p in cache['old'].glob('*.cpp')}
    cache['receipt'].update(elf_sha256=build.digest(cache['elf']),generated=str(cache['old']),
        bootstrap_entries={k:hex(v) for k,v in build.bootstrap_entries(cache['elf']).items()},
        game_compile=cache['compile'],game_inputs=build.game_inputs(cache['old'],runtime))
    bw.prepare_patch_archive(cache,[(p.name+'.obj',('old:'+p.name).encode()) for p in cache['old'].glob('*.cpp')])
    argv,events,dest,_=bw.install_fake_windows_boundary(cache,tmp_path,monkeypatch,real_transforms=True,translation_source=stages['raw'])
    argv += ['--'+mode.replace('_','-')+'-hooks' for mode in
             ('text','fastboot','widescreen','dialogue_pointer','pointer','recipe_pointer','battle_pointer','ui_text','name_text','resource','audio')]
    argv += ['--game-cache-patch',str(cache['prior'])]
    assert build.main()==0
    receipt=json.loads((dest/'build-receipt.json').read_text())
    assert list(k for k in receipt if k.endswith('_hooks'))[-2:]==['resource_hooks','audio_hooks']
    assert receipt['native_slices']==build.validate_slice_receipts(Path(receipt['generated']),runtime,receipt)
    assert receipt['game_compile']==cache['compile']
    assert 'native/at1_native_resources.hpp' in receipt['canonical_native_sources']
    assert 'runtime/include/at1_native_music.hpp' in receipt['game_inputs']['runtime_headers']
    assert 'delta-build' in events


@pytest.fixture
def export_fixture(composed):
    _,_,stages,_=composed
    test=ep.ExportTests();test.setUp()
    try:
        port=ep.port
        for n in port.SLICE_NATIVE_FILES:
            ep.put(test.project,'native/'+n,(ROOT/'native'/n).read_bytes())
            ep.put(test.runtime,port.runtime_native_path(n),(ROOT/'native'/n).read_bytes())
        for n in port.SLICE_TOOLS: ep.put(test.project,n,(ROOT/n).read_bytes())
        for n in (*port.ADX_SOURCES,'host/main.cpp','runtime/src/system.cpp'):
            ep.put(test.runtime,n,(R/n).read_bytes())
        ep.put(test.runtime,'CMakeLists.txt',(R/'CMakeLists.txt').read_bytes())
        test.runtime_identity=test.bind_source(test.runtime,'runtime-text-binding')
        native=native_record(stages)
        test.native_receipt.update({k:native[k] for k in ('resource_hooks','audio_hooks','native_slices','generated','elf_sha256','resource_manifest')})
        test.native_receipt.setdefault('canonical_native_sources',{}).update({
            'native/'+n:port.digest(test.project/('native/'+n)) for n in port.SLICE_NATIVE_FILES})
        test.native_receipt.update(runtime_source=test.runtime_identity,runtime_revision=test.runtime_identity['revision'])
        # Native slice metadata is reusable across fixture/runtime paths only
        # because all adapter/decoder bytes are exact, not path assertions.
        test.native_receipt['build_driver']={'path':str(test.project/'tools/build_windows.py'),**port.binding(test.project/'tools/build_windows.py')}
        test.native_receipt['text_hooks']['script']={'path':str(test.project/'tools/instrument_text_units.py'),**port.binding(test.project/'tools/instrument_text_units.py')}
        ep.json_put(test.nb,'build-receipt.json',test.native_receipt)
        launcher=json.loads((test.lb/'launcher-build.json').read_text());launcher['accepted_elf_sha256']=port.RESOURCE_ELF_SHA
        ep.json_put(test.lb,'launcher-build.json',launcher)
        yield test
    finally:test.doCleanups()


def test_source_payload_and_archive_mutants(export_fixture):
    test=export_fixture;port=ep.port
    args=export_args(test,False);payload,manifest=port.prepare(args)
    target=test.root/'source-native.zip'
    write_zip(target,payload,manifest)
    assert port.verify_archive(target)['kind']=='source'
    for name in (*port.SLICE_TOOLS,*('native/'+n for n in port.SLICE_NATIVE_FILES),
                 *('upstream/runtime/'+n for n in port.ADX_SOURCES)):
        bad=test.root/'source-bad.zip'
        with zipfile.ZipFile(target) as z: contents={n:z.read(n) for n in z.namelist()}
        del contents[name]
        m=json.loads(contents['package-manifest.json']);del m['files'][name]
        contents['package-manifest.json']=json.dumps(m).encode()
        with zipfile.ZipFile(bad,'w') as z:
            for n,b in contents.items():z.writestr(n,b)
        with pytest.raises(ValueError,match='missing'):port.verify_archive(bad)


def test_player_optional_native_resource_and_receipt_mutants(export_fixture):
    test=export_fixture;port=ep.port
    args=export_args(test,True)
    blob=ROOT/'game-data'
    args.native_resources=blob
    payload,manifest=port.prepare(args)
    target=test.root/'player-native.zip';write_zip(target,payload,manifest)
    assert port.verify_archive(target)['kind']=='player'
    assert manifest['files']['game-data/fonts.at1res']==port.RESOURCE_BLOB
    for mode,filename in port.SLICE_RECEIPTS.items():
        saved=test.native_receipt.pop(mode+'_hooks')
        ep.json_put(test.nb,'build-receipt.json',test.native_receipt)
        with pytest.raises(ValueError,match='missing producer'):port.prepare(args)
        test.native_receipt[mode+'_hooks']=saved
    ep.json_put(test.nb,'build-receipt.json',test.native_receipt)
    for change in ('missing','tampered','provenance'):
        with zipfile.ZipFile(target) as z:contents={n:z.read(n) for n in z.namelist()}
        m=json.loads(contents['package-manifest.json'])
        if change=='missing':
            del contents['game-data/fonts.at1res'];del m['files']['game-data/fonts.at1res']
        elif change=='tampered':
            contents['game-data/fonts.at1res']+=b'x'
        else:del m['provenance']['native_resources']
        contents['package-manifest.json']=json.dumps(m).encode()
        bad=test.root/'player-bad.zip'
        with zipfile.ZipFile(bad,'w') as z:
            for n,b in contents.items():z.writestr(n,b)
        with pytest.raises(ValueError,match='resource|game-data|content hash'):port.verify_archive(bad)
