from pathlib import Path
import sys


path = Path(sys.argv[1]) / 'tests/shader_startup_cpu.cpp'
source = path.read_text(encoding='utf-8')
old = ('At1HalQuerySet at1HalDeviceCreateQuerySet(At1HalDevice, const At1HalQuerySetDescriptor *)'
       ' { return reinterpret_cast<At1HalQuerySet>(18); }')
new = '''At1HalQuerySet at1HalDeviceCreateQuerySet(At1HalDevice, const At1HalQuerySetDescriptor *) {
    fake::check(false, "ordinary startup allocated a GPU profiling query");
    return nullptr;
}'''
if source.count(old) != 1:
    raise ValueError('Startup query fixture changed')
path.write_text(source.replace(old, new), encoding='utf-8', newline='\n')
