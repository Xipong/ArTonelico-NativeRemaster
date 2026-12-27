"""Explicit edit provenance and bounded publication; no game assets committed."""
import copy
import json
from pathlib import Path
import subprocess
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


@pytest.mark.parametrize('mutation', ['sha','header','row','payload','source','missing-history','wrong-history'])
def test_editor_refuses_inconsistent_baseline(baseline, tmp_path, mutation):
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
    source, evidence, profile_file = tmp_path / 'fonts.at1res', tmp_path / 'receipt.json', tmp_path / 'profile.json'
    source.write_bytes(blob)
    evidence.write_text(json.dumps(receipt))
    profile_file.write_text(json.dumps(p))
    replacement = tmp_path / 'edited.tm2'
    replacement.write_bytes(resized())
    output = tmp_path / 'result'
    command = [sys.executable, edit.__file__, '--blob', source, '--receipt', evidence,
               '--profile', profile_file, '--replace', f'0={replacement}', '--output', output]
    result = subprocess.run(command, capture_output=True, text=True, timeout=30)
    assert result.returncode == 1 and result.stderr.strip() and 'Traceback' not in result.stderr
    assert not output.exists() and source.read_bytes() == blob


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


@pytest.mark.parametrize('use_default',[False, True])
def test_producer_generated_header_actual_session(baseline,tmp_path,use_default):
    import os,shlex,shutil
    blob,receipt,p=baseline
    source=tmp_path/'baseline.at1res'
    rec=tmp_path/'baseline.json'
    prof=tmp_path/'profile.json';prof.write_bytes(edit.json_bytes(p))
    replacement=tmp_path/'new.tm2'
    if use_default:
        blob=(ROOT/'game-data/fonts.at1res').read_bytes()
        source.write_bytes(blob)
        prof.write_bytes((ROOT/'config/native-resource-profile.json').read_bytes())
        rec=None
        receipt=p['default_package']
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
    evidence=edit.produce(source,rec,prof,[(ordinal,replacement)],produced,
                          default_elf=ROOT/'game-data/boot.elf' if use_default else None)
    assert source.read_bytes()==blob
    native=tmp_path/'native';shutil.copytree(ROOT/'native',native)
    includes = (Path('upstream/runtime/runtime/include'), Path('upstream/runtime/core/runtime/include'))
    for include in includes:
        shutil.copytree(ROOT/include, tmp_path/include)
    shutil.copyfile(produced/'at1_resource_manifest.hpp',native/'at1_resource_manifest.hpp')
    # Compile the real generated header, not a separately reconstructed new binding.
    current=(produced/'fonts.at1res').read_bytes()
    one, one_receipt, *_ = fixture.package_fixture(tmp_path/'one-source',1)
    (tmp_path/'one.at1res').write_bytes(one)
    (tmp_path/'two.at1res').write_bytes(blob)
    (tmp_path/'edited-rebound.at1res').write_bytes(current)
    (tmp_path/'old-binding-refusal.at1res').write_bytes(current)
    strings=','.join(json.dumps(receipt[k]) for k in ('elf_sha256','blob_sha256','pack_sha256'))
    ints=','.join(str(receipt[k])+'u' for k in ('blob_bytes','asset_count','root_ordinal','root_sector','root_size','inner_elf_offset'))
    old='{'+strings+','+ints+','+json.dumps(receipt['root_name'])+'}'
    one_binding='{'+','.join(json.dumps(one_receipt[k]) for k in ('elf_sha256','blob_sha256','pack_sha256'))+','+','.join(str(one_receipt[k])+'u' for k in ('blob_bytes','asset_count','root_ordinal','root_sector','root_size','inner_elf_offset'))+','+json.dumps(one_receipt['root_name'])+'}'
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
    subprocess.run([*compiler,*flags,'-I'+str(tmp_path),'-I'+str(native),*('-I'+str(tmp_path/path) for path in includes),str(ROOT/'tests/native_resource_manifest_cpu.cpp'),str(native/'at1_native_resources.cpp'), str(native/'at1_resource_package.cpp'), str(native/'at1_resource_file.cpp'),'-o',str(exe)],check=True,capture_output=True,text=True,timeout=180)
    for mode in ('packages','sessions'):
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


@pytest.fixture
def shipped_default():
    return ((ROOT/'game-data/fonts.at1res').read_bytes(),
            (ROOT/'game-data/boot.elf').read_bytes(),
            (ROOT/'config/native-resource-profile.json').read_bytes())


@pytest.mark.parametrize('change',['blob','elf','profile','rehashed-profile','selected'])
def test_default_edit_refuses_nondefault_or_redefined_inputs(shipped_default, baseline, tmp_path, change):
    blob,elf,raw_profile=shipped_default
    if change=='blob':blob=blob[:-1]+bytes([blob[-1]^1])
    elif change=='elf':elf=elf[:-1]+bytes([elf[-1]^1])
    elif change=='profile':raw_profile+=b' '
    elif change=='rehashed-profile':
        blob=blob[:-1]+bytes([blob[-1]^1]);p=json.loads(raw_profile)
        p['default_package']['blob_sha256']=edit.digest(blob);raw_profile=edit.json_bytes(p)
    else:blob=baseline[0]
    source, boot, settings = tmp_path / 'resources', tmp_path / 'boot.elf', tmp_path / 'profile.json'
    replacement=tmp_path/'replacement.tm2'
    replacement.write_bytes(resized())
    source.write_bytes(blob)
    boot.write_bytes(elf)
    settings.write_bytes(raw_profile)
    output = tmp_path / 'edited'
    result = subprocess.run([sys.executable, edit.__file__, '--blob', source, '--profile', settings,
                             '--default-elf', boot, '--replace', '0='+str(replacement), '--output', output],
                            capture_output=True, text=True, timeout=30)
    assert result.returncode == 1 and result.stderr.strip() and 'Traceback' not in result.stderr
    assert not output.exists() and source.read_bytes() == blob


def test_reject_older_resource_receipts(baseline, tmp_path):
    blob, original, profile_data = baseline
    for old in (dict(original, format='at1-native-font-resources-v1'),
                dict(format='at1-native-resource-recovered-baseline-v1', package=original),
                {k:v for k,v in original.items() if k != 'assets'}):
        with pytest.raises(ValueError):
            edit.validate_baseline(blob, old, profile_data)


def test_default_edit_cli_nooverwrite_and_source_unchanged(shipped_default,tmp_path):
    blob,elf,raw_profile=shipped_default
    src=tmp_path/'fonts.at1res';src.write_bytes(blob)
    boot=tmp_path/'boot.elf';boot.write_bytes(elf)
    prof=tmp_path/'profile.json';prof.write_bytes(raw_profile)
    replacement=tmp_path/'replacement.tm2';replacement.write_bytes(resized())
    output=tmp_path/'edited'
    args=['--blob',str(src),'--profile',str(prof),'--default-elf',str(boot),
          '--output',str(output),'--replace','0='+str(replacement)]
    assert edit.main(args)==0
    assert {p.name for p in output.iterdir()}=={'native-resource-package.json','fonts.at1res','at1_resource_manifest.hpp'}
    assert src.read_bytes()==blob and boot.read_bytes()==elf and prof.read_bytes()==raw_profile
    with pytest.raises(SystemExit):edit.main(args)
    with pytest.raises(SystemExit):edit.main([*args,'--receipt','wrong'])
