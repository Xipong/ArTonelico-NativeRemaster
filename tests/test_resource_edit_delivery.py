"""Real edit/transform/export/verify, with the existing synthetic PE boundary.

Only resource->audio are rerun from a supplied, previously qualified name stage.
No translation, native compilation, game run, or claim of a rebuilt PLAYER.
"""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import zipfile

import pytest
import test_package_port as ep
import test_native_resource_manifest as fixture
from test_native_slice_pipeline import export_args, write_zip

ROOT = Path(__file__).resolve().parents[1]
port = ep.port
build = port.build_helper()
EDIT_TOOLS = ('tools/edit_native_resources.py', 'tools/asset_filesystem.py')
DISC_TOOLS = ('tools/at1_pak.py', 'tools/at1_iso_root.py')


def digest(data):
    return hashlib.sha256(data).hexdigest()


@pytest.fixture(scope='module')
def edited_delivery(tmp_path_factory):
    predecessor = os.environ.get('AT1_EDIT_NAME_STAGE')
    elf = os.environ.get('AT1_ELF')
    if not predecessor or not elf:
        pytest.skip('qualified private name stage and ELF not supplied')
    predecessor, elf = Path(predecessor), Path(elf)
    record = json.loads((predecessor/'at1-name-instrumentation.json').read_text())
    assert record['format'] == 'at1-name-unit-output-v1'
    assert record['input']['elf_sha256'] == digest(elf.read_bytes()) == port.RESOURCE_ELF_SHA
    for name, expected in record['files'].items():
        assert digest((predecessor/name).read_bytes()) == expected, name
    work = tmp_path_factory.mktemp('edit-delivery')
    old_env = {key:os.environ.get(key) for key in ('AGENT_RUN_DIR','AGENT_OUT_DIR')}
    os.environ.update(AGENT_RUN_DIR=str(work), AGENT_OUT_DIR=str(work))
    case = ep.ExportTests(); case.setUp()
    try:
        producer = work/'producer'
        for name in ('tools','native','config'):
            shutil.copytree(ROOT/name,producer/name,ignore=shutil.ignore_patterns('__pycache__'))
        # Authored synthetic TIM2/LZR source, not any original game asset.
        blob, baseline, *_ = fixture.package_fixture(work/'baseline',2)
        (work/'baseline.at1res').write_bytes(blob)
        (work/'baseline.json').write_text(json.dumps(baseline))
        (work/'replacement.tm2').write_bytes(fixture.tim2(244))
        script = work/'produce.py'
        script.write_text('''import sys,json
from pathlib import Path
p,w,source,elf=map(Path,sys.argv[1:]);sys.path.insert(0,str(p/'tools'))
import edit_native_resources as edit
import instrument_resource_units as resource
import instrument_audio_units as audio
out=w/'edited'
evidence=edit.produce(w/'baseline.at1res',w/'baseline.json',p/'config/native-resource-profile.json',[(0,w/'replacement.tm2')],out)
(p/'config/native-resource-package.json').write_bytes((out/'native-resource-package.json').read_bytes())
(p/'native/at1_resource_manifest.hpp').write_bytes((out/'at1_resource_manifest.hpp').read_bytes())
resource.instrument(source,w/'resource',elf)
audio.instrument(w/'resource',w/'audio',elf,audio.snapshot(w/'resource',elf))
''')
        result = subprocess.run([sys.executable,str(script),str(producer),str(work),str(predecessor),str(elf)],capture_output=True,text=True,timeout=120)
        assert result.returncode == 0,result.stdout+result.stderr
        native_files=(*port.SLICE_NATIVE_FILES,*port.SYSTEM_NATIVE_FILES,*port.TEXTURE_LABEL_NATIVE_FILES)
        for name in native_files:
            data=(producer/'native'/name).read_bytes()
            ep.put(case.project,'native/'+name,data)
            ep.put(case.runtime,port.runtime_native_path(name),data)
        # Full source closure is obtained from the actual current producer.
        slice_tools=port.slice_source_tools((producer/'tools/asset_registry.py').read_bytes(),
            (producer/'tools/artonelico_resources.py').read_bytes(),(producer/'tools/instrument_resource_units.py').read_bytes(),
            lambda name:(producer/name).read_bytes())
        for name in (*slice_tools,*build.texture_label_source_files(producer),*EDIT_TOOLS,
                     'config/native-resource-package.json','tools/input_source_profiles.py'):
            ep.put(case.project,name,(producer/name).read_bytes())
        for name in (*port.ADX_SOURCES,'host/main.cpp','host/music_capture_file.hpp','runtime/src/system.cpp','CMakeLists.txt'):
            ep.put(case.runtime,name,(ROOT/'upstream/runtime'/name).read_bytes())
        case.runtime_identity=case.bind_source(case.runtime,'runtime-text-binding')
        native={'elf_sha256':port.RESOURCE_ELF_SHA,'generated':str(work/'audio'),
                'resource_manifest':build.resource_manifest_binding(case.project),
                'canonical_native_sources':{n:build.digest(case.project/n) for n in build.SLICE_NATIVE_SOURCES}}
        for mode,prior in (('resource',predecessor),('audio',work/'resource')):
            native[mode+'_hooks']={'script':build.file_binding(case.project/('tools/instrument_'+mode+'_units.py')),
                # The supplied AOT header closure is read from the real checkout;
                # ExportTests models native compilation/runtime packaging separately.
                'raw_inputs':build.game_inputs(prior,ROOT/'upstream/runtime'),
                'receipt':build.file_binding(work/'audio'/build.SLICE_RECEIPTS[mode])}
        native['native_slices']=build.validate_slice_receipts(work/'audio',case.runtime,native,case.project)
        case.native_receipt.update({k:native[k] for k in ('resource_hooks','audio_hooks','native_slices','generated','elf_sha256','resource_manifest')})
        case.native_receipt.setdefault('canonical_native_sources',{}).update({'native/'+n:port.digest(case.project/('native/'+n)) for n in native_files})
        case.native_receipt.update(runtime_source=case.runtime_identity,runtime_revision=case.runtime_identity['revision'])
        case.native_receipt['build_driver']={'path':str(case.project/'tools/build_windows.py'),**port.binding(case.project/'tools/build_windows.py')}
        case.native_receipt['text_hooks']['script']={'path':str(case.project/'tools/instrument_text_units.py'),**port.binding(case.project/'tools/instrument_text_units.py')}
        ep.json_put(case.nb,'build-receipt.json',case.native_receipt)
        launcher=json.loads((case.lb/'launcher-build.json').read_text());launcher['accepted_elf_sha256']=port.RESOURCE_ELF_SHA
        ep.json_put(case.lb,'launcher-build.json',launcher)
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
    assert set(EDIT_TOOLS)<=provenance['native_slice_tools'].keys()
    if player:
        assert provenance['native_resources']['producer']==port.binding(case.project/EDIT_TOOLS[0])
        assert set(EDIT_TOOLS)<=provenance['native_slices']['resource']['adapter_sources'].keys()
        with zipfile.ZipFile(good) as archive: wrong_files={n:archive.read(n) for n in archive.namelist()}
        wrong=json.loads(wrong_files['package-manifest.json'])
        wrong['provenance']['native_resources']['producer']=port.binding(case.project/'tools/build_native_resources.py')
        wrong_files['package-manifest.json']=json.dumps(wrong).encode()
        wrong_zip=case.root/'edited-wrong-producer.zip'
        with zipfile.ZipFile(wrong_zip,'w',compression=zipfile.ZIP_DEFLATED) as archive:
            for name,content in wrong_files.items():archive.writestr(name,content)
        with pytest.raises(ValueError,match='native resource archive'):
            port.verify_archive(wrong_zip)
    for helper in (*EDIT_TOOLS, *DISC_TOOLS):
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
            with pytest.raises(ValueError,match='native (slice|resource archive)'):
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
