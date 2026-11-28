"""Execute pinned original four-handle control selection, not audio playback."""
from pathlib import Path
import hashlib, os, subprocess, tempfile, unittest
ROOT=Path(__file__).resolve().parents[2]
ELF_SHA='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
SOURCE_SHA='6c62cc7879baad92f06c8ed368927ab785ae9f1383155aff8ec152703f2ba8a7'
class MusicControlIdentity(unittest.TestCase):
    def test_original_control_bridge(self):
        if not os.environ.get('AT1_GENERATED') or not os.environ.get('AT1_ELF'):
            self.skipTest('private original source and ELF required')
        self.assertEqual(hashlib.sha256(Path(os.environ['AT1_ELF']).read_bytes()).hexdigest(),ELF_SHA)
        text=(Path(os.environ['AT1_GENERATED'])/'unit_0012.cpp').read_text()
        begin,end='L_00148348:','L_00148484:'
        self.assertEqual(text.count(begin),1);self.assertEqual(text.count(end),1)
        body=text[text.index(begin):text.index(end)]
        self.assertEqual(hashlib.sha256(body.encode()).hexdigest(),SOURCE_SHA)
        with tempfile.TemporaryDirectory() as folder:
            tmp=Path(folder);(tmp/'original_control_slice.inc').write_text(body)
            exe=tmp/'control'
            subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/audio/native_music_control_bridge_cpu.cpp'),'-o',str(exe)],check=True,timeout=60)
            subprocess.run([str(exe)],check=True,timeout=15)
            anchor='const bool t = c.r[20].d[0] == c.r[23].d[0];'
            self.assertEqual(body.count(anchor),1)
            (tmp/'original_control_slice.inc').write_text(body.replace(anchor,'const bool t = false;'))
            subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/audio/native_music_control_bridge_cpu.cpp'),'-o',str(exe)],check=True,timeout=60)
            wrong=subprocess.run([str(exe)],capture_output=True,text=True,timeout=15)
            self.assertNotEqual(wrong.returncode,0)
            self.assertIn('gen::observed.size()==expected.size()',wrong.stderr)
if __name__=='__main__':unittest.main()
