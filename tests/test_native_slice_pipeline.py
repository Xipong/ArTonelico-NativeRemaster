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
from test_instrumentation_composition import composed, ROOT
from retail_test_inputs import private_path
import test_package_port as ep

R = ROOT/'upstream/runtime'
build = bw.module


def export_args(test,player):
    a=ep.port.parser().parse_args(['--player' if player else '--source-only'])
    for key,value in dict(project=test.project,runtime_source=test.runtime,
        runtime_build=test.nb,mingw_root=test.mingw,
        sdl_root=test.sdl,wgpu_notices=test.notices,destination=test.destination,
        runtime_binding=test.project/'config/runtime-text-binding.json').items():setattr(a,key,value)
    return a


def write_zip(target,payload,manifest):
    with zipfile.ZipFile(target,'w',compression=zipfile.ZIP_DEFLATED) as z:
        for n,b in payload.files.items():z.writestr(n,b.read_bytes() if isinstance(b,Path) else b)
        z.writestr('package-manifest.json',json.dumps(manifest))


def native_record(stages, labels=False, runtime=R):
    native = {'elf_sha256': ep.port.RESOURCE_ELF_SHA, 'generated': str(stages['audio']),
              'resource_manifest': build.resource_manifest_binding(ROOT),
              'canonical_native_sources': {n:build.digest(ROOT/n) for n in build.SLICE_NATIVE_SOURCES}}
    for mode, prior in (('resource','save_backgrounds'),('audio','resource')):
        native[mode+'_hooks'] = {
            'script': build.file_binding(ROOT/('tools/instrument_'+mode+'_units.py')),
            'raw_inputs': build.game_inputs(stages[prior],R),
            'receipt': build.file_binding(stages['audio']/build.SLICE_RECEIPTS[mode])}
    if labels:
        native['generated'] = str(stages['screen'])
        native['build_profile'] = 'at1-native-pc-v1'
        authored = build.authored_instrumenter()
        final = stages['screen']
        binding = final/'authored_effect-hooks-binding.json'
        native['authored_effect_hooks'] = {
            'script': build.file_binding(build.hook_script('authored_effect')),
            'asset_instrumenter': build.file_binding(build.hook_script('effect_asset')),
            'glyph_instrumenter': build.file_binding(build.hook_script('glyph_cache')),
            'hse_screen_instrumenter': build.file_binding(ROOT/'tools/instrument_hse_screen_writers.py'),
            'hse_timeline_instrumenter': build.file_binding(ROOT/'tools/instrument_hse_timeline.py'),
            'hse_pose_instrumenter': build.file_binding(ROOT/'tools/instrument_hse_pose.py'),
            'raw_inputs': build.game_inputs(stages['audio'], R),
            'receipt': build.file_binding(final/authored.RESULT),
            'binding': {'path': str(binding), **build.file_binding(binding)}}
        native['screen_hooks'] = {
            'script': build.file_binding(ROOT/'tools/instrument_screen_units.py'),
            'receipt': build.file_binding(final/'at1-screen-instrumentation.json'),
            'raw_inputs': build.game_inputs(stages['texture_label'],R)}
        native['canonical_native_sources'].update({n: build.digest(ROOT/n) for n in
            (*build.TEXTURE_LABEL_NATIVE_SOURCES, 'native/at1_native_ui.hpp')})
        native.update({key+'_hooks': {} for key in ('text', 'ui_text', 'name_text')})
        mappings = {**build.TEXTURE_LABEL_NATIVE_SOURCES, 'native/at1_native_ui.hpp': 'native/at1_native_ui.hpp'}
        native['texture_label_hooks'] = {
            'script': build.file_binding(ROOT/'tools/instrument_texture_label_units.py'),
            'receipt': build.file_binding(stages['texture_label']/build.TEXTURE_LABEL_RECEIPT),
            'raw_inputs': build.game_inputs(stages['authored_effect'],R),
            'source_files': build.texture_label_source_files(ROOT),
            'staged_module_sources': {mirror: build.digest(ROOT/name) for name, mirror in mappings.items()}}
    native['native_slices'] = build.validate_slice_receipts(Path(native['generated']),runtime,native)
    return native


