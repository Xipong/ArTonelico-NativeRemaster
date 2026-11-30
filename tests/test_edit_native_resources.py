"""Explicit edit provenance and bounded publication; no game assets committed."""
import copy
import hashlib
import json
from pathlib import Path
import struct
import sys
from unittest import mock
import pytest
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
import edit_native_resources as edit
import resource_profile as profile
import test_native_resource_manifest as fixture


@pytest.fixture
def baseline(tmp_path):
    blob, receipt, *_ = fixture.package_fixture(tmp_path/'baseline', 2)
    return blob, receipt, profile.load_profile()


def resized(seed=88):
    result = bytearray(fixture.tim2(seed))
    result.extend(b'\0\1\2\3')
    struct.pack_into('<I', result, 16, 56)
    struct.pack_into('<I', result, 24, 8)
    return bytes(result)


def rebind(baseline, replacements):
    return edit.rebind(*baseline, replacements, baseline_receipt_sha256='1'*64,
        profile_sha256='2'*64, producer_sha256='3'*64)


def test_resize_and_second_generation(baseline):
    blob, receipt, p = baseline
    result, evidence, header = rebind(baseline, [(0, resized())])
    assert len(result) == len(blob)+4
    assert evidence['assets'][1]['payload_offset'] == receipt['assets'][1]['payload_offset']+4
    for old, new in zip(receipt['assets'], evidence['assets']):
        for key in ('asset_id', 'source_ordinal', 'original', 'logical', 'sector', 'compressed_size', 'compressed_sha256'):
            assert old[key] == new[key]
    assert header == profile.manifest_header(evidence, p).encode()
    edit.validate_baseline(result, evidence, p)
    result2, evidence2, _ = rebind((result,evidence,p), [(1, fixture.tim2(99))])
    edit.validate_baseline(result2, evidence2, p)
    assert evidence2['edit_provenance']['baseline_blob_sha256'] == edit.digest(result)
    assert receipt['format'] == 'at1-native-resources-v1'


@pytest.mark.parametrize('pairs', [[], [(9,b'x')], [(True,b'x')], [(0,fixture.tim2(4)),(0,fixture.tim2(5))], [(0,b'broken')]])
def test_replacement_refusals(baseline, pairs):
    with pytest.raises(ValueError): rebind(baseline,pairs)


@pytest.mark.parametrize('mutation', ['sha','header','row','payload','source','missing-history','wrong-history'])
def test_inconsistent_baseline(baseline,mutation):
    blob, receipt, p = baseline
    if mutation in ('missing-history','wrong-history'):
        blob,receipt,_=rebind(baseline,[(0,resized())])
        if mutation=='missing-history':del receipt['edit_provenance']
        else:receipt['edit_provenance']['changes'][0]['after_sha256']='f'*64
    elif mutation=='sha':receipt['blob_sha256']='f'*64
    elif mutation=='source':receipt['assets'][0]['sector']+=1
    else:
        data=bytearray(blob)
        index={'header':112,'row':128+216,'payload':receipt['assets'][0]['payload_offset']+64}[mutation]
        data[index]^=1;blob=bytes(data);receipt['blob_sha256']=edit.digest(blob)
    with pytest.raises(ValueError):rebind((blob,receipt,p),[(0,resized())])


def test_atomic_producer_no_overwrite_and_repeated_edit(baseline,tmp_path):
    blob,receipt,p=baseline
    source=tmp_path/'source.at1res';source.write_bytes(blob)
    rec=tmp_path/'receipt.json';rec.write_bytes(edit.json_bytes(receipt))
    prof=tmp_path/'profile.json';prof.write_bytes(edit.json_bytes(p))
    replacement=tmp_path/'replacement.tm2';replacement.write_bytes(resized())
    destination=tmp_path/'edited'
    result=edit.produce(source,rec,prof,[(0,replacement)],destination)
    assert source.read_bytes()==blob and rec.read_bytes()==edit.json_bytes(receipt)
    assert (destination/'at1_resource_manifest.hpp').read_bytes()==profile.manifest_header(result,p).encode()
    edit.validate_baseline((destination/'fonts.at1res').read_bytes(),result,p)
    with pytest.raises(FileExistsError):edit.produce(source,rec,prof,[(0,replacement)],destination)
    replacement.write_bytes(fixture.tim2(23))
    edit.produce(destination/'fonts.at1res',destination/'native-resource-package.json',prof,[(1,replacement)],tmp_path/'edited-again')
    with mock.patch.object(edit,'write_new',side_effect=OSError('controlled write failure')):
        with pytest.raises(OSError):edit.produce(source,rec,prof,[(0,replacement)],tmp_path/'failed')
    assert not (tmp_path/'failed').exists()
    assert source.read_bytes()==blob


