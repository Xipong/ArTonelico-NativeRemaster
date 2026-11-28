"""Execute pinned original StartAfs admission, with supplied lookup outcomes."""
from pathlib import Path
import hashlib, os, subprocess, tempfile, unittest
ROOT=Path(__file__).resolve().parents[2]
ELF_SHA='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
SOURCE_SHA='2f238ffca9cd3942c8494e57237f5767662c54c7324b5c75c91e35ed819d8bd9'
class MusicStartAdmission(unittest.TestCase):
    def test_original_start_admission(self):
        if not os.environ.get('AT1_GENERATED') or not os.environ.get('AT1_ELF'):
            self.skipTest('private original source and ELF required')
        self.assertEqual(hashlib.sha256(Path(os.environ['AT1_ELF']).read_bytes()).hexdigest(),ELF_SHA)
        text=(Path(os.environ['AT1_GENERATED'])/'unit_00AA.cpp').read_text()
        begin,end='L_003AA3C8:','L_003AA4C0:'
        self.assertEqual(text.count(begin),1);self.assertEqual(text.count(end),1)
        body=text[text.index(begin):text.index(end)]
        self.assertEqual(hashlib.sha256(body.encode()).hexdigest(),SOURCE_SHA)
        with tempfile.TemporaryDirectory() as folder:
            tmp=Path(folder);(tmp/'original_start_slice.inc').write_text(body)
            for name,unit,first,last,digest in [
                ('original_flag_slice.inc','unit_00AA.cpp','L_003A9C18:','L_003A9C90:','72f3d4b6c646d53fad4690a12f5ca0e81bbcc2845a0cc36eaa65bea74c247e21'),
                ('original_child_flag_slice.inc','unit_00A8.cpp','L_003A2288:','L_003A2298:','253ba385f11f231e57ee42aa4a81978f9d35004cebc79627cc57f171db32104d')]:
                raw=(Path(os.environ['AT1_GENERATED'])/unit).read_text()
                self.assertEqual(raw.count(first),1);self.assertEqual(raw.count(last),1)
                snippet=raw[raw.index(first):raw.index(last)]
                self.assertEqual(hashlib.sha256(snippet.encode()).hexdigest(),digest)
                (tmp/name).write_text(snippet)
            exe=tmp/'control'
            subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/audio/native_music_start_admission_cpu.cpp'),'-o',str(exe)],check=True,timeout=60)
            subprocess.run([str(exe)],check=True,timeout=15)
            anchor='if (c.r[2].d[0] != 0ull) { c.r[16].d[0] = ld64((c.r[29].w[0] + 32u));  goto L_003AA4AC; }'
            self.assertEqual(body.count(anchor),1)
            (tmp/'original_start_slice.inc').write_text(body.replace(anchor,anchor.replace('c.r[2].d[0] != 0ull','false')))
            subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(tmp),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/audio/native_music_start_admission_cpu.cpp'),'-o',str(exe)],check=True,timeout=60)
            wrong=subprocess.run([str(exe)],capture_output=True,text=True,timeout=15)
            self.assertNotEqual(wrong.returncode,0)
            self.assertIn('updates==(profile==4)',wrong.stderr)
if __name__=='__main__':unittest.main()