SLICE_MEMBERS = ('native/at1_native_music.hpp', 'native/at1_audio_contract.hpp',
                 'native/at1_audio_trace.hpp', 'native/at1_audio_loop_contract.hpp', 'native/at1_resource_identity.hpp',
                 'native/at1_native_lzr.cpp', 'native/at1_native_lzr.hpp',
                 'native/at1_native_strings.cpp', 'native/at1_native_strings.hpp',
                 'native/at1_native_memory.cpp', 'native/at1_native_memory.hpp',
                 'native/at1_native_resources.hpp', 'native/at1_resource_file.hpp',
                 'native/at1_resource_package.hpp', 'native/at1_resource_provider.hpp',
                 'native/at1_scene_registry.hpp', 'native/at1_hse_owner_epoch.hpp',
                 'native/at1_display_resources.hpp', 'native/at1_surface_resources.hpp')


@pytest.mark.parametrize('failure,member', [
    *(pytest.param(failure, member, id=f'{failure}-{Path(member).name}')
      for failure in ('missing', 'tampered', 'symlink') for member in SLICE_MEMBERS),
    pytest.param('cmake', None, id='cmake'),
    pytest.param('decoder', None, id='decoder'),
])
def test_atomic_canonical_slice_source_maps(fixture_repo,failure,member):
    bw.stage_complete_native_runtime(fixture_repo)
    profile=dict(ui_text_hooks=True,name_text_hooks=True,battle_pointer_hooks=True,texture_label_hooks=True)
    expected={n:build.digest(ROOT/n) for n in (*build.native_profile_sources(),
        *build._NATIVE_SOURCES.DIRECT_NATIVE_SOURCES, build.HD_SAMPLING_SOURCE)}
    assert build.validate_native_sources(fixture_repo,**profile)==expected
    if failure=='cmake':
        (fixture_repo/'CMakeLists.txt').write_text('')
    elif failure=='decoder':
        (fixture_repo/build.ADX_SOURCES[0]).unlink()
    elif build.SLICE_NATIVE_SOURCES[member] == member:
        # A direct source must be consumed from native/, never a restored mirror.
        if failure == 'missing':
            cmake = fixture_repo/'CMakeLists.txt'
            cmake.write_text(cmake.read_text().replace(build._NATIVE_SOURCES.direct_cmake_source(member), ''))
        else:
            retired = fixture_repo/build._NATIVE_SOURCES.native_mirrors(Path(member).name)[member]
            retired.parent.mkdir(parents=True, exist_ok=True)
            if failure == 'tampered':
                retired.write_bytes((ROOT/member).read_bytes()+b'// drift')
            else:
                retired.symlink_to(ROOT/member)
    else:
        path=fixture_repo/build.SLICE_NATIVE_SOURCES[member]
        if failure=='missing':path.unlink()
        elif failure=='tampered':path.write_bytes(path.read_bytes()+b'// drift')
        elif failure=='symlink':path.unlink();path.symlink_to(ROOT/member)
    with pytest.raises(ValueError,match='canonical|CMake|runtime source missing|retired native runtime mirror'):
        build.validate_native_sources(fixture_repo,**profile)


def test_real_selected_receipts_and_strict_generated_tree(composed):
    _, _, stages, report = composed
    native = native_record(stages)
    assert native['native_slices']['format']=='at1-native-slices-v1'
    stale_parent = copy.deepcopy(native)
    stale_parent['resource_hooks']['raw_inputs'] = build.game_inputs(stages['name_text'], R)
    with pytest.raises(ValueError, match='^native slice raw input receipt drift: resource$'):
        build.validate_slice_receipts(stages['audio'], R, stale_parent)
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