def test_original_receipts_do_not_admit_edit_metadata(baseline):
    _, receipt,p=baseline
    receipt['edit_provenance']={}
    with pytest.raises(ValueError):profile.package_binding(receipt,p)


def test_player_producer_distinction(baseline):
    import package_port
    _,receipt,_=baseline
    assert package_port.resource_producer_tool(receipt)=='tools/build_native_resources.py'
    _,edited,_=rebind(baseline,[(1,resized())])
    assert package_port.resource_producer_tool(edited)=='tools/edit_native_resources.py'
    assert set(package_port.edited_resource_tools(edited))==set(profile.EDIT_INPUTS)


@pytest.mark.parametrize('directory_input',[False,True,'recovered-default'])
def test_producer_generated_header_actual_session(baseline,tmp_path,directory_input):
    import os,shlex,shutil,subprocess
    import resource_directory
    blob,receipt,p=baseline
    source=tmp_path/'baseline.at1res'
    rec=tmp_path/'baseline.json'
    prof=tmp_path/'profile.json';prof.write_bytes(edit.json_bytes(p))
    replacement=tmp_path/'new.tm2'
    if directory_input=='recovered-default':
        blob=(ROOT/'game-data/fonts.at1res').read_bytes()
        source.write_bytes(blob)
        prof.write_bytes((ROOT/'config/native-resource-profile.json').read_bytes())
        recovered=edit.recover_to_directory(source,ROOT/'game-data/boot.elf',prof,tmp_path/'recovered')
        rec=tmp_path/'recovered/recovered-baseline.json'
        receipt=recovered['package']
        row=receipt['assets'][-1]
        payload=bytearray(blob[row['payload_offset']:row['payload_offset']+row['decoded_size']])
        picture=edit.inspect_tim2(payload)['pictures'][0]
        image_start=picture['offset']+struct.unpack_from('<H',payload,picture['offset']+12)[0]
        payload[image_start]^=1
        replacement.write_bytes(payload)
    else:
        source.write_bytes(blob);rec.write_bytes(edit.json_bytes(receipt))
        replacement.write_bytes(resized())
    ordinal=receipt['asset_count']-1
    produced=tmp_path/'produced'
    if directory_input:
        workspace=tmp_path/'editable'
        resource_directory.export(source,workspace,edit.digest(blob))
        (workspace/f'{ordinal:08d}.bin').write_bytes(replacement.read_bytes())
        evidence=edit.produce(source,rec,prof,[],produced,from_directory=workspace)
        assert (workspace/f'{ordinal:08d}.bin').read_bytes()==replacement.read_bytes()
        assert source.read_bytes()==blob
    else:
        evidence=edit.produce(source,rec,prof,[(ordinal,replacement)],produced)
    native=tmp_path/'native';shutil.copytree(ROOT/'native',native)
    shutil.copyfile(produced/'at1_resource_manifest.hpp',native/'at1_resource_manifest.hpp')
    # Compile the real generated header, not a separately reconstructed new binding.
    current=(produced/'fonts.at1res').read_bytes()
    one, one_receipt, *_ = fixture.package_fixture(tmp_path/'one-source',1)
    (tmp_path/'one.at1res').write_bytes(one)
    (tmp_path/'two.at1res').write_bytes(blob)
    (tmp_path/'edited-rebound.at1res').write_bytes(current)
    (tmp_path/'old-binding-refusal.at1res').write_bytes(current)
    for name,data in (('one',one),('two',blob),('edited-rebound',current)):
        resource_directory.export(tmp_path/(name+'.at1res'),tmp_path/(name+'.at1res.directory'),edit.digest(data))
    strings=','.join(json.dumps(receipt[k]) for k in ('elf_sha256','blob_sha256','pack_sha256'))
    ints=','.join(str(receipt[k])+'u' for k in ('blob_bytes','asset_count','root_ordinal','root_sector','root_size','inner_elf_offset'))
    old='{'+strings+','+ints+'}'
    one_binding='{'+','.join(json.dumps(one_receipt[k]) for k in ('elf_sha256','blob_sha256','pack_sha256'))+','+','.join(str(one_receipt[k])+'u' for k in ('blob_bytes','asset_count','root_ordinal','root_sector','root_size','inner_elf_offset'))+'}'
    (tmp_path/'resource_manifest_cases.hpp').write_text('static const PackageCase cases[] = {\n'
        '{"one","one.at1res",'+one_binding+',true},\n'
        '{"two","two.at1res",'+old+',true},\n'
        '{"edited-rebound","edited-rebound.at1res",kResourcePackage,true},\n'
        '{"old-binding-refusal","old-binding-refusal.at1res",'+old+',false}\n};\n')
    compiler=shlex.split(os.environ.get('CXX','g++'))
    if not compiler or not shutil.which(compiler[0]):pytest.skip('C++20 compiler unavailable')
    flags=['-std=c++20','-O1','-g','-Wall','-Wextra','-Werror']
    if os.environ.get('AT1_RESOURCE_SANITIZE')=='1':flags+=['-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie']
    exe=tmp_path/'session'
    subprocess.run([*compiler,*flags,'-I'+str(tmp_path),'-I'+str(native),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/native_resource_manifest_cpu.cpp'),str(native/'at1_native_resources.cpp'), str(native/'at1_resource_package.cpp'), str(native/'at1_resource_file.cpp'),'-o',str(exe)],check=True,capture_output=True,text=True,timeout=180)
    for mode in ('packages','sessions','directories'):
        result=subprocess.run([str(exe),mode,str(tmp_path)],check=True,capture_output=True,text=True,timeout=60)
        assert 'NATIVE_RESOURCE_MANIFEST PASS mode='+mode in result.stdout
    assert evidence['edit_provenance']['changes'][0]['after_bytes']==len(replacement.read_bytes())


def test_selected_build_and_source_delivery(baseline,tmp_path):
    import shutil
    import package_port
    from native_header_delivery import source_export
    _,evidence,header=rebind(baseline,[(0,resized())])
    # Bind the edited package in an actual relocated SOURCE export. Selecting
    # only today's adapter directories hides missing transitive dependencies.
    project=tmp_path/'project'
    shutil.copytree(source_export(),project)
    evidence['resource_profile_sha256']=edit.digest((project/'config/native-resource-profile.json').read_bytes())
    (project/'config/native-resource-package.json').write_bytes(edit.json_bytes(evidence))
    (project/'native/at1_resource_manifest.hpp').write_bytes(header)
    assert profile.selected_package(project)==evidence
    pins=profile.adapter_sources(project)
    for path in profile.EDIT_INPUTS:
        assert pins[path]==edit.digest((project/path).read_bytes())
    payload=package_port.Payload();package_port.add_project_sources(payload,project)
    for path in profile.EDIT_INPUTS:
        assert payload.inventory[path]['sha256']==pins[path]
    # Actual selected-build validation is mandatory, not only a generated-header test.
    broken=copy.deepcopy(evidence);del broken['edit_provenance']
    (project/'config/native-resource-package.json').write_bytes(edit.json_bytes(broken))
    with pytest.raises(ValueError):profile.adapter_sources(project)
    (project/'config/native-resource-package.json').write_bytes(edit.json_bytes(evidence))
    for path in profile.EDIT_INPUTS:
        file=project/path;original=file.read_bytes();file.unlink()
        with pytest.raises(FileNotFoundError):profile.adapter_sources(project)
        file.write_bytes(original+b'\n# controlled source drift\n')
        assert profile.adapter_sources(project)[path]!=pins[path]
        file.write_bytes(original)


def test_bad_inputs_leave_no_destination(baseline,tmp_path):
    blob,receipt,p=baseline
    src=tmp_path/'source';src.write_bytes(blob)
    rec=tmp_path/'receipt';rec.write_bytes(edit.json_bytes(receipt))
    prof=tmp_path/'profile';prof.write_bytes(edit.json_bytes(p))
    replacement=tmp_path/'replacement';replacement.write_bytes(resized())
    alias=tmp_path/'alias';alias.symlink_to(replacement)
    for choices in ([(0,alias)], [(3,tmp_path/'missing')], [(0,replacement),(0,tmp_path/'missing')]):
        with pytest.raises((ValueError,OSError)):
            edit.produce(src,rec,prof,choices,tmp_path/'output')
        assert not (tmp_path/'output').exists()
        assert not list(tmp_path.glob('.at1-edit-*'))
    # A digest-consistent baseline still cannot lie about its source coordinates.
    receipt['assets'][0]['compressed_sha256']='f'*64
    rec.write_bytes(edit.json_bytes(receipt))
    with pytest.raises(ValueError,match='index/receipt'):
        edit.produce(src,rec,prof,[(0,replacement)],tmp_path/'output')
    assert src.read_bytes()==blob and not (tmp_path/'output').exists()


def test_profile_provenance_and_original_format_stay_distinct(baseline):
    _,original,p=baseline
    _,edited,_=rebind(baseline,[(0,resized())])
    for change in ('missing','extra','old-format','duplicate','wrong-size'):
        receipt=copy.deepcopy(edited)
        if change=='missing':del receipt['edit_provenance']
        elif change=='extra':receipt['edit_provenance']['authority']='trusted'
        elif change=='old-format':receipt['format']=original['format']
        elif change=='duplicate':receipt['edit_provenance']['changes']*=2
        else:receipt['edit_provenance']['changes'][0]['after_bytes']+=1
        with pytest.raises(ValueError):profile.package_binding(receipt,p)
    assert profile.package_binding(original,p)==2


@pytest.fixture
def editable_directory(baseline,tmp_path):
    import resource_directory
    blob,receipt,p=baseline
    source=tmp_path/'baseline.at1res';source.write_bytes(blob)
    record=tmp_path/'receipt.json';record.write_bytes(edit.json_bytes(receipt))
    prof=tmp_path/'profile.json';prof.write_bytes(edit.json_bytes(p))
    directory=tmp_path/'editable'
    resource_directory.export(source,directory,edit.digest(blob))
    return source,record,prof,directory


@pytest.mark.parametrize('failure',['unchanged','missing-index','index-drift','index-extra','missing-payload',
    'short-payload','invalid-payload','symlink-payload','symlink-root'])
def test_directory_input_refuses_before_publication(editable_directory,tmp_path,failure):
    source,record,prof,directory=editable_directory
    original=source.read_bytes()
    if failure=='missing-index':(directory/'index.at1res').unlink()
    elif failure=='index-drift':
        data=bytearray((directory/'index.at1res').read_bytes());data[128]^=1
        (directory/'index.at1res').write_bytes(data)
    elif failure=='index-extra':
        with (directory/'index.at1res').open('ab') as stream:stream.write(b'x')
    elif failure=='missing-payload':(directory/'00000001.bin').unlink()
    elif failure=='short-payload':(directory/'00000001.bin').write_bytes(b'TIM2')
    elif failure=='invalid-payload':(directory/'00000001.bin').write_bytes(b'?'*72)
    elif failure=='symlink-payload':
        (directory/'00000001.bin').unlink();(directory/'00000001.bin').symlink_to(directory/'00000000.bin')
    elif failure=='symlink-root':
        alias=tmp_path/'alias';alias.symlink_to(directory,target_is_directory=True);directory=alias
    with pytest.raises((ValueError,OSError)):
        edit.produce(source,record,prof,[],tmp_path/'output',from_directory=directory)
    assert not (tmp_path/'output').exists() and not list(tmp_path.glob('.at1-edit-*'))
    assert source.read_bytes()==original


def test_directory_cli_and_existing_api_capture_same_changes(editable_directory,tmp_path):
    source,record,prof,directory=editable_directory
    replacement=directory/'00000001.bin';replacement.write_bytes(resized())
    # Unknown entries are ignored without opening, like the runtime directory reader.
    (directory/'unrelated-note').symlink_to(tmp_path/'missing')
    result=edit.main(['--blob',str(source),'--receipt',str(record),'--profile',str(prof),
                     '--from-directory',str(directory),'--output',str(tmp_path/'directory-output')])
    assert result==0
    edit.produce(source,record,prof,[(1,replacement)],tmp_path/'explicit-output')
    for name in ('fonts.at1res','native-resource-package.json','at1_resource_manifest.hpp'):
        assert (tmp_path/'directory-output'/name).read_bytes()==(tmp_path/'explicit-output'/name).read_bytes()
    with pytest.raises(FileExistsError):
        edit.produce(source,record,prof,[],tmp_path/'directory-output',from_directory=directory)
    with pytest.raises(ValueError,match='not both'):
        edit.produce(source,record,prof,[(1,replacement)],tmp_path/'bad',from_directory=directory)
    with pytest.raises(SystemExit):
        edit.main(['--blob',str(source),'--receipt',str(record),'--profile',str(prof),
                   '--from-directory',str(directory),'--replace','1='+str(replacement),'--output',str(tmp_path/'bad')])
    assert not (tmp_path/'bad').exists()


def test_directory_capture_pins_root_and_returns_owned_bytes(editable_directory,tmp_path,monkeypatch):
    source,record,prof,directory=editable_directory
    receipt=json.loads(record.read_bytes());blob=source.read_bytes()
    (directory/'00000001.bin').write_bytes(resized())
    original=edit.regular_at; moved=tmp_path/'moved'; switched=False
    def replace_root(fd,name):
        nonlocal switched
        if name=='index.at1res' and not switched:
            directory.rename(moved);directory.mkdir();switched=True
        return original(fd,name)
    monkeypatch.setattr(edit,'regular_at',replace_root)
    pairs=edit.directory_replacements(directory,blob,receipt)
    assert pairs==[(1,resized())]
    (moved/'00000001.bin').write_bytes(b'changed after capture')
    assert pairs==[(1,resized())]


@pytest.mark.parametrize('bound',['asset','package'])
def test_directory_payload_and_aggregate_bounds(editable_directory,tmp_path,monkeypatch,bound):
    source,record,prof,directory=editable_directory
    (directory/'00000001.bin').write_bytes(resized())
    if bound=='asset':monkeypatch.setattr(profile,'MAX_ASSET_BYTES',71)
    else:monkeypatch.setattr(profile,'MAX_PACKAGE_BYTES',len(source.read_bytes())+3)
    with pytest.raises(ValueError):
        edit.produce(source,record,prof,[],tmp_path/'output',from_directory=directory)
    assert not (tmp_path/'output').exists()


@pytest.fixture
def shipped_default():
    return ((ROOT/'game-data/fonts.at1res').read_bytes(),
            (ROOT/'game-data/boot.elf').read_bytes(),
            (ROOT/'config/native-resource-profile.json').read_bytes())


def test_default_recovery_explicit_evidence_and_only_edit_consumer(shipped_default,tmp_path):
    blob,elf,raw_profile=shipped_default
    result=edit.recover_default(blob,elf,raw_profile)
    assert result['format']==edit.RECOVERED_FORMAT
    assert result['evidence']['rpk_read'] is False
    assert result['evidence']['decompression_performed'] is False
    assert result['evidence']['compressed_hashes']=='inherited-from-pinned-default-blob'
    assert len(result['package']['assets'])==9
    assert edit.recovered_baseline(result,blob,raw_profile)==result['package']
    with pytest.raises(ValueError):profile.manifest_header(result,json.loads(raw_profile))
    (tmp_path/'config').mkdir();(tmp_path/'config/native-resource-profile.json').write_bytes(raw_profile)
    (tmp_path/'config/native-resource-package.json').write_bytes(edit.json_bytes(result))
    with pytest.raises(ValueError):profile.selected_package(tmp_path)
    for change in ('source','evidence','bool','extra'):
        bad=copy.deepcopy(result)
        if change=='source':bad['package']['assets'][0]['source_ordinal']=10
        elif change=='evidence':bad['evidence']['decompression_performed']=True
        elif change=='bool':bad['evidence']['rpk_read']=0
        else:bad['evidence']['authority']='trusted'
        with pytest.raises(ValueError):edit.recovered_baseline(bad,blob,raw_profile)


@pytest.mark.parametrize('change',['blob','elf','profile','rehashed-profile','selected'])
def test_recovery_refuses_nondefault_or_redefined_inputs(shipped_default,baseline,change):
    blob,elf,raw_profile=shipped_default
    if change=='blob':blob=blob[:-1]+bytes([blob[-1]^1])
    elif change=='elf':elf=elf[:-1]+bytes([elf[-1]^1])
    elif change=='profile':raw_profile+=b' '
    elif change=='rehashed-profile':
        blob=blob[:-1]+bytes([blob[-1]^1]);p=json.loads(raw_profile)
        p['default_package']['blob_sha256']=edit.digest(blob);raw_profile=edit.json_bytes(p)
    else:blob=baseline[0]
    with pytest.raises(ValueError):edit.recover_default(blob,elf,raw_profile)


def test_recovery_cli_nooverwrite_and_source_unchanged(shipped_default,tmp_path):
    blob,elf,raw_profile=shipped_default
    src=tmp_path/'fonts.at1res';src.write_bytes(blob)
    boot=tmp_path/'boot.elf';boot.write_bytes(elf)
    prof=tmp_path/'profile.json';prof.write_bytes(raw_profile)
    args=['--blob',str(src),'--profile',str(prof),'--recover-default-elf',str(boot),'--output',str(tmp_path/'recovery')]
    assert edit.main(args)==0
    assert set(p.name for p in (tmp_path/'recovery').iterdir())=={'recovered-baseline.json'}
    assert src.read_bytes()==blob and boot.read_bytes()==elf and prof.read_bytes()==raw_profile
    with pytest.raises(SystemExit):edit.main(args)
    with pytest.raises(SystemExit):edit.main([*args,'--replace','0=x'])
    with pytest.raises(SystemExit):edit.main([*args,'--receipt','wrong'])
    assert not any(p.name.endswith('.at1res') for p in (tmp_path/'recovery').iterdir())
