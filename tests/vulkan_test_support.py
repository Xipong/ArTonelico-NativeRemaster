"""Shared shader sources and direct HAL fixture SDK discovery."""
from pathlib import Path
import hashlib
import os
import sys

ROOT = Path(__file__).resolve().parents[1]
R = ROOT / 'upstream/runtime/runtime'
G = R / 'src/render/gpu'

sys.path.insert(0, str(ROOT / 'tools'))
from windows_toolchain import DEFAULT_CXX as COMPILER, SDK_ROOT, powershell_command, require_compiler
from windows_toolchain import winpath as _winpath

VULKAN = Path(os.environ.get('AT1_VULKAN_ROOT', SDK_ROOT / 'ps2-native-deps/windows-x64/at1-vulkan-hal')).expanduser().resolve()


def require_windows_fixture() -> str:
    """Validate only when a Windows lane runs; Linux imports need no Windows SDK."""
    require_compiler(COMPILER)
    for name in ('include/at1/hal.h', 'lib/at1_vulkan_hal.dll', 'lib/libat1_vulkan_hal.dll.a'):
        if not (VULKAN / name).is_file():
            raise RuntimeError(f'Windows HAL fixture SDK is missing {name} in {VULKAN}; '
                               'set AT1_VULKAN_ROOT to a Windows SDK built by tools/build_vulkan_hal.py')
    return powershell_command()


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def winpath(path):
    return _winpath(path).replace('\\', '/')


def function(source, signature):
    """Verbatim complete host setup functions, not a translated shader/predicate."""
    start = source.index(signature)
    brace = source.index('{', start)
    depth = 1
    end = brace + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end] + '\n'


def painter_sources(obj):
    bounds = obj/'boundaries.cpp'
    existing = (ROOT/'tests/native_vulkan_boundaries.cpp').read_text()
    bounds.write_text(existing + 'namespace ps2::renderer {std::uint32_t g_setup_generation=0;}\nnamespace ps2 { unsigned video_options(){return 0;} namespace hitch { double thread_cpu_ms(){return 0;} } }\n')
    shaders = obj/'shaders.cpp'
    symbols = [('kHwShader','hwdraw.wgsl'), ('kNativeCanvasShader','native_canvas.wgsl'),
               ('kBlitShader','blit.wgsl'), ('kWindowUiShader','window_ui.wgsl')]
    shaders.write_text('\n'.join(f'extern const char {sym}[]=R"PCSCENE({(G/name).read_text()})PCSCENE";' for sym,name in symbols))
    sources = [bounds, shaders]
    sources += [G/(name+'.cpp') for name in ('hwdraw','at1_hd_textures')]
    sources += [R.parent/'engine'/name for name in ('scene_motion.cpp', 'vulkan_scene_playback.cpp', 'motion_presenter.cpp')]
    return sources
