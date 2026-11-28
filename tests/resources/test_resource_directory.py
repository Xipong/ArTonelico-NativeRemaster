"""Synthetic native-directory transport and atomic publication checks."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import json
import struct

import pytest
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'tools'))
import resource_directory as directory
from test_native_resource_manifest import package_fixture

@pytest.fixture
def package(tmp_path):
    blob=package_fixture(tmp_path/'fixture',2)[0]
    path=tmp_path/'input.at1res';path.write_bytes(blob)
    return path,blob,hashlib.sha256(blob).hexdigest()


def test_roundtrip_is_exact_transport_not_new_authority(package,tmp_path):
    path,blob,digest=package;out=tmp_path/'game-data'/'fonts.at1res';out.parent.mkdir()
    report=directory.export(path,out,digest)
    assert report['runtime_admission']=='compiled PackageBinding still required'
    files=sorted(out.iterdir(),key=lambda p: (p.name!='index.at1res',p.name))
    assert [p.name for p in files]==['index.at1res','00000000.bin','00000001.bin']
    assert b''.join(p.read_bytes() for p in files)==blob
    assert path.read_bytes()==blob
    with pytest.raises(FileExistsError):directory.export(path,out,digest)


@pytest.mark.parametrize('kind',['bad-digest','count','index','offset','ordinal','payload','trailing'])
def test_transport_refuses_bad_bounds_before_destination(package,tmp_path,kind):
    path,blob,digest=package;data=bytearray(blob)
    if kind=='count':struct.pack_into('<I',data,12,65537)
    elif kind=='index':struct.pack_into('<I',data,24,129)
    elif kind=='offset':struct.pack_into('<I',data,128+144,len(data)+1)
    elif kind=='ordinal':struct.pack_into('<I',data,128+128,5)
    elif kind=='payload':data[-1]^=1
    elif kind=='trailing':data+=b'x'
    path.write_bytes(data)
    if kind!='bad-digest':digest=hashlib.sha256(data).hexdigest()
    else:digest='0'*64
    out=tmp_path/'out'
    with pytest.raises(ValueError):directory.export(path,out,digest)
    assert not out.exists() and not list(tmp_path.glob('.at1-resource-*'))


def test_publication_failure_keeps_foreign_stage_entries(package,tmp_path,monkeypatch):
    path,blob,digest=package;out=tmp_path/'out';real=directory.write_new;calls=0
    def injected(fd,name,data):
        nonlocal calls
        calls+=1
        if calls==2:
            real(fd,'foreign-note',b'keep');raise OSError('controlled write failure')
        return real(fd,name,data)
    monkeypatch.setattr(directory,'write_new',injected)
    with pytest.raises(OSError):directory.export(path,out,digest)
    assert not out.exists()
    stage=next(tmp_path.glob('.at1-resource-*'))
    assert (stage/'foreign-note').read_bytes()==b'keep'
    assert path.read_bytes()==blob


def test_competing_destination_never_overwritten(package,tmp_path,monkeypatch):
    path,_,digest=package;out=tmp_path/'out';real=directory.rename_new
    def raced(fd,old,new):
        out.mkdir();(out/'winner').write_bytes(b'keep');return real(fd,old,new)
    monkeypatch.setattr(directory,'rename_new',raced)
    with pytest.raises(FileExistsError):directory.export(path,out,digest)
    assert (out/'winner').read_bytes()==b'keep'


def test_windows_publisher_is_explicitly_unavailable(package,tmp_path,monkeypatch):
    path,_,digest=package;monkeypatch.setattr(sys,'platform','win32')
    with pytest.raises(ValueError,match='Linux/WSL'):directory.export(path,tmp_path/'out',digest)
    assert not (tmp_path/'out').exists()


def test_existing_host_path_and_runtime_delivery_remain_reachable():
    root=Path(__file__).resolve().parents[2]
    host=(root/'upstream/runtime/host/main.cpp').read_text()
    assert 'ps2::os::path(ps2::g_options.disc_path).parent_path() / "fonts.at1res"' in host
    assert 'program_file.parent_path() / "game-data" / "fonts.at1res"' not in host
    assert 'session().configure(resource_path, verified_loaded_elf_sha256, text_error)' in host
    assert '[at1-resource] original fallback:' in host
    assert not (root/'upstream/runtime/runtime/src/at1_native_resources.cpp').exists()
    assert '${AT1_NATIVE_SOURCE_DIR}/at1_native_resources.cpp' in (root/'upstream/runtime/CMakeLists.txt').read_text()


def test_source_packaging_includes_directory_tool_and_secure_writer(tmp_path):
    import importlib.util
    root=Path(__file__).resolve().parents[2]
    spec=importlib.util.spec_from_file_location('directory_package_port',root/'tools/package_port.py')
    package=importlib.util.module_from_spec(spec);spec.loader.exec_module(package)
    project=tmp_path/'source';(project/'tools').mkdir(parents=True)
    for name in ('resource_directory.py','asset_filesystem.py'):
        (project/'tools'/name).write_bytes((root/'tools'/name).read_bytes())
    payload=package.Payload();package.add_project_sources(payload,project)
    for name in ('resource_directory.py','asset_filesystem.py'):
        public='tools/'+name
        assert public in payload.files
        assert payload.inventory[public]['sha256']==hashlib.sha256((root/public).read_bytes()).hexdigest()


def test_directory_path_spaces_and_unicode_on_host_platform(package,tmp_path):
    path,blob,digest=package
    destination=tmp_path/'font package Ω space'/'fonts.at1res'
    destination.parent.mkdir()
    directory.export(path,destination,digest)
    assert (destination/'index.at1res').read_bytes()==blob[:128+2*224]