def test_real_historical_retained_cache(composed, tmp_path):
    # This assertion genuinely needs the frozen Windows archive and toolchain.
    # Fresh generated sources must not impersonate that historical oracle.
    _, _, stages, report = composed
    prior = private_path('native-windows/retail-2f0a3fe2-native-remaster-v16i')
    runtime = private_path('runtime-desktop-v2')
    elf = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
    if prior is None or runtime is None or elf is None:
        pytest.skip('historical retained-cache bundle requires AT1_PRIVATE_ROOT')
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
    # Exercise a real cache delta against its own frozen header ABI, not today's
    # new System page with a historical runtime that never had its header.
    delta = tmp_path / 'historical-delta'
    shutil.copytree(historical, delta)
    changed = delta / 'unit_0012.cpp'
    changed.write_bytes(changed.read_bytes() + b'\n// owned cache delta witness\n')
    admitted = build.validate_game_cache(prior,runtime,elf,delta,
        compiler,receipt['game_compile'],allow_cpp_delta=True)
    assert admitted['rebuilt_units'] == ['unit_0012.cpp']
    assert admitted['reused_units']
    if not (runtime/'runtime/include/at1_system_menu.hpp').is_file():
        with pytest.raises(ValueError, match='missing quoted header at1_system_menu.hpp'):
            build.validate_game_cache(prior,runtime,elf,stages['audio'],
                compiler,receipt['game_compile'],allow_cpp_delta=True)
    report['real_retained_cache'] = {'rebuilt_units':admitted['rebuilt_units'], 'reused_count':len(admitted['reused_units']),
                                    'scope':'real historical archive with owned one-unit delta; not current-header ABI reuse'}


@pytest.mark.parametrize('patch_cache', [False, True], ids=['fresh', 'patch'])
def test_actual_builder_executes_complete_native_profile(game_cache,tmp_path,monkeypatch,composed,patch_cache):
    _,_,stages,_=composed
    cache=game_cache; runtime=cache['runtime']
    shutil.copytree(R/'runtime/include',runtime/'runtime/include',dirs_exist_ok=True)
    shutil.copytree(R/'engine/include',runtime/'engine/include',dirs_exist_ok=True)
    bw.stage_complete_native_runtime(runtime)
    # The checkout's real CMake file above must already own the System source.
    source=build.source_identity(runtime,None)
    cache['receipt'].update(runtime_revision=source['revision'],runtime_source=source)
    # The fixture archive models only Windows compilation/linking. Its inputs
    # are the freshly translated retail tree, not a substitute historical build.
    cache['old']=stages['raw']
    cache['elf']=Path(os.environ.get('AT1_ELF', ROOT/'game-data/boot.elf'))
    cache['compile']['units']={p.name:bw.FIXTURE_FLAGS.copy() for p in cache['old'].glob('*.cpp')}
    cache['receipt'].update(elf_sha256=build.digest(cache['elf']),generated=str(cache['old']),
        bootstrap_entries={k:hex(v) for k,v in build.bootstrap_entries(cache['elf']).items()},
        game_compile=cache['compile'],game_inputs=build.game_inputs(cache['old'],runtime))
    bw.prepare_patch_archive(cache,[(p.name+'.obj',('old:'+p.name).encode()) for p in cache['old'].glob('*.cpp')])
    argv,events,dest,_=bw.install_fake_windows_boundary(cache,tmp_path,monkeypatch,real_transforms=True,translation_source=stages['raw'])
    if patch_cache: argv += ['--game-cache-patch',str(cache['prior'])]
    assert build.main()==0
    receipt=json.loads((dest/'build-receipt.json').read_text())
    assert receipt['build_profile']=='at1-native-pc-v1'
    assert build.validate_texture_label_receipt(Path(receipt['generated']), runtime, receipt)
    assert receipt['native_slices']==build.validate_slice_receipts(Path(receipt['generated']),runtime,receipt)
    assert receipt['game_compile']==cache['compile']
    assert ('delta-build' in events) is patch_cache
    if patch_cache:
        assert receipt['game_cache']['mode']=='patched'
        assert receipt['game_cache']['rebuilt_units'] and receipt['game_cache']['reused_units']


