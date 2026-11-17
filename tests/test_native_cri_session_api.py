"""The Session control API does not import the native IRX host implementation."""
from pathlib import Path
import hashlib
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime/runtime/src/iop'


def test_session_bodies_and_image_signature_unchanged():
    for name, expected in (
        ('native_cri_session.hpp', '80cadd43668d8c7a0b56820657db28734f116d74377af3a28bf325d0b3bab540'),
        ('native_cri_session.cpp', '7299a716da03eab57356b6233365b2f605ee3177bae89bdbc437b7452a1d1df9'),
    ):
        text = (RUNTIME / name).read_text()
        body = text[text.index('namespace ps2::iop::native_cri {'):]
        assert hashlib.sha256(body.encode()).hexdigest() == expected
    header = (RUNTIME / 'native_cri_session.hpp').read_text()
    assert '#include "bozo/native/compiled_libraries.h"' not in header
    assert 'namespace bozo::native::irx { struct Image; }' in header
    assert '#include "bozo/native/compiled_libraries.h"' in (RUNTIME / 'native_cri_session.cpp').read_text()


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


def test_session_layout_matches_prior_dependency_form(tmp_path):
    current = (RUNTIME/'native_cri_session.hpp').read_text()
    legacy = current.replace('namespace bozo::native::irx { struct Image; }\n\n', '', 1)
    legacy = legacy.replace('#include "sif.hpp"\n', '#include "sif.hpp"\n#include "bozo/native/compiled_libraries.h"\n', 1)
    assert hashlib.sha256(legacy.encode()).hexdigest() == '77a05fac5e30a4c3d1a6a7b6bddd7072bb11af6f9e88c10fe85012accb9da7b0'
    (tmp_path/'legacy.hpp').write_text(legacy)
    outputs = []
    for name in ('native_cri_session.hpp', 'legacy.hpp'):
        source = tmp_path/'layout.cpp'
        source.write_text('#include "'+name+'"\n#include <iostream>\nint main(){using S=ps2::iop::native_cri::Session;std::cout<<sizeof(S)<<" "<<alignof(S)<<" "<<sizeof(S::Transport)<<" "<<alignof(S::Transport)<<" "<<sizeof(S::OutputState)<<" "<<int(S::SourceState::Paused);}\n')
        binary = tmp_path/'layout'
        subprocess.run(['g++', '-std=c++20', '-I'+str(tmp_path), '-I'+str(RUNTIME),
                        '-I'+str(ROOT/'third_party/bozo_native_irx/include'), str(source), '-o', str(binary)],
                       check=True, timeout=30)
        outputs.append(subprocess.check_output([str(binary)], text=True))
    assert outputs[0] == outputs[1]
