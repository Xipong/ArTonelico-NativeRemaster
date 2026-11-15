"""Focused actual-SPU2 CPU gate. Invoke through scripts/agent-storage, no device/SDL.

Example: agent-python audio_spu2_quality.py --platform windows --baseline <old cpp>
         --reference <pinned PCSX2 interpolate_table.h>
Use --red to demonstrate the old linear consumer against the same oracle.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

W = Path('/home/xipong/agent-work-main')
P = Path(__file__).resolve().parents[1]
R = W / 'builds/ArTonelicoNative/private/runtime-desktop-v2'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def win(path):
    return subprocess.check_output(['wslpath', '-w', str(path)], text=True).strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--platform', choices=['linux', 'ubsan', 'windows'], required=True)
    parser.add_argument('--baseline', type=Path, required=True)
    parser.add_argument('--reference', type=Path, required=True)
    parser.add_argument('--red', action='store_true')
    args = parser.parse_args()
    obj = Path(os.environ['AGENT_OBJ_DIR']) / args.platform
    obj.mkdir()
    out = Path(os.environ['AGENT_OUT_DIR'])
    source = P / 'tests/audio_spu2_quality.cpp'
    production = R / 'runtime/src/iop/spu2.cpp'
    inputs = [source, production, args.baseline, args.reference, Path(__file__).resolve(),
              R / 'runtime/src/iop/spu2.hpp', R / 'runtime/include/ps2/state.hpp']
    hashes = {str(p): sha(p) for p in inputs}
    receipt = {'scope': 'CPU console: actual SPU2, no game/audio device/SDL/GPU',
               'platform': args.platform, 'expected': 'red' if args.red else 'green',
               'sources': hashes, 'commands': [], 'status': 'started'}
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    includes = [R / 'runtime/src/iop', R / 'runtime/src', R / 'runtime/include']

    def run(cmd, expected=0):
        result = subprocess.run(list(map(str, cmd)), env=env, capture_output=True, text=True, timeout=240)
        receipt['commands'].append({'argv': list(map(str, cmd)), 'exit': result.returncode,
                                    'stdout': result.stdout, 'stderr': result.stderr})
        assert result.returncode == expected, result.stdout + result.stderr
        return result

    def compile_one(src, label):
        exe = obj / (label + ('.exe' if args.platform == 'windows' else ''))
        if args.platform == 'windows':
            compiler = W / 'toolchains/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'
            run([compiler, '-std=c++20', '-O2', '-static', '-Wall', '-Wextra', '-Werror',
                 *['-I' + win(p) for p in includes], win(source), win(src), '-o', win(exe)])
            exe.chmod(0o700)
        else:
            flags = ['-fsanitize=undefined', '-fno-sanitize-recover=all', '-Wno-error=stringop-truncation'] if args.platform == 'ubsan' else []
            run(['g++' if args.platform == 'ubsan' else 'clang++', '-std=c++20', '-O2',
                 '-Wall', '-Wextra', '-Werror', '-pthread', *flags,
                 *['-I' + str(p) for p in includes], source, src, '-o', exe])
        receipt[label + '_exe_sha256'] = sha(exe)
        return exe

    def execute(exe, *argv, expected=0):
        if args.platform != 'windows':
            return run([exe, *argv], expected)
        # No console window and no inherited PS2_* controls in the native child.
        code = ('import os,subprocess,sys; e={k:v for k,v in os.environ.items() if not k.startswith("PS2_")}; '
                'p=subprocess.run(sys.argv[1:],env=e,capture_output=True,text=True,creationflags=0x08000000,timeout=120); '
                'print(p.stdout,end="");print(p.stderr,end="",file=sys.stderr);sys.exit(p.returncode)')
        native_argv = [win(a) if isinstance(a, Path) else a for a in argv]
        return run(['/mnt/c/Users/Cosmi/AppData/Local/Programs/Python/Python313/python.exe',
                    '-B', '-c', code, win(exe), *native_argv], expected)

    try:
        if args.platform == 'windows':
            env['TEMP'] = env['TMP'] = win(obj)
            env['WSLENV'] = ':'.join([s for s in env.get('WSLENV', '').split(':')
                                     if s and s.split('/')[0] not in {'TEMP', 'TMP'}] + ['TEMP', 'TMP'])
        target = compile_one(args.baseline if args.red else production, 'target')
        table = obj / 'oracle.txt'
        execute(target, '--coefficients', table)
        reference_sha = sha(args.reference)
        assert reference_sha == '828c1839efdd26dae162f672759b98c7c0fa8b13e54b4e49093bf41c2f3ba4de'
        body = args.reference.read_text().split('interpTable = {{', 1)[1]
        rows = re.findall(r'\{([^{}]+)\}', body)
        reference = [int(x.strip(), 0) for row in rows for x in row.split(',') if x.strip()]
        oracle = [int(x) for x in table.read_text().splitlines()]
        assert len(reference) == len(oracle) == 1024 and reference == oracle
        receipt['coefficient_reference'] = {'commit': '9fe8235edaf38a257fbe464fec0f1d664f607346',
                                            'url': 'https://github.com/PCSX2/pcsx2/blob/9fe8235edaf38a257fbe464fec0f1d664f607346/pcsx2/SPU2/interpolate_table.h',
                                            'matching_coefficients': len(oracle), 'header_sha256': reference_sha}
        if args.red:
            result = execute(target, expected=1)
            assert 'mismatches=' in result.stdout and 'FAIL PCM matches' in result.stdout
            receipt['status'] = 'expected-red'
        else:
            old = compile_one(args.baseline, 'legacy_writer')
            legacy = obj / 'legacy.state'
            execute(old, '--write-state', legacy)
            receipt['legacy_state_sha256'] = sha(legacy)
            receipt['legacy_state_bytes'] = legacy.stat().st_size
            execute(target, '--legacy', legacy)
            modern, resaved = obj / 'modern.state', obj / 'resaved.state'
            execute(target, '--write-state', modern)
            execute(old, '--resave', modern, resaved)
            assert modern.read_bytes() == resaved.read_bytes(), 'old reader lost framing of the counted extension'
            receipt['old_reader_accepts_new_framing_without_ticking'] = True
            receipt['status'] = 'passed'
        assert hashes == {str(p): sha(p) for p in inputs}, 'source drift during gate'
    except Exception as exc:
        receipt['status'] = 'failed'
        receipt['error'] = str(exc)
        raise
    finally:
        name = ('red' if args.red else 'green') + '-' + args.platform + '.json'
        (out / name).write_text(json.dumps(receipt, indent=2) + '\n')
        print(json.dumps({'receipt': str(out / name), 'status': receipt['status']}, indent=2))


if __name__ == '__main__':
    main()
