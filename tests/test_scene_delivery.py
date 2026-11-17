"""Scene helper closure through real ZIP verification; no game/PE execution."""
import copy
import hashlib
import json
from pathlib import Path
import zipfile

import pytest
import test_package_port as ep
from test_native_build_inputs import source_export, args as source_args

ROOT = Path(__file__).resolve().parents[1]
SCENE = 'tools/instrument_scene_units.py'
CONSUMER = 'tools/instrument_resource_units.py'


@pytest.fixture
def export_case(tmp_path, monkeypatch):
    monkeypatch.setenv('AGENT_RUN_DIR', str(tmp_path))
    monkeypatch.setenv('AGENT_OUT_DIR', str(tmp_path))
    case = ep.ExportTests()
    case.setUp()
    try:
        yield case
    finally:
        case.doCleanups()


def test_scene_closure_follows_imports_not_mentions():
    for source in (b'# from instrument_scene_units import block\n',
                   b'"import instrument_scene_units"\n', b'def block(): pass\n'):
        assert ep.port.scene_source_tools(source) == ()
        assert SCENE not in ep.port.slice_source_tools(b'', b'', source)
    for source in (b'import instrument_scene_units as scene\n',
                   (ROOT/CONSUMER).read_bytes()):
        assert ep.port.scene_source_tools(source) == (SCENE,)
        assert ep.port.slice_source_tools(b'', b'', source)[-1] == SCENE


def test_source_requires_bundled_scene_import_even_without_slice_receipts(export_case):
    case = export_case
    closure = ep.port.build_helper().composition_source_tools((SCENE,), lambda name: (ROOT/name).read_bytes())
    for name in (CONSUMER, *closure):
        ep.put(case.project, name, (ROOT/name).read_bytes())
    case.call(source=True)
    with zipfile.ZipFile(case.destination) as archive:
        manifest = json.loads(archive.read('package-manifest.json'))
        assert manifest['files'][SCENE]['sha256'] == hashlib.sha256(archive.read(SCENE)).hexdigest()
        assert 'native_slice_tools' not in manifest['provenance']
    missing = case.rewrite_archive({SCENE: None})
    with pytest.raises(ValueError, match='required archive inventory missing'):
        ep.port.verify_archive(missing)


def test_legacy_source_needs_no_scene_helper(export_case):
    case = export_case
    ep.put(case.project, CONSUMER, 'def instrument_scene_registry(source): return source\n')
    assert not (case.project/SCENE).exists()
    case.call(source=True)
    assert ep.port.verify_archive(case.destination)['kind'] == 'source'


def test_legacy_slice_source_exports_without_scene_module(source_export):
    case = source_export
    ep.put(case.project, CONSUMER, 'def instrument_scene_registry(source): return source\n')
    profile = case.project/'tools/resource_profile.py'
    profile.write_bytes(profile.read_bytes().replace(b"    'tools/instrument_scene_units.py',\n", b''))
    (case.project/SCENE).unlink()
    ep.port.export(source_args(case))
    assert ep.port.verify_archive(case.destination)['kind'] == 'source'
    with zipfile.ZipFile(case.destination) as archive:
        manifest = json.loads(archive.read('package-manifest.json'))
        assert SCENE not in archive.namelist()
        assert SCENE not in manifest['provenance']['native_slice_tools']


