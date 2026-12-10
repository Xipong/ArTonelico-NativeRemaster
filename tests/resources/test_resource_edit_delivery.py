"""Real edit/transform/export/verify, with the existing synthetic PE boundary.

Compile the edited profile from admitted raw translator output, including
resource, audio and the authenticated effects and screen transitions.
"""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import json
import os
import re
import shutil
import zipfile

import pytest
import test_package_port as ep
import test_native_resource_manifest as fixture
import edit_native_resources as editor
from test_native_slice_pipeline import export_args, write_zip

ROOT = Path(__file__).resolve().parents[2]
port = ep.port
build = port.build_helper()
EDIT_TOOLS = ('tools/edit_native_resources.py', 'tools/asset_filesystem.py')
DISC_TOOLS = ('tools/at1_iso_root.py', 'tools/native_sources.py')


def digest(data):
    return hashlib.sha256(data).hexdigest()


@pytest.fixture(scope='module')
def edited_delivery(tmp_path_factory):
    raw = os.environ.get('AT1_RAW_GENERATED') or os.environ.get('AT1_GENERATED')
    elf = os.environ.get('AT1_ELF')
    if not raw or not elf or not (Path(raw) / 'at1-raw-ee-translation.json').is_file():
        pytest.skip('admitted private raw translation and ELF not supplied')
    raw, elf = Path(raw), Path(elf)
    work = tmp_path_factory.mktemp('edit-delivery')
    old_env = {key:os.environ.get(key) for key in ('AGENT_RUN_DIR','AGENT_OUT_DIR')}
    os.environ.update(AGENT_RUN_DIR=str(work), AGENT_OUT_DIR=str(work))
    case = ep.ExportTests(); case.setUp()
    try:
        # The exporter fixture provides the synthetic PE and source identity.
        # The resource tools read the original runtime adapter sources directly.
        runtime_sources = ROOT/'upstream/runtime'
        shutil.copytree(runtime_sources, case.project/'upstream/runtime', dirs_exist_ok=True)
        shutil.copytree(runtime_sources, case.runtime, dirs_exist_ok=True)
        for folder in ('assets/cursors', 'licenses/renderer'):
            shutil.copytree(ROOT / folder, case.project / folder, dirs_exist_ok=True)
        case.native_receipt['cursor_assets'] = {name: port.binding(case.project / name)
                                                for name in port.CURSOR_FILES}
        blob, baseline, *_ = fixture.package_fixture(work/'baseline', 2)
        (work/'baseline.at1res').write_bytes(blob)
        (work/'baseline.json').write_text(json.dumps(baseline))
        (work/'replacement.tm2').write_bytes(fixture.tim2(244))
        edited = work/'edited'
        editor.produce(work/'baseline.at1res', work/'baseline.json',
                       case.project/'config/native-resource-profile.json',
                       [(0, work/'replacement.tm2')], edited)
        selection = 'config/native-resource-package.json'
        manifest = 'native/at1_resource_manifest.hpp'
        shutil.copyfile(edited/'native-resource-package.json', case.project/selection)
        shutil.copyfile(edited/'at1_resource_manifest.hpp', case.project/manifest)
        mirror = build.SLICE_NATIVE_SOURCES[manifest]
        if mirror != manifest:
            shutil.copyfile(case.project/manifest, case.runtime/mirror)
        receipt = case.native_receipt
        receipt['canonical_native_sources'][manifest] = port.digest(case.project/manifest)
        receipt['resource_manifest'] = build.resource_manifest_binding(case.project)
        case.rebind_runtime_receipt()
        generated = work/'generated'
        compilation = build.compile_native_sources(raw, elf, case.runtime, project=case.project,
            translator=Path(os.environ['AT1_TRANSLATOR']), entries=Path(os.environ['AT1_ENTRIES']))
        compilation.write(generated)
        path = generated / port.COMPILATION_RECEIPT
        receipt['native_compilation'] = {'path': str(path), **port.binding(path)}
        receipt['generated'] = str(generated)
        receipt['ui_source_profile'] = build.validate_ui_profile_receipt(generated, receipt, case.project)
        case.rebind_runtime_receipt()
        yield case,work/'edited'
    finally:
        case.doCleanups()
        for key,value in old_env.items():
            if value is None:os.environ.pop(key,None)
            else:os.environ[key]=value


