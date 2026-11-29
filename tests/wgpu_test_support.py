"""Shared shader-source and Windows SDK helpers for native WGPU fixtures."""
from pathlib import Path
import hashlib
import os
import subprocess

ROOT = Path(__file__).resolve().parents[1]
R = ROOT / 'upstream/runtime/runtime'
G = R / 'src/gs/gpu'

WORK = Path('/home/xipong/agent-work-main')
WGPU = Path(os.environ.get('AT1_WGPU_ROOT', WORK / 'toolchains/ps2-native-deps/windows-x64/wgpu-native'))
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
    bounds.write_text(existing + 'namespace ps2 { unsigned video_options(){return 0;} namespace hitch { double thread_cpu_ms(){return 0;} } }\n')
    # Link real address tables without pulling the EE scheduler/window glue
    # into a renderer-only executable (MinGW keeps exported GS entrypoints).
    gs = (R/'src/gs/gs.cpp').read_text()
    memory = obj/'memory.cpp'
    memory.write_text('#include "gs/gs.hpp"\n#include <algorithm>\n#include <cstring>\nnamespace ps2::gs {\n'
                      'alignas(64) std::uint8_t g_memory[kMemorySize];\nstd::uint32_t g_setup_generation = 0;\n'
                      + gs[gs.index('std::uint32_t g_off32['):gs.index('void raise(std::uint32_t bit)')]
                      + function(gs,'std::uint32_t bits_per_pixel(') + function(gs,'void swizzle_tables(')
                      + function(gs,'std::uint32_t address32(') + function(gs,'void mip_levels(') + '}\n')
    shaders = obj/'shaders.cpp'
    symbols = [('kHwShader','hwdraw.wgsl'), ('kSourceMemoryShader','source_memory.wgsl'),
               ('kBlitShader','blit.wgsl'), ('kWindowUiShader','window_ui.wgsl')]
    shaders.write_text('\n'.join(f'extern const char {sym}[]=R"PCSCENE({(G/name).read_text()})PCSCENE";' for sym,name in symbols))
    sources = [bounds, shaders, memory]
    sources += [G/(name+'.cpp') for name in ('hwdraw','hwstat','at1_hd_textures')]
    sources += [R.parent/'engine'/name for name in ('scene_motion.cpp', 'wgpu_scene_playback.cpp', 'motion_presenter.cpp')]
    return sources
