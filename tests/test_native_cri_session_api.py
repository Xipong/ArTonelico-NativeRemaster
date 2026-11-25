"""The Session control API does not import the native IRX host implementation."""
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime/runtime/src/iop'


def test_real_producer_consumers_without_native_host_headers(tmp_path):
    # Compile real consumer translation units, not replacement declarations.
    for name in ('native_cri_session.hpp', 'sif.hpp', 'native_lossless_stream.hpp',
                 'native_music_source.hpp', 'native_music_source_block.hpp',
                 'native_lossless_music.hpp', 'native_lossless_stream.cpp',
                 'native_cri_lossless.cpp'):
        shutil.copyfile(RUNTIME / name, tmp_path / name)
    for name in ('bozo/native/compiled_libraries.h', 'bozo/native/compiled_irx.h',
                 'bozo/libs/libraries.h', 'bozo/audio/libsd.h', 'ps2/cpu.hpp'):
        path = tmp_path / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('#error forbidden-native-host-implementation\n')
    consumer = tmp_path / 'signature.cpp'
    consumer.write_text('''#include "native_cri_session.hpp"
#include <type_traits>
using S=ps2::iop::native_cri::Session;
static_assert(std::is_same_v<decltype(&S::start),void(S::*)(bozo::native::irx::Image)>);
static_assert(std::is_same_v<decltype(&S::control_handler),ps2::sif::HleServer(S::*)()>);
static_assert(!std::is_copy_constructible_v<S>);
bool feed(S& session,std::uint64_t token,std::span<const std::int16_t> pcm) {
 return session.refill_stereo_pcm(token,pcm);
}
''')
    command = ['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror', '-fsyntax-only', '-I'+str(tmp_path)]
    for source in (consumer, tmp_path/'native_lossless_stream.cpp', tmp_path/'native_cri_lossless.cpp'):
        subprocess.run([*command, str(source)], check=True, timeout=30)
    # Verify that the dependency boundary actually rejects the previous include.
    header = tmp_path/'native_cri_session.hpp'
    header.write_text('#include "bozo/native/compiled_libraries.h"\n'+header.read_text())
    result = subprocess.run([*command, str(consumer)], capture_output=True, text=True, timeout=30)
    assert result.returncode != 0
    assert 'forbidden-native-host-implementation' in result.stderr
