"""Original 16-slot dispatch on private retail ADX prefixes, not live playback."""
from pathlib import Path
import hashlib,json,os,struct,subprocess,sys,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_audio_units as hooks
from native_compilation_fixture import write_stage_fixture
from test_adx_original_coefficients import original_coefficients
from retail_tracks import retail_tracks
from at1_iso_root import ELF_SHA256

class RealScheduler(unittest.TestCase):
 def test_actual_scheduler(self):
  if any(not os.environ.get(k) for k in ('AT1_GENERATED','AT1_ELF','AT1_INSTALLED_TEST_DATA')):self.skipTest('private original source/ELF/disc required')
  raw=Path(os.environ['AT1_GENERATED']);elf=Path(os.environ['AT1_ELF']);boot=elf.read_bytes();self.assertEqual(hashlib.sha256(boot).hexdigest(),ELF_SHA256)
  coefficients=original_coefficients(raw,elf);self.assertEqual(coefficients,(7400,-3342))
  records=[]
  for member, track in enumerate(retail_tracks(os.environ['AT1_INSTALLED_TEST_DATA'])):
   with track.open('rb') as stream:
    h=stream.read(40);length=track.stat().st_size
    self.assertEqual(h[:2],b'\x80\0');self.assertEqual(h[4:8],bytes([3,18,4,2]));self.assertEqual(h[18:20],b'\x04\0')
    self.assertEqual(int.from_bytes(h[8:12],'big'),48000);self.assertEqual(int.from_bytes(h[16:18],'big'),500)
    n=int.from_bytes(h[2:4],'big')+4;self.assertLessEqual(n+8*36,length);self.assertGreaterEqual(int.from_bytes(h[12:16],'big'),256)
    stream.seek(n)
    records.append(' '.join(map(str,[member,*struct.unpack('>hhhh',h[24:32]),*coefficients]))+' '+stream.read(8*36).hex())
  def section(folder,unit,start,end):
   t=(folder/(unit+'.cpp')).read_text();return t[t.index(start):t.index(end,t.index(start))]
  ranges=[('unit_00AB','L_003AC170:\n','L_003AC2E8:\n','416c34fd13840f2e8bda1252e15f358726bc6b9900e1fcbea68ac20cbd292ac4'),('unit_00AF','L_003BFDE8:\n','L_003BFFC8:\n','b853a982ecabcb523ac0b6f258a682c79680a988b1e2ef2be89ec451abe9ff97'),('unit_00B0','L_003C0390:\n','L_003C0748:\n','91f0ec674c18c713ee239de931108250728eabe74cc8aa06f49c4e2cd73fcd4d')]
  for unit,start,end,pin in ranges:self.assertEqual(hashlib.sha256(section(raw,unit,start,end).encode()).hexdigest(),pin)
  with tempfile.TemporaryDirectory() as folder:
   folder=Path(folder);out=folder/'instrumented';write_stage_fixture(hooks,raw,out,elf);inc=''
   for ns,path in [('original',raw),('native',out)]:
    inc+='namespace '+ns+' {using namespace ps2;constexpr unsigned kMaxDepth=8;\n'
    inc+='void unit_00AB(Cpu&,unsigned,unsigned);void unit_00AF(Cpu&,unsigned,unsigned);void unit_00B0(Cpu&,unsigned,unsigned);\n'
    for unit,start,end,_ in reversed(ranges):
     entry={'unit_00AB':'if(entry==12)goto L_003AC170;if(entry==13)goto L_003AC180;if(entry==18)goto L_003AC278;throw std::runtime_error("bad scheduler entry");','unit_00AF':'if(entry!=322)throw std::runtime_error("downmix not qualified");','unit_00B0':'if(entry!=33)throw std::runtime_error("bad stereo entry");goto L_003C06D8;'}[unit]
     body=section(path,unit,start,end).replace('[[clang::musttail]]','').replace('ps2::at1_native_music::decode_adx_pair(c)','ps2::mono_pair(c)').replace('ps2::at1_native_music::decode_adx_stereo_pair(c)','ps2::stereo_pair(c)')
     inc+='void '+unit+'(Cpu&c,unsigned entry,unsigned depth){'+entry+body+'}\n'
    inc+='}\n'
   (folder/'native_adx_scheduler_aot.inc').write_text(inc)
   exe=folder/'scheduler';cmd=[os.environ.get('CXX','g++'),'-std=c++20','-O2','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(folder),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/audio/native_adx_real_scheduler_cpu.cpp'),str(ROOT/'native/at1_adx_decoder.cpp'),'-o',str(exe)]
   subprocess.run(cmd,check=True,timeout=90)
   r=subprocess.run([str(exe),str(elf)],input='\n'.join(records)+'\n',text=True,capture_output=True,check=True,timeout=90);report=json.loads(r.stdout)
   self.assertEqual(report['tracks'],121);self.assertEqual(report['cases'],24);self.assertGreaterEqual(report['completed_jobs'],121);self.assertGreater(report['native_pairs'],0);print(r.stdout)


if __name__=='__main__':unittest.main()
