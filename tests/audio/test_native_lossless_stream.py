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
class NativeLosslessStreamTest(unittest.TestCase):
    @unittest.skipUnless(os.environ.get('AT1_MODULES_FP'),'private retail pack not supplied')
    def test_whole_file_cri_stream(self):
        vendor=ROOT/'third_party/bozo_native_irx'
        runtime=ROOT/'upstream/runtime/runtime/src/iop'
        with tempfile.TemporaryDirectory() as tmp:
            output=Path(tmp)/'private'
            prep.prepare(Path(os.environ['AT1_MODULES_FP']),output)
            binary=Path(tmp)/'session'
            sources=[vendor/'runtime'/p for p in ['native/compiled_libraries.cpp','native/host_services.cpp',
                      'audio/libsd.cpp','audio/mixer.cpp','audio/port_stream.cpp']]
            sources += [runtime/'native_cri_session.cpp',runtime/'native_cri_lossless.cpp',runtime/'native_lossless_music.cpp',runtime/'native_lossless_stream.cpp',output/'cri_adxi_iop.cpp',ROOT/'tests/audio/native_lossless_stream_cpu.cpp']
            subprocess.run(['g++','-std=c++20','-O0','-fsanitize=undefined','-fno-sanitize-recover=all',
                '-I',str(vendor/'include'),'-I',str(runtime),'-I',str(output),
                *map(str,sources),'-o',str(binary)],check=True,timeout=180)
            rows=['AT1_LOSSLESS_MUSIC_V3']
            for count in (1,255,13213):
                wav=Path(tmp)/f'{count}.wav'
                with wave.open(str(wav),'wb') as stream:
                    stream.setnchannels(2);stream.setsampwidth(2);stream.setframerate(48000)
                    stream.writeframes(b''.join(struct.pack('<hh',12000 if i%64<32 else -12000,
                                                        -12000 if i%64<32 else 12000) for i in range(count)))
                source=wav.name
                if count==13213 and shutil.which('ffmpeg'):
                    flac=Path(tmp)/f'{count}.flac'
                    subprocess.run(['ffmpeg','-v','error','-i',str(wav),'-c:a','flac',str(flac)],check=True,timeout=30)
                    source=flac.name
                rows.append(f'0 {count} "{source}" - - - -')
            rows.append('0 77 "255.wav" 64 255 - -')
            manifest=Path(tmp)/'replacement.txt' 
            manifest.write_text('\n'.join(rows)+'\n')
            subprocess.run([str(binary),str(output/'cri_adxi.bin'),str(manifest)],check=True,timeout=30)

if __name__=='__main__':unittest.main()
