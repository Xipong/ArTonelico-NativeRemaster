"""Synthetic public fixtures only; no copyrighted game/music input."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[2]
@unittest.skipUnless(shutil.which('g++'), 'C++20 compiler unavailable')
class LosslessMusicTest(unittest.TestCase):
    def test_streaming_source(self):
        runtime=ROOT/'upstream/runtime/runtime/src/iop'
        with tempfile.TemporaryDirectory() as tmp:
            binary=Path(tmp)/'source'
            subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror',
                '-fsanitize=undefined','-fno-sanitize-recover=all','-I',str(runtime),
                str(runtime/'native_lossless_music.cpp'),str(ROOT/'tests/audio/native_lossless_music_cpu.cpp'),
                '-o',str(binary)],check=True,timeout=60)
            subprocess.run([str(binary),str(Path(tmp)/'synthetic.wav')],check=True,timeout=10)
    @unittest.skipUnless(shutil.which('ffmpeg'), 'FFmpeg synthetic FLAC encoder unavailable')
    def test_flac_lossless_parity(self):
        import struct
        import wave
        runtime=ROOT/'upstream/runtime/runtime/src/iop'
        with tempfile.TemporaryDirectory() as tmp:
            folder=Path(tmp);rejected=folder/'rejected';rejected.mkdir();late=folder/'late';late.mkdir()
            pcm=b''.join(struct.pack('<hh', ((i*7919)%65536)-32768,
                ((i*10427+65535)%65536)-32768) for i in range(10000))
            with wave.open(str(folder/'source.wav'),'wb') as f:
                f.setnchannels(2);f.setsampwidth(2);f.setframerate(48000);f.writeframes(pcm)
            def encode(target,*extra):
                subprocess.run(['ffmpeg','-nostdin','-v','error','-i',str(folder/'source.wav'),
                    '-c:a','flac','-frame_size','1024',*extra,str(target)],check=True,timeout=30)
            encode(folder/'source.flac')
            encode(folder/'24bit.flac','-sample_fmt','s32','-bits_per_raw_sample','24')
            encode(rejected/'mono.flac','-ac','1')
            encode(rejected/'44100.flac','-ar','44100')
            data=(folder/'source.flac').read_bytes()
            for i,n in enumerate([0,1,4,12,41,42,len(data)//2,len(data)-1,len(data)-30]):
                ((rejected if n<=42 else late)/f'truncated{i}.flac').write_bytes(data[:n])
            bad=bytearray(data);bad[-20]^=0x55;(late/'corrupt.flac').write_bytes(bad)
            bad=bytearray(data);bad[len(data)//2]^=0x55;(late/'corrupt-middle.flac').write_bytes(bad)
            (folder/'music.txt').write_text('AT1_LOSSLESS_MUSIC_V3\n1 2 "source.flac" 51 317 - -\n')
            binary=folder/'flac_source'
            subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror',
                '-fsanitize=undefined','-fno-sanitize-recover=all','-I',str(runtime),
                str(runtime/'native_lossless_music.cpp'),str(ROOT/'tests/audio/native_lossless_flac_cpu.cpp'),
                '-o',str(binary)],check=True,timeout=90)
            subprocess.run([str(binary),str(folder)],check=True,timeout=30)


class LosslessVendorPin(unittest.TestCase):
    def test_decoder_pin_and_standalone_binding(self):
        import hashlib
        vendor=(ROOT/'upstream/runtime/runtime/src/iop/vendor/dr_flac.h').read_bytes()
        self.assertFalse((ROOT/'third_party/dr_flac/dr_flac.h').exists())
        self.assertEqual(hashlib.sha256(vendor).hexdigest(),'bd569c910a7c465e481fd50af84e2871e81e2154e30ac510d98f953cc0d5a546')
        source=(ROOT/'upstream/runtime/runtime/src/iop/native_lossless_music.cpp').read_text()
        self.assertIn('#include "vendor/dr_flac.h"',source)
        self.assertNotIn('#define DR_FLAC_NO_CRC',source)
        from importlib.util import spec_from_file_location, module_from_spec
        spec=spec_from_file_location('lossless_native_sources',ROOT/'tools/native_sources.py')
        sources=module_from_spec(spec);spec.loader.exec_module(sources)
        self.assertIn('runtime/src/iop/vendor/dr_flac.h',sources.ADX_SOURCES)
        self.assertIn('runtime/include/ps2/native_lossless_game.hpp',sources.ADX_SOURCES)
        for name in ('build_windows.py','package_port.py'):
            self.assertIn('ADX_SOURCES = _NATIVE_SOURCES.ADX_SOURCES',(ROOT/'tools'/name).read_text())

if __name__=='__main__': unittest.main()
