"""Synthetic source packs exercise real selection code without original assets."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[2]

class ResourceSelection(unittest.TestCase):
    def test_complete_source_choices_and_bounded_pack(self):
        compiler=os.environ.get('CXX','g++')
        if not shutil.which(compiler):self.skipTest('C++20 compiler unavailable')
        with tempfile.TemporaryDirectory(prefix='at1-source-selection-') as temporary:
            work=Path(temporary);binary=work/'selection'
            subprocess.run([compiler,'-std=c++20','-O1','-Wall','-Wextra','-Werror',
                '-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),
                str(ROOT/'tests/resources/resource_selection_cpu.cpp'),'-o',str(binary)],check=True,timeout=90)
            result=subprocess.run([str(binary),str(work/'pack')],text=True,capture_output=True,timeout=30)
            self.assertEqual(result.returncode,0,result.stdout+result.stderr)
            self.assertIn('resource source choices PASS',result.stdout)

    def test_selected_pack_reaches_real_text_dds_pcm_consumers(self):
        import struct
        import wave
        with tempfile.TemporaryDirectory(prefix='at1-source-consumers-') as temporary:
            work=Path(temporary);pack=work/'pack';pack.mkdir()
            (work/'assets/fonts').mkdir(parents=True)
            shutil.copy2(ROOT/'assets/fonts/profiles.json', work/'assets/fonts/profiles.json')
            for folder in ('text','art','music'):(pack/folder).mkdir()
            (pack/'text/story.at1ru').write_text('controlled text admission')
            (pack/'text/basic.at1ui').write_text('controlled UI admission')
            (pack/'text/edit.at1text').write_text('first text')
            dds=bytearray(144)
            for offset,value in ((0,0x20534444),(4,124),(8,0x81007),(12,4),(16,4),(20,16),
                                 (76,32),(80,4),(84,0x35545844),(108,0x1000),
                                 (128,0xff),(136,0x07e0f800)):
                struct.pack_into('<I',dds,offset,value)
            (pack/'art/0123456789abcdef-00000000.dds').write_bytes(dds)
            with wave.open(str(pack/'music/loop.wav'),'wb') as output:
                output.setnchannels(2);output.setsampwidth(2);output.setframerate(48000)
                output.writeframes(b''.join(struct.pack('<hh',i*100,-i*100) for i in range(8)))
            (pack/'music/manifest.txt').write_text('AT1_LOSSLESS_MUSIC_V3\n0 17 "loop.wav" 2 5 - -\n')
            (pack/'sources.at1pack').write_text('AT1_RESOURCE_SOURCES_V1\n'
                'text "text/story.at1ru"\nui_text "text/basic.at1ui"\n'
                'text_edits "text/edit.at1text"\ntextures "art"\nmusic "music/manifest.txt"\n')
            (pack/'original.at1pack').write_text('AT1_RESOURCE_SOURCES_V1\n')
            runtime=ROOT/'upstream/runtime/runtime'
            binary=work/'consumers'
            subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-Wall','-Wextra','-Werror',
                '-fsanitize=undefined','-fno-sanitize-recover=all',
                *['-I'+str(path) for path in (ROOT/'native',ROOT/'src',runtime/'include',runtime/'src/iop',runtime/'src/gs/gpu')],
                str(ROOT/'tests/resources/resource_pack_consumers_cpu.cpp'),str(ROOT/'upstream/runtime/runtime/src/gs/gpu/at1_hd_textures.cpp'),
                str(ROOT/'native/at1_text_bootstrap.cpp'),str(runtime/'src/iop/native_lossless_music.cpp'),
                '-o',str(binary)],check=True,timeout=180)
            result=subprocess.run([str(binary),str(pack)],text=True,capture_output=True,timeout=30)
            self.assertEqual(result.returncode,0,result.stdout+result.stderr)
            self.assertIn('resource pack consumers PASS',result.stdout)

    def test_canonical_source_selection_header(self):
        self.assertTrue((ROOT/'native/at1_resource_selection.hpp').is_file())
        self.assertFalse((ROOT/'upstream/runtime/runtime/include/at1_resource_selection.hpp').exists())

if __name__=='__main__':unittest.main()