@pytest.mark.parametrize('player',[False,True])
def test_edited_resource_actual_delivery_and_helper_negatives(edited_delivery,player):
    case,edited=edited_delivery
    args=export_args(case,player)
    if player:args.native_resources=edited
    payload,manifest=port.prepare(args)
    good=case.root/('edited-player.zip' if player else 'edited-source.zip')
    write_zip(good,payload,manifest)
    assert port.verify_archive(good)['kind']==('player' if player else 'source')
    provenance=manifest['provenance']
    assert provenance['resource_manifest']['package']['format']=='at1-native-resources-edited-v1'
    helpers = (*EDIT_TOOLS, *DISC_TOOLS)
    tool_bindings = {name: port.binding(case.project/name) for name in helpers}
    assert {name: provenance['native_slice_tools'][name] for name in helpers} == tool_bindings
    if player:
        assert provenance['native_resources']['producer']==port.binding(case.project/EDIT_TOOLS[0])
        with zipfile.ZipFile(good) as archive:
            compilation = json.loads(archive.read('diagnostics/build/' + port.COMPILATION_RECEIPT))
        adapters = compilation['stages']['resource']['adapter_sources']
        assert {name: adapters[name] for name in helpers} == {name: pin['sha256'] for name,pin in tool_bindings.items()}
        with zipfile.ZipFile(good) as archive: wrong_files={n:archive.read(n) for n in archive.namelist()}
        wrong=json.loads(wrong_files['package-manifest.json'])
        wrong['provenance']['native_resources']['producer']=port.binding(case.project/'tools/build_native_resources.py')
        wrong_files['package-manifest.json']=json.dumps(wrong).encode()
        wrong_zip=case.root/'edited-wrong-producer.zip'
        with zipfile.ZipFile(wrong_zip,'w',compression=zipfile.ZIP_DEFLATED) as archive:
            for name,content in wrong_files.items():archive.writestr(name,content)
        with pytest.raises(ValueError,match='native resource archive'):
            port.verify_archive(wrong_zip)
    for helper in helpers:
        for mutation in ('missing','drift'):
            with zipfile.ZipFile(good) as archive:files={n:archive.read(n) for n in archive.namelist()}
            m=json.loads(files['package-manifest.json']);p=m['provenance']
            if mutation=='missing':
                del p['native_slice_tools'][helper]
                if not player:del files[helper];del m['files'][helper]
            elif player:
                # Keep transform receipt unchanged: declared source hash must match it.
                p['native_slice_tools'][helper]['sha256']='0'*64
            else:
                files[helper]+=b'\n# controlled rehashed helper drift\n'
                m['files'][helper]={'size':len(files[helper]),'sha256':digest(files[helper])}
            files['package-manifest.json']=json.dumps(m).encode()
            bad=case.root/'edited-bad.zip'
            with zipfile.ZipFile(bad,'w',compression=zipfile.ZIP_DEFLATED) as archive:
                for name,content in files.items():archive.writestr(name,content)
            rejection = 'native (slice|resource archive|compilation source provenance)'
            if not player and helper in port.COMPONENT_TOOLS:
                rejection += '|archive component game-data tool binding mismatch: ' + re.escape(helper) + '$'
            with pytest.raises(ValueError,match=rejection):
                port.verify_archive(bad)


def test_genuine_prior_delivery_keeps_original_format_contract():
    folder=os.environ.get('AT1_EDIT_LEGACY_ARCHIVES')
    if not folder:pytest.skip('genuine prior SOURCE/PLAYER artifacts not supplied')
    for kind in ('source','player'):
        path=Path(folder)/(kind+'-native.zip')
        with zipfile.ZipFile(path) as archive:
            manifest=json.loads(archive.read('package-manifest.json'))
        assert manifest['provenance']['resource_manifest']['package']['format']!='at1-native-resources-edited-v1'
        assert port.verify_archive(path)['kind']==kind
