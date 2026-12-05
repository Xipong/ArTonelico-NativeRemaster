from pathlib import Path
import sys


path = Path(sys.argv[1]) / 'tools/build_windows.py'
source = path.read_text(encoding='utf-8')
old = "    compiler_dir = sdk / 'llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin'\n"
new = "    compiler_dir = (sdk / 'llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin').resolve(strict=True)\n"
if source.count(old) != 1:
    raise ValueError('Windows compiler discovery did not match the reviewed change')
path.write_text(source.replace(old, new), encoding='utf-8', newline='\n')