@pytest.fixture(scope='module')
def export_baseline(composed):
    _,_,stages,_=composed
    test=ep.ExportTests();test.setUp()
    try:
        port=ep.port
        # Real AOT inputs bind their transitive runtime header closure too.
        shutil.copytree(R/'runtime/include',test.runtime/'runtime/include',dirs_exist_ok=True)
        shutil.copytree(R/'engine/include',test.runtime/'engine/include',dirs_exist_ok=True)
        # Stage the actual System and component dependencies declared by CMake.
        native_files=(*port.SLICE_NATIVE_FILES,*port.SYSTEM_NATIVE_FILES,*port.TEXTURE_LABEL_NATIVE_FILES,
                      *port.COMPONENT_NATIVE_FILES,port.STREAM_NATIVE)
        for n in native_files:
            ep.put(test.project,'native/'+n,(ROOT/'native'/n).read_bytes())
            staged = port.runtime_native_path(n)
            if staged != 'native/' + n:
                ep.put(test.runtime, staged, (ROOT/'native'/n).read_bytes())
        slice_tools = port.SLICE_TOOLS
        for n in (*slice_tools, *build.texture_label_source_files(ROOT), *port.COMPONENT_TOOLS,
                  'tools/input_source_profiles.py'): ep.put(test.project,n,(ROOT/n).read_bytes())
        for n in (*port.ADX_SOURCES,*port.COMPONENT_CONSUMERS,'host/main.cpp','host/music_capture_file.hpp','runtime/src/system.cpp'):
            ep.put(test.runtime,n,(R/n).read_bytes())
        test.runtime_identity=test.bind_source(test.runtime,'runtime-text-binding')
        # Keep the complete mandatory profile. Every producer must bind the
        # same real final tree, not synthetic predecessors beside real slices.
        native=test.native_receipt
        final=stages['screen']
        native.update(generated=str(final),elf_sha256=port.RESOURCE_ELF_SHA,
                      resource_manifest=build.resource_manifest_binding(test.project))
        prior=stages['raw']
        for mode,filename in build.NATIVE_TRANSFORMS:
            script=test.project/('tools/instrument_'+mode+'_units.py')
            native[mode+'_hooks'].update(
                script={'path':str(script),**build.file_binding(script)},
                raw_inputs=build.game_inputs(prior,test.runtime),
                receipt={'path':str(final/filename),**build.file_binding(final/filename)})
            if mode == 'authored_effect':
                sidecar = final/(mode+'-hooks-binding.json')
                native[mode+'_hooks']['binding'] = {'path':str(sidecar), **build.file_binding(sidecar)}
            prior=stages[mode]
        test.native_receipt.setdefault('canonical_native_sources',{}).update({
            'native/'+n:port.digest(test.project/('native/'+n)) for n in native_files})
        test.native_receipt.update(runtime_source=test.runtime_identity,runtime_revision=test.runtime_identity['revision'])
        # Native slice metadata is reusable across fixture/runtime paths only
        # because all adapter/decoder bytes are exact, not path assertions.
        test.native_receipt['build_driver']={'path':str(test.project/'tools/build_windows.py'),**port.binding(test.project/'tools/build_windows.py')}
        test.native_receipt['text_hooks']['script']={'path':str(test.project/'tools/instrument_text_units.py'),**port.binding(test.project/'tools/instrument_text_units.py')}
        native['ui_source_profile']=build.validate_ui_profile_receipt(final,native,test.project)
        native['native_slices']=build.validate_slice_receipts(final,test.runtime,native,test.project)
        ep.json_put(test.nb,'build-receipt.json',test.native_receipt)
        yield test
    finally:test.doCleanups()


@pytest.fixture
def export_fixture(export_baseline):
    # Both archive branches start from the same built tree. Receipt mutations
    # are test-local even when a refusal assertion aborts the PLAYER case.
    original = copy.deepcopy(export_baseline.native_receipt)
    try:
        yield export_baseline
    finally:
        export_baseline.native_receipt = original
        ep.json_put(export_baseline.nb, 'build-receipt.json', original)


