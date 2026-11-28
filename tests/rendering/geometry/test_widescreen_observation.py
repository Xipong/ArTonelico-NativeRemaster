"""Read-only widescreen source contract using a clearly synthetic ELF identity.

The full production implementation is compiled; only the expected ELF digest in
its temporary header is rebound to invented input. Retail source/instruction
acceptance and real visibility are not claimed by this test.
"""
from pathlib import Path
import hashlib
import importlib.util
import os
import shutil
import struct
import subprocess

ROOT=Path(__file__).resolve().parents[3]


def test_binding_and_projection_observations_never_mutate_source(tmp_path):
    spec=importlib.util.spec_from_file_location('wide_source_test',ROOT/'tools/instrument_widescreen_units.py')
    wide=importlib.util.module_from_spec(spec)
    spec.loader.exec_module(wide)
    raw=bytearray(wide.ELF_SIZE)
    for pc,word in wide.WORDS.items():
        struct.pack_into('<I',raw,pc-0xff000,word)
    elf=tmp_path/'synthetic.elf';elf.write_bytes(raw)
    header=(ROOT/'native/at1_widescreen.hpp').read_text()
    assert header.count(wide.ELF_SHA256)==1
    (tmp_path/'at1_widescreen.hpp').write_text(header.replace(wide.ELF_SHA256,hashlib.sha256(raw).hexdigest()))
    (tmp_path/'at1_widescreen.cpp').write_bytes((ROOT/'native/at1_widescreen.cpp').read_bytes())
    (tmp_path/'test.cpp').write_bytes((ROOT/'tests/rendering/geometry/widescreen_observation_cpu.cpp').read_bytes())
    cxx=os.environ.get('CXX') or shutil.which('clang++') or shutil.which('g++')
    assert cxx,'existing C++20 compiler required'
    binary=tmp_path/'observations'
    flags=['-std=c++20','-O1','-g','-Wall','-Wextra','-Werror',
           '-ffunction-sections','-fdata-sections','-fsanitize=address,undefined',
           '-fno-sanitize-recover=all','-no-pie']
    compile_result=subprocess.run([cxx,*flags,'-I'+str(ROOT/'native'),
        '-I'+str(ROOT/'upstream/runtime/runtime/include'),str(tmp_path/'at1_widescreen.cpp'),
        str(tmp_path/'test.cpp'),'-Wl,--gc-sections','-o',str(binary)],capture_output=True,text=True,timeout=120)
    assert compile_result.returncode==0,compile_result.stdout+compile_result.stderr
    result=subprocess.run([str(binary),str(elf)],capture_output=True,text=True,timeout=30,
                          env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1'})
    assert result.returncode==0,result.stdout+result.stderr
    assert 'PASS read-only binding' in result.stdout
    assert (ROOT/'native/at1_widescreen.hpp').read_text()==header
