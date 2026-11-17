#!/usr/bin/env python3
"""Prepare pinned ArTonelico CRI_ADXI for a native host, never activate playback.

All generated files contain private game-derived data. Keep the output private.
"""
from __future__ import annotations
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

from artonelico_resources import decompress_lzr

PACK_SIZE = 182272
PACK_SHA256 = '7691d0c6b0b8e214e0a8b264f5cc6046d66550c0adbf6c1b38739023c3f63c98'
MODULE_SHA256 = '0ec1993f5aaeda6e0c2cc2a1ba062d6b05b0386a0d5bb815757a17df701e3127'
MODULE_SIZE = 75173
BASE = 0x100000  # Offline qualification layout, NOT an agreed runtime allocation.
UPSTREAM = 'c4fadec01b475d95d0613fe6bf74a0d778da408d'
VENDOR = Path(__file__).resolve().parents[1] / 'third_party/bozo_native_irx'


def pinned_module(path):
    with Path(path).open('rb') as source:
        pack = source.read(PACK_SIZE + 1)
    if len(pack) != PACK_SIZE or hashlib.sha256(pack).hexdigest() != PACK_SHA256:
        raise ValueError('unsupported modules.fp: expected pinned retail pack')
    module = decompress_lzr(pack[8 * 2048:8 * 2048 + 35562], MODULE_SIZE)
    if len(module) != MODULE_SIZE or hashlib.sha256(module).hexdigest() != MODULE_SHA256:
        raise ValueError('CRI_ADXI decompression identity mismatch')
    return module


def load_tool(name):
    spec = importlib.util.spec_from_file_location('bozo_irx_' + name, VENDOR / (name + '.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def prepare(pack, output, compiler=None):
    # Validate before making any output or handing bytes to the upstream parser.
    module_bytes = pinned_module(pack)
    output = Path(output)
    if output.exists():
        raise FileExistsError('output directory already exists; choose a new private directory')
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.native-irx-', dir=output.parent) as temporary:
        staging = Path(temporary)
        (staging / '.gitignore').write_text('*\n', encoding='ascii')
        module_path = staging / 'cri_adxi.irx'
        module_path.write_bytes(module_bytes)
        info = load_tool('relocate').relocate(module_path, BASE, staging / 'cri_adxi')
        translator = load_tool('recompile')
        module = translator.Module(staging / 'cri_adxi.json')
        exports, imports = module.tables()
        functions = translator.find_functions(module, exports, imports)
        rejected = [hex(pc) for pc, fn in functions.items() if fn.unsafe]
        if rejected:
            raise ValueError('strict translator rejected functions: ' + ', '.join(rejected))
        source = staging / 'cri_adxi_iop.cpp'
        source.write_text(translator.emit_module(module, functions, True), encoding='utf-8')
        # Metadata only here; generated header remains private with its image/code.
        descriptor = ["#pragma once", "#include \"bozo/native/compiled_libraries.h\"",
                      "inline bozo::native::irx::Image descriptor(std::vector<uint8_t> bytes) {",
                      "bozo::native::irx::Image image;",
                      f'image.name={json.dumps(module.name)}; image.hash=0x{module.hash}ull;',
                      f'image.base={module.base}u; image.entry={module.entry}u; image.gp={module.gp}u;',
                      'image.bytes=std::move(bytes);']
        for address, (library, ordinal) in sorted(imports.items()):
            descriptor.append(f'image.imports.push_back({{{address}u,{json.dumps(library)},{ordinal}u}});')
        for address, (library, ordinal) in sorted(exports.items()):
            descriptor.append(f'image.exports.push_back({{{address}u,{json.dumps(library)},{ordinal}u}});')
        descriptor.extend(['return image;', '}'])
        (staging / 'cri_adxi_descriptor.hpp').write_text('\n'.join(descriptor)+'\n', encoding='utf-8')
        if compiler:
            subprocess.run([compiler, '-std=c++17', '-fsyntax-only', '-I', str(VENDOR / 'include'), str(source)], check=True)
        report = dict(schema=1, purpose='offline-native-irx-qualification',
            upstream_commit=UPSTREAM, pack_sha256=PACK_SHA256, module_sha256=MODULE_SHA256,
            module_bytes=len(module_bytes), relocation=info, functions=len(functions),
            rejected_functions=len(rejected), exports=len(exports), import_stubs=len(imports),
            imports={lib: sorted({ordinal for _, (name, ordinal) in imports.items() if name == lib})
                     for lib in sorted({name for name, _ in imports.values()})},
            cpp_syntax_checked=bool(compiler), native_transport_enabled=False,
            limitations=['Static discovery is not proof of runtime reachability coverage.',
                         'Host services, RPC/task callbacks, PCM completion and save/load still need integration.'])
        (staging / 'qualification.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
        # Reserve exclusively, never merge with or overwrite an existing directory.
        output.mkdir()
        try:
            for path in staging.iterdir():
                shutil.copyfile(path, output / path.name)
        except BaseException:
            shutil.rmtree(output)
            raise
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--modules', type=Path, required=True)
    parser.add_argument('--output', type=Path, default=Path('.native-irx-private'))
    parser.add_argument('--cxx', help='optional trusted C++ compiler, e.g. g++ or clang++ (syntax qualification only)')
    args = parser.parse_args()
    print(json.dumps(prepare(args.modules, args.output, args.cxx), indent=2))

if __name__ == '__main__':
    main()
