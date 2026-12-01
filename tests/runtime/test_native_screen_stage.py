"""Final native source stage binds the complete predecessor and its own owners."""
from hashlib import sha256
import json
import os
from pathlib import Path
import sys

import pytest

ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
import build_windows as build
import instrument_screen_units as screen


def test_bound_source_screen_transition(tmp_path):
    folder=os.environ.get('AT1_SCREEN_PREDECESSOR')
    elf=os.environ.get('AT1_ELF')
    if not folder or not elf:
        pytest.skip('requires authenticated texture-label output and retail ELF')
    folder,elf=Path(folder),Path(elf)
    output=tmp_path/'screen'
    receipt=screen.instrument(folder,output,elf)
    path=output/screen.RECEIPT
    inputs=receipt['input']['files']
    native={'elf_sha256':screen.ELF_SHA256,'screen_hooks':{
        'script':build.file_binding(ROOT/'tools/instrument_screen_units.py'),
        'receipt':build.file_binding(path),
        'raw_inputs':{'generated_files':{name:{'sha256':value} for name,value in inputs.items()
                                        if Path(name).suffix in build.CPP_SUFFIXES}}}}
    assert build.qualify_screen_transition(output,native,inputs,ROOT)=={
        name:sha256(data).hexdigest() for name,data in screen.read_inputs(output).items()}
    with pytest.raises(ValueError,match='fresh disjoint'):
        screen.instrument(folder,output,elf)
    with pytest.raises(ValueError,match='without producer metadata'):
        build.qualify_screen_transition(output,{'elf_sha256':screen.ELF_SHA256},inputs,ROOT)
    receipt['module_sources']['upstream/runtime/runtime/include/at1_ui_screen.hpp']='0'*64
    path.write_text(json.dumps(receipt))
    native['screen_hooks']['receipt']=build.file_binding(path)
    with pytest.raises(ValueError,match='source/ELF/transition'):
        build.qualify_screen_transition(output,native,inputs,ROOT)
