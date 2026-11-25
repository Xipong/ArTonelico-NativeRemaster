"""Actual private Windows GDI tiles against the production name-outline bound.

No game/window; run through agent-storage with WINDOWS_CXX. The native packet
fixture remains separate: this catches real font descenders that fake tiles miss.
AT1_RUNTIME_INCLUDE explicitly overrides the checkout runtime's headers.
"""
import hashlib
import importlib.util
import os
from pathlib import Path
import re
import subprocess
import unittest

ROOT=Path(__file__).resolve().parents[1]
CXX=os.environ.get('WINDOWS_CXX')

@unittest.skipUnless(CXX,'WINDOWS_CXX selects the existing native Windows compiler')
class NameOutlineGdiTests(unittest.TestCase):
    def test_all_ten_names_fit_real_mplus_outline(self):
        self.assertIn('AGENT_OUT_DIR',os.environ)
        out=Path(os.environ['AGENT_OUT_DIR'])/'name-outline-gdi';out.mkdir()
        source=ROOT/'native/at1_name_text.cpp';data=source.read_text()
        # Copy the actual pure predicate, not a second expected implementation.
        match=re.search(r'bool outline_fits\(.*?\n\}',data,re.S)
        self.assertIsNotNone(match)
        (out/'outline_predicate.hpp').write_text(match[0]+'\n')
        spec=importlib.util.spec_from_file_location('outline_gdi_builder',ROOT/'tools/windows_toolchain.py')
        b=importlib.util.module_from_spec(spec);spec.loader.exec_module(b)
        headers=Path(os.environ.get('AT1_RUNTIME_INCLUDE',ROOT/'upstream/runtime/runtime/include'))
        exe=out/'outline-gdi.exe';env=b.windows_env(out)
        cmd=[CXX,'-std=c++20','-O2','-static','-municode','-DNOMINMAX',
             '-I'+b.winpath(ROOT/'native'),'-I'+b.winpath(headers),'-I'+b.winpath(out),
             b.winpath(ROOT/'tests/native_name_outline_gdi.cpp'),b.winpath(ROOT/'native/at1_font_raster.cpp'),'-lgdi32','-o',b.winpath(exe)]
        p=subprocess.run(cmd,env=env,capture_output=True,text=True,timeout=120)
        self.assertEqual(p.returncode,0,p.stdout+p.stderr);exe.chmod(0o755)
        p=subprocess.run([str(exe),b.winpath(ROOT/'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf')],env=env,capture_output=True,text=True,timeout=30)
        (out/'result.txt').write_text('production_source_sha256='+hashlib.sha256(source.read_bytes()).hexdigest()+'\n'+p.stdout+p.stderr)
        self.assertEqual(p.returncode,0,p.stdout+p.stderr)
        self.assertEqual(len(re.findall(r'^name_id=\d+ .* outline_fits=1$',p.stdout,re.M)),10,p.stdout)
        self.assertEqual(data,source.read_text(),'name source changed during GDI check')
        print(p.stdout,end='')

if __name__=='__main__':unittest.main()
