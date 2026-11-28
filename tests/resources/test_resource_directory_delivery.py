"""Actual exporter/ZIP verifier and extracted directory Session; synthetic PE only."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import json
import os
import shutil
import subprocess
import zipfile
import pytest
from test_resource_edit_delivery import edited_delivery, port, ROOT
from test_native_slice_pipeline import export_args, write_zip


def bind(data):
    return {'size':len(data),'sha256':hashlib.sha256(data).hexdigest()}


@pytest.fixture(scope='module')
def directory_player(edited_delivery):
    case,edited=edited_delivery
    for name in port.RESOURCE_DIRECTORY_TOOLS:
        target=case.project/name;target.parent.mkdir(parents=True,exist_ok=True)
        target.write_bytes((ROOT/name).read_bytes())
    original=(edited/'fonts.at1res').read_bytes()
    args=export_args(case,True);args.native_resources=edited;args.native_resources_layout='directory'
    payload,manifest=port.prepare(args)
    path=case.root/'directory-player.zip';write_zip(path,payload,manifest)
    assert port.verify_archive(path)['kind']=='player'
    assert (edited/'fonts.at1res').read_bytes()==original
    assert manifest['provenance']['native_resources']['producer']==port.binding(case.project/'tools/edit_native_resources.py')
    return case,edited,path,manifest


def test_actual_directory_player(directory_player):
    _,edited,path,manifest=directory_player
    with zipfile.ZipFile(path) as archive:
        names=sorted(n for n in archive.namelist() if n.startswith('game-data/fonts.at1res/'))
        assert names==['game-data/fonts.at1res/00000000.bin','game-data/fonts.at1res/00000001.bin','game-data/fonts.at1res/index.at1res']
        data=archive.read(names[-1])+b''.join(archive.read(n) for n in names[:-1])
    assert data==(edited/'fonts.at1res').read_bytes()
    assert manifest['provenance']['native_resources']['format']==port.RESOURCE_DIRECTORY_FORMAT


@pytest.mark.parametrize('mutation',['missing','extra','payload','index','ordinal','mixed','oversize','tool-missing'])
def test_rehashed_directory_mutants(directory_player,mutation):
    case,_,good,_=directory_player
    with zipfile.ZipFile(good) as archive:files={n:archive.read(n) for n in archive.namelist()}
    m=json.loads(files.pop('package-manifest.json'));prefix='game-data/fonts.at1res/'
    import struct
    if mutation=='missing':del files[prefix+'00000001.bin']
    elif mutation=='extra':files[prefix+'extra.bin']=b'unknown'
    elif mutation=='mixed':files[prefix[:-1]]=b'blob alias'
    elif mutation=='tool-missing':del m['provenance']['native_resources']['layout_tools']['tools/resource_directory.py']
    else:
        key=prefix+('00000001.bin' if mutation=='payload' else 'index.at1res')
        data=bytearray(files[key])
        if mutation=='payload':data[-1]^=1
        elif mutation=='ordinal':struct.pack_into('<I',data,128+128,1)
        elif mutation=='oversize':struct.pack_into('<I',data,128+140,0xffffffff)
        else:data[-1]^=1
        files[key]=bytes(data)
    # Rebind both public file maps: exact selected compiled blob must still win.
    m['files']={n:bind(v) for n,v in files.items()}
    m['provenance']['native_resources']['files']={n:bind(v) for n,v in files.items() if n.startswith(prefix)}
    files['package-manifest.json']=json.dumps(m).encode()
    out=case.root/('directory-'+mutation+'.zip')
    with zipfile.ZipFile(out,'w',compression=zipfile.ZIP_DEFLATED) as archive:
        for name,data in files.items():archive.writestr(name,data)
    with pytest.raises(ValueError,match='native resource|AT1RES'):
        port.verify_archive(out)


def test_layout_options_and_source_refusal(edited_delivery):
    case,edited=edited_delivery
    args=export_args(case,False);args.native_resources_layout='directory';args.native_resources=edited
    with pytest.raises(ValueError,match='PLAYER'):port.prepare(args)
    args=export_args(case,True);args.native_resources_layout='directory'
    with pytest.raises(ValueError,match='requires'):port.prepare(args)


def test_actual_extracted_directory_session(directory_player,tmp_path):
    case,edited,archive_path,_=directory_player
    # Only verified fixed members, exclusive creation in a fresh owned directory.
    root=tmp_path/'session';root.mkdir()
    data=(edited/'fonts.at1res').read_bytes();(root/'package.at1res').write_bytes(data)
    directory=root/'package.at1res.directory';directory.mkdir()
    with zipfile.ZipFile(archive_path) as archive:
        for name in ('index.at1res','00000000.bin','00000001.bin'):
            with (directory/name).open('xb') as out:out.write(archive.read('game-data/fonts.at1res/'+name))
    native=root/'native';shutil.copytree(ROOT/'native',native)
    shutil.copyfile(edited/'at1_resource_manifest.hpp',native/'at1_resource_manifest.hpp')
    (root/'resource_manifest_cases.hpp').write_text('static const PackageCase cases[]={{"zip","package.at1res",kResourcePackage,true}};\n')
    (root/'driver.cpp').write_text('#define main existing_manifest_main\n#include "'+str(ROOT/'tests/native_resource_manifest_cpu.cpp')+'"\n#undef main\nint main(int argc,char **argv){if(argc!=2)return 2;session_cases(argv[1],cases[0],true);return 0;}\n')
    compiler=shutil.which(os.environ.get('CXX','g++'))
    if not compiler:pytest.skip('C++20 compiler unavailable')
    exe=root/'session-check'
    command=[compiler,'-std=c++20','-O1','-g','-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie',
        '-I'+str(root),'-I'+str(native),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(root/'driver.cpp'),str(native/'at1_native_resources.cpp'), str(native/'at1_resource_package.cpp'), str(native/'at1_resource_file.cpp'),'-o',str(exe)]
    result=subprocess.run(command,capture_output=True,text=True,timeout=180)
    assert result.returncode==0,result.stdout+result.stderr
    result=subprocess.run([str(exe),str(root)],capture_output=True,text=True,timeout=60)
    assert result.returncode==0,result.stdout+result.stderr


def test_source_archive_current_helper_closure(edited_delivery):
    case,_=edited_delivery
    paths=('tools/package_port.py',*port.RESOURCE_DIRECTORY_TOOLS)
    old={n:(case.project/n).read_bytes() if (case.project/n).exists() else None for n in paths}
    try:
        for name in paths:(case.project/name).write_bytes((ROOT/name).read_bytes())
        args=export_args(case,False);payload,manifest=port.prepare(args)
        good=case.root/'directory-tool-source.zip';write_zip(good,payload,manifest)
        assert port.verify_archive(good)['kind']=='source'
        for helper in port.RESOURCE_DIRECTORY_TOOLS:
            with zipfile.ZipFile(good) as archive:files={n:archive.read(n) for n in archive.namelist()}
            del files[helper];m=json.loads(files['package-manifest.json']);del m['files'][helper]
            files['package-manifest.json']=json.dumps(m).encode()
            bad=case.root/'directory-source-missing.zip'
            with zipfile.ZipFile(bad,'w',compression=zipfile.ZIP_DEFLATED) as archive:
                for name,data in files.items():archive.writestr(name,data)
            with pytest.raises(ValueError):port.verify_archive(bad)
    finally:
        for name,data in old.items():
            if data is None:(case.project/name).unlink(missing_ok=True)
            else:(case.project/name).write_bytes(data)


def test_splitter_isolated_spec_import(tmp_path):
    import sys
    for name in ('resource_directory.py','asset_filesystem.py'):
        shutil.copyfile(ROOT/'tools'/name,tmp_path/name)
    script="import importlib.util,sys;before=list(sys.path);s=importlib.util.spec_from_file_location('isolated',sys.argv[1]);m=importlib.util.module_from_spec(s);s.loader.exec_module(m);assert sys.path==before;assert '_resource_directory_filesystem' not in sys.modules"
    command=[sys.executable,'-I','-c',script,str(tmp_path/'resource_directory.py')]
    result=subprocess.run(command,capture_output=True,text=True)
    assert result.returncode==0,result.stderr
    (tmp_path/'asset_filesystem.py').unlink()
    assert subprocess.run(command,capture_output=True).returncode!=0


def test_prepare_binds_executed_layout_helpers(directory_player):
    case,edited,_,_=directory_player
    args=export_args(case,True);args.native_resources=edited;args.native_resources_layout='directory'
    for name in port.RESOURCE_DIRECTORY_TOOLS:
        path=case.project/name;original=path.read_bytes()
        try:
            path.write_bytes(original+b'\n# controlled drift\n')
            with pytest.raises(ValueError,match='helper drift|native slice adapter source drift: resource'):port.prepare(args)
            path.unlink()
            with pytest.raises(ValueError):port.prepare(args)
        finally:path.write_bytes(original)
