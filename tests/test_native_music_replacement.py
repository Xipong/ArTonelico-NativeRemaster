"""Portable opt-in replacement witness/atomicity contract; no retail bytes."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
import wave
import struct
ROOT=Path(__file__).resolve().parents[1]
class Replacement(unittest.TestCase):
    def test_contract_ubsan(self):
        with tempfile.TemporaryDirectory() as temp:
            exe=Path(temp)/'replacement'
            subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O0','-fsanitize=undefined','-fno-sanitize-recover=all',
                '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),
                str(ROOT/'tests/native_music_replacement_cpu.cpp'),str(ROOT/'native/at1_native_music.cpp'),'-o',str(exe)],check=True)
            subprocess.run([str(exe)],check=True,timeout=20)
    def test_game_catalog_provider(self):
        with tempfile.TemporaryDirectory() as temp:
            temp=Path(temp);exe=temp/'game-source'
            runtime=ROOT/'upstream/runtime/runtime/src/iop'
            subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O0','-fsanitize=undefined','-fno-sanitize-recover=all',
                '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(runtime),
                str(ROOT/'tests/native_music_game_source_cpu.cpp'),str(ROOT/'native/at1_native_music.cpp'),
                str(runtime/'native_lossless_game.cpp'),str(runtime/'native_lossless_music.cpp'),'-o',str(exe)],check=True)
            with wave.open(str(temp/'track.wav'),'wb') as wav:
                wav.setnchannels(2);wav.setsampwidth(2);wav.setframerate(48000)
                wav.writeframes(struct.pack('<hh',1000,-1000)*64)
            manifest=temp/'manifest.txt'
            manifest.write_text('AT1_LOSSLESS_MUSIC_V3\n0 17 "track.wav" - - - -\n')
            with wave.open(str(temp/'long.wav'),'wb') as wav:
                wav.setnchannels(2);wav.setsampwidth(2);wav.setframerate(48000)
                wav.writeframes(struct.pack('<hh',1000,-1000)*128)
            mismatch=temp/'mismatch.txt';mismatch.write_text('AT1_LOSSLESS_MUSIC_V3\n0 17 "long.wav" - - - -\n')
            loop=temp/'loop.txt';loop.write_text('AT1_LOSSLESS_MUSIC_V3\n0 17 "track.wav" 0 64 - -\n')
            subprocess.run([str(exe),str(manifest),str(mismatch),str(loop)],check=True,timeout=20)
    def test_instrumentation_receipt(self):
        import sys
        sys.path.insert(0,str(ROOT/'tools'))
        import instrument_audio_units as instrument
        self.assertEqual(len(instrument.HOOKS)+len(instrument.REPLACEMENT_HOOKS)+len(instrument.LOOP_HOOKS)+4,37)
        self.assertEqual(set(instrument.REPLACEMENT_HOOKS),{0x3a13d4,0x3a1608,0x399688})
        self.assertIn("'at1-audio-native-block-v8'",(ROOT/'tools/instrument_audio_units.py').read_text())
    def test_runtime_mirrors(self):
        for suffix,destination in [('hpp','include'),('cpp','src')]:
            self.assertEqual((ROOT/f'native/at1_native_music.{suffix}').read_bytes(),
                (ROOT/f'upstream/runtime/runtime/{destination}/at1_native_music.{suffix}').read_bytes())
if __name__=='__main__':unittest.main()
