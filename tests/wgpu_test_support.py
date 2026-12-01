"""Shared shader sources and direct HAL fixture SDK discovery."""
from pathlib import Path
import hashlib
import os
import subprocess

ROOT = Path(__file__).resolve().parents[1]
R = ROOT / 'upstream/runtime/runtime'
G = R / 'src/render/gpu'

WORK = Path('/home/xipong/agent-work-main')
WGPU = Path(os.environ.get('AT1_WGPU_ROOT', WORK / 'toolchains/ps2-native-deps/windows-x64/at1-wgpu-hal'))
COMPILER = Path(os.environ.get('AT1_WINDOWS_CXX', WORK / 'toolchains/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'))
POWERSHELL = '/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def winpath(path):
    return subprocess.check_output(['wslpath', '-w', str(path.resolve())], text=True).strip().replace('\\', '/')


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
    existing = (ROOT/'tests/native_wgpu_boundaries.cpp').read_text()
    bounds.write_text(existing + 'namespace ps2::renderer {std::uint32_t g_setup_generation=0;}\nnamespace ps2 { unsigned video_options(){return 0;} namespace hitch { double thread_cpu_ms(){return 0;} } }\n')
    shaders = obj/'shaders.cpp'
    symbols = [('kHwShader','hwdraw.wgsl'), ('kNativeCanvasShader','native_canvas.wgsl'),
               ('kBlitShader','blit.wgsl'), ('kWindowUiShader','window_ui.wgsl')]
    shaders.write_text('\n'.join(f'extern const char {sym}[]=R"PCSCENE({(G/name).read_text()})PCSCENE";' for sym,name in symbols))
    sources = [bounds, shaders]
    sources += [G/(name+'.cpp') for name in ('hwdraw','at1_hd_textures')]
    sources += [R.parent/'engine'/name for name in ('scene_motion.cpp', 'wgpu_scene_playback.cpp', 'motion_presenter.cpp')]
    return sources
