"""Real native-host startup/control test, retail bytes stay private and optional."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
import wave
import struct

ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
import prepare_native_audio_irx as prep

@unittest.skipUnless(shutil.which('g++'), 'C++20 compiler unavailable')
class NativeCriSessionTest(unittest.TestCase):
    def test_bounded_owned_services(self):
        vendor=ROOT/'third_party/bozo_native_irx'
        with tempfile.TemporaryDirectory() as tmp:
            binary=Path(tmp)/'services'
            subprocess.run(['g++','-std=c++20','-O0','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all',
                '-I',str(vendor/'include'),str(vendor/'runtime/native/host_services.cpp'),
                str(ROOT/'tests/audio/native_cri_services_cpu.cpp'),'-o',str(binary)],check=True,timeout=90)
            subprocess.run([str(binary)],check=True,timeout=10)

    @unittest.skipUnless(os.environ.get('AT1_MODULES_FP'),'private retail pack not supplied')
    def test_real_cri_control(self):
        vendor=ROOT/'third_party/bozo_native_irx'
        runtime=ROOT/'upstream/runtime/runtime/src/iop'
        with tempfile.TemporaryDirectory() as tmp:
            output=Path(tmp)/'private'
            prep.prepare(Path(os.environ['AT1_MODULES_FP']),output)
            binary=Path(tmp)/'session'
            sources=[vendor/'runtime'/p for p in ['native/compiled_libraries.cpp','native/host_services.cpp',
                      'audio/libsd.cpp','audio/mixer.cpp','audio/port_stream.cpp']]
            sources += [runtime/'native_cri_session.cpp',runtime/'native_cri_lossless.cpp',runtime/'native_lossless_music.cpp',output/'cri_adxi_iop.cpp',ROOT/'tests/audio/native_cri_session_cpu.cpp']
            subprocess.run(['g++','-std=c++20','-O0','-fsanitize=undefined','-fno-sanitize-recover=all',
                '-I',str(vendor/'include'),'-I',str(runtime),'-I',str(output),
                *map(str,sources),'-o',str(binary)],check=True,timeout=180)
            wav=Path(tmp)/'replacement.wav'
            with wave.open(str(wav),'wb') as stream:
                stream.setnchannels(2);stream.setsampwidth(2);stream.setframerate(48000)
                stream.writeframes(b''.join(struct.pack('<hh',12000 if i%64<32 else -12000,
                                                    -12000 if i%64<32 else 12000) for i in range(2048)))
            manifest=Path(tmp)/'replacement.txt'
            with wave.open(str(Path(tmp)/'long.wav'),'wb') as stream:
                stream.setnchannels(2);stream.setsampwidth(2);stream.setframerate(48000)
                stream.writeframes(b''.join(struct.pack('<hh',(12000+(i//256)*64)*(1 if i%64<32 else -1),
                                                        (12000+(i//256)*64)*(-1 if i%64<32 else 1)) for i in range(2048+96*256)))
            manifest.write_text('AT1_LOSSLESS_MUSIC_V3\n0 17 "replacement.wav" - - - -\n0 18 "long.wav" - - - -\n')
            subprocess.run([str(binary),str(output/'cri_adxi.bin'),str(manifest)],check=True,timeout=30)
            wrong=subprocess.run([str(binary),str(output/'cri_adxi.bin'),str(manifest),'--swap-refill'],capture_output=True,text=True,timeout=30)
            self.assertNotEqual(wrong.returncode,0)
            self.assertIn('pcm[2*f]',wrong.stderr)


if __name__=='__main__':unittest.main()