def test_source_payload_and_archive_mutants(export_fixture):
    test=export_fixture;port=ep.port
    args=export_args(test,False);payload,manifest=port.prepare(args)
    target=test.root/'source-native.zip'
    write_zip(target,payload,manifest)
    assert port.verify_archive(target)['kind']=='source'
    with zipfile.ZipFile(target) as z:
        original={n:z.read(n) for n in z.namelist()}
    for name in (*port.SLICE_TOOLS,*('native/'+n for n in port.SLICE_NATIVE_FILES),
                 *('upstream/runtime/'+n for n in port.ADX_SOURCES)):
        bad=test.root/'source-bad.zip'
        contents=original.copy()
        del contents[name]
        m=json.loads(contents['package-manifest.json']);del m['files'][name]
        contents['package-manifest.json']=json.dumps(m).encode()
        with zipfile.ZipFile(bad,'w') as z:
            for n,b in contents.items():z.writestr(n,b)
        with pytest.raises(ValueError) as error:port.verify_archive(bad)
        if name.startswith('upstream/runtime/'):
            assert str(error.value)=='archive complete runtime source inventory mismatch: '+name
        else:
            assert 'missing' in str(error.value)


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
        with pytest.raises(ValueError,match='native PC profile requires producer: '+mode):port.prepare(args)
        test.native_receipt[mode+'_hooks']=saved
    ep.json_put(test.nb,'build-receipt.json',test.native_receipt)
    with zipfile.ZipFile(target) as z:
        original={n:z.read(n) for n in z.namelist()}
    for change in ('missing','tampered','provenance','resource-hooks','display-hooks',
                   'texture-label-caption-source','texture-label-startup-source'):
        contents=original.copy()
        m=json.loads(contents['package-manifest.json'])
        if change=='missing':
            del contents['game-data/fonts.at1res'];del m['files']['game-data/fonts.at1res']
        elif change=='tampered':
            contents['game-data/fonts.at1res']+=b'x'
        elif change=='provenance':del m['provenance']['native_resources']
        elif change.startswith('texture-label-'):
            # Rehash the missing source owner throughout the archive so the
            # current source-binding contract must reject the receipt itself.
            member='diagnostics/build/'+build.TEXTURE_LABEL_RECEIPT
            receipt=json.loads(contents[member])
            assert build.valid_texture_label_hooks(receipt)
            owner='caption_draw' if change=='texture-label-caption-source' else 'startup'
            del receipt['source_bindings'][owner]
            contents[member]=json.dumps(receipt).encode()
            binding={'size':len(contents[member]),'sha256':port.hashlib.sha256(contents[member]).hexdigest()}
            m['files'][member]=binding
            m['provenance']['texture_label_hooks']['receipt']=binding
            m['provenance']['native_pipeline']['texture_label']['receipt']=binding
        else:
            # Keep all outer hashes self-consistent: rejection must come from
            # the actual resource transform contract, not ZIP content hashing.
            member='diagnostics/build/'+port.SLICE_RECEIPTS['resource']
            receipt=json.loads(contents[member])
            owners = port.slice_hook_owners(port.verified_source_files(m['provenance']['runtime_source']),
                                            m['provenance']['canonical_native_sources'])
            assert port.resource_hook_roster(receipt['hooks'], owners)
            del receipt['hooks']['0033EF60' if change=='display-hooks' else '00102298']
            contents[member]=json.dumps(receipt).encode()
            binding={'size':len(contents[member]),'sha256':port.hashlib.sha256(contents[member]).hexdigest()}
            m['files'][member]=binding
            m['provenance']['native_slices']['resource']['receipt']=binding
            m['provenance']['native_pipeline']['resource']['receipt']=binding
        contents['package-manifest.json']=json.dumps(m).encode()
        bad=test.root/'player-bad.zip'
        with zipfile.ZipFile(bad,'w') as z:
            for n,b in contents.items():z.writestr(n,b)
        reason = {'resource-hooks':'^native slice archive transform receipt mismatch: resource$',
                  'display-hooks':'^native slice archive transform receipt mismatch: resource$',
                  'texture-label-caption-source':'^texture-label archive transform/profile/chain mismatch$',
                  'texture-label-startup-source':'^texture-label archive transform/profile/chain mismatch$'}.get(
                      change,'resource|game-data|content hash')
        with pytest.raises(ValueError,match=reason):port.verify_archive(bad)
