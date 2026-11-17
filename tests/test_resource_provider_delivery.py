"""Read-only provider header follows existing resource source closure."""
from pathlib import Path
import ast

ROOT=Path(__file__).resolve().parents[1]
def test_provider_mirror_and_source_receipt_inputs():
    name='at1_resource_provider.hpp'
    assert (ROOT/'native'/name).read_bytes()==(ROOT/'upstream/runtime/runtime/include'/name).read_bytes()
    tree=ast.parse((ROOT/'tools/resource_profile.py').read_text())
    assignment=next(n for n in tree.body if isinstance(n,ast.Assign) and any(isinstance(t,ast.Name) and t.id=='BUILD_INPUTS' for t in n.targets))
    assert 'native/'+name in ast.literal_eval(assignment.value)

def test_provider_build_and_package_delivery():
    build=ast.parse((ROOT/'tools/build_windows.py').read_text())
    rows=[n for n in build.body if isinstance(n,ast.Assign) and any(isinstance(t,ast.Subscript) and isinstance(t.value,ast.Name) and t.value.id=='SLICE_NATIVE_SOURCES' and isinstance(t.slice,ast.Constant) and t.slice.value=='native/at1_resource_provider.hpp' for t in n.targets)]
    assert len(rows)==1 and ast.literal_eval(rows[0].value)=='runtime/include/at1_resource_provider.hpp'
    package=ast.parse((ROOT/'tools/package_port.py').read_text())
    row=next(n for n in package.body if isinstance(n,ast.Assign) and any(isinstance(t,ast.Name) and t.id=='SLICE_NATIVE_FILES' for t in n.targets))
    assert 'at1_resource_provider.hpp' in ast.literal_eval(row.value)
