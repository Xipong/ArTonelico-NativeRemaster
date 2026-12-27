"""Guard the native shader boundary; inspect tracked sources, never generated files."""
from pathlib import Path
import re
import subprocess
import sys
import tomllib

ROOT = Path(__file__).resolve().parents[1]
CRATE = ROOT / 'upstream/runtime/core/engine/vulkan'
paths = subprocess.check_output(['git', 'ls-files', '--recurse-submodules', '-z'], cwd=ROOT).decode().split('\0')
errors = []
for name in paths:
    if name.lower().endswith('.wgsl'):
        errors.append(f'{name}: retired shader source')
    path = ROOT / name
    if not name.startswith(('upstream/runtime/', 'native/', 'tests/', 'tools/')):
        continue
    if path.suffix not in {'.rs', '.cpp', '.hpp', '.h', '.c', '.py', '.cmake'}:
        continue
    if name == 'tools/check_shader_architecture.py':
        continue
    content = path.read_text(encoding='utf-8', errors='replace')
    patterns = {
        r'\bat1Vk(?:CompileShader|CompileColorInputShader|CompileOrderedFragmentShader|ShaderColorInput)\b': 'retired runtime compiler entry point',
        r'\b(?:At1VkShaderModuleDescriptor|At1VkConstantEntry|AT1_VK_SHADER_MODULE_DESCRIPTOR_INIT)\b': 'retired source compiler ABI',
        r'\b(?:naga|naga_types)::': 'retired compiler type',
        r'@group\s*\(\s*\d+\s*\)\s*@binding\s*\(': 'embedded retired shader source',
    }
    for pattern, reason in patterns.items():
        match = re.search(pattern, content)
        if match:
            errors.append(f'{name}:{content.count(chr(10), 0, match.start()) + 1}: {reason}')
packages = tomllib.loads((CRATE / 'Cargo.lock').read_text())['package']
for package in packages:
    if package['name'] in {'naga', 'naga-types', 'spirv', 'wgpu', 'wgpu-core', 'wgpu-hal', 'wgpu-types', 'wgpu-native'}:
        errors.append(f'Cargo.lock: retired dependency {package["name"]}')
if errors:
    print('\n'.join(errors), file=sys.stderr)
    sys.exit(1)
print('Native shader boundary: no legacy source files, embedded source ABI or compiler dependencies')