@pytest.mark.parametrize('current', [False, True])
def test_player_slice_receipts_keep_their_own_scene_dependency(export_case, current):
    # Invented diagnostics/PE bytes exercise the complete archive verifier, not
    # playback qualification. Native/tool hashes come from the real producers.
    case, port = export_case, ep.port
    case.call()
    builder = port.build_helper()
    profile = builder.resource_profile(ROOT)
    roster = port.slice_source_tools((ROOT/'tools/asset_registry.py').read_bytes(),
        (ROOT/'tools/artonelico_resources.py').read_bytes(), (ROOT/CONSUMER).read_bytes() if current else b'',
        lambda name: (ROOT/name).read_bytes())
    tools = {name: port.binding(ROOT/name) for name in roster}
    canonical = {'native/'+name: port.digest(ROOT/'native'/name) for name in port.SLICE_NATIVE_FILES}
    bound = {port.runtime_native_path(Path(name).name): value for name, value in canonical.items()}
    bound.update({name: port.digest(ROOT/'upstream/runtime'/name) for name in port.ADX_SOURCES})
    adapters = {name: (canonical[name] if name.startswith('native/') else tools[name]['sha256'])
                for name in profile.adapter_sources(ROOT) if current or name not in (SCENE, *profile.SCENE_OBSERVER_INPUTS)}
    resource_manifest = builder.resource_manifest_binding(ROOT)
    if not current:
        # Bind an actual old, self-contained profile body. Its generated native
        # resource manifest remains identical; only the Python helper was added.
        old = (ROOT/'tools/resource_profile.py').read_bytes().replace(b"    'tools/instrument_scene_units.py',\n", b'').replace(
            b"    'tools/instrument_battle_pointer_units.py', 'tools/instrument_fastboot_units.py', 'tools/input_source_profiles.py',\n", b'')
        value = {'size': len(old), 'sha256': hashlib.sha256(old).hexdigest()}
        tools['tools/resource_profile.py'] = value
        adapters['tools/resource_profile.py'] = value['sha256']
        resource_manifest['sources']['tools/resource_profile.py'] = value['sha256']
    records, changes = {}, {}
    previous = {'unit.cpp': 'a'*64}
    for mode in ('resource', 'audio'):
        # Historical helper packaging changes no producer seams: both resource
        # receipts retain the actual 27-hook HSE/model roster.
        hook_pcs = port.RESOURCE_CURRENT_HOOK_PCS if mode == 'resource' else map(str, range(37))
        module = adapters if mode == 'resource' else {
            name: value for name, value in canonical.items()
            if name.startswith(('native/at1_native_music.', 'native/at1_audio_'))}
        transform = {'format': 'at1-resource-aot-output-v1' if mode == 'resource' else 'at1-audio-native-block-v8',
            'instrumenter_sha256': tools['tools/instrument_'+mode+'_units.py']['sha256'],
            'adapter_sources': module, 'input': {'elf_sha256': port.RESOURCE_ELF_SHA, 'files': previous},
            'hooks': {pc: 'invented callback' for pc in hook_pcs}, 'files': {'unit.cpp': 'b'*64}}
        data = (json.dumps(transform, sort_keys=True)+'\n').encode()
        receipt = {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
        filename = port.SLICE_RECEIPTS[mode]
        changes['diagnostics/build/'+filename] = data
        records[mode] = {'script': tools['tools/instrument_'+mode+'_units.py'],
                         'receipt': receipt, 'adapter_sources': module}
        previous = {**transform['files'], filename: receipt['sha256']}

    def provenance(manifest):
        p = manifest['provenance']
        p['accepted_elf_sha256'] = port.RESOURCE_ELF_SHA
        p['canonical_native_sources'].update(canonical)
        p['runtime_source']['modified_files'].update(bound)
        p['resource_manifest'] = resource_manifest
        p['native_slice_tools'] = tools
        p['native_slices'] = {'format': 'at1-native-slices-v1', **records,
            'decoder_sources': {name: {'sha256': bound[name]} for name in port.ADX_SOURCES}}

    archived = case.rewrite_archive(changes, provenance)
    assert port.verify_archive(archived)['kind'] == 'player'
    if current:
        # Rehash the full diagnostic chain and its provenance after removing
        # all HSE/model seams. The archive still refuses the resource roster.
        base_pcs = {'00102298', '0010243C', '001037F0', '001AF104', '001AF14C',
                    '00127F08', '00128728', '001B248C', '001B24B0',
                    '003D5BB8', '003D70DC', '003D7158', '003D7178'}
        trimmed_changes, trimmed_records = copy.deepcopy(changes), copy.deepcopy(records)
        for mode in ('resource', 'audio'):
            filename = port.SLICE_RECEIPTS[mode]
            member = 'diagnostics/build/' + filename
            transform = json.loads(trimmed_changes[member])
            if mode == 'resource':
                transform['hooks'] = {pc: value for pc, value in transform['hooks'].items() if pc in base_pcs}
                assert len(transform['hooks']) == 13
            else:
                transform['input']['files'][port.SLICE_RECEIPTS['resource']] = trimmed_records['resource']['receipt']['sha256']
            data = (json.dumps(transform, sort_keys=True)+'\n').encode()
            trimmed_changes[member] = data
            trimmed_records[mode]['receipt'] = {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
        def trimmed_provenance(manifest):
            provenance(manifest)
            manifest['provenance']['native_slices'].update(trimmed_records)
        with pytest.raises(ValueError, match='native slice archive transform receipt mismatch: resource'):
            port.verify_archive(case.rewrite_archive(trimmed_changes, trimmed_provenance))
        def missing(manifest):
            provenance(manifest)
            manifest['provenance']['native_slice_tools'] = copy.deepcopy(tools)
            del manifest['provenance']['native_slice_tools'][SCENE]
        damaged = case.rewrite_archive(changes, missing)
        with pytest.raises(ValueError, match='native slice archive producer binding mismatch'):
            port.verify_archive(damaged)
