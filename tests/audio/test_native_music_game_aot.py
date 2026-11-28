"""Original completion/source-clock integration; private inputs never committed."""
import hashlib,os,shutil,struct,subprocess,tempfile,unittest,wave
from pathlib import Path
ROOT=Path(__file__).resolve().parents[2]
RANGES=[
 ('account','00A6',0x399338,0x399580,'7f5fb3a69d32f82723de6b692dfafc285ec13e989386e34353d1d70f9444b4d2','ba276ef0338165c5c3af0501669f5b00da970b94cfc6764873d24c5325572d58',[0x399338,0x3993f8]),
 ('done','00A6',0x399688,0x3996d0,'2f622999fec59df581a2f5daa0c278e2096313e4e4170e01e3ddac187aee8ac7','2103666b7bdc11df15f8e01e077a5c342ff30a59ae45429e52afcd6932cbfd0c',[0x399688]),
 ('notify','00A6',0x398558,0x398578,'0861a121bbcfeb6e496248101f1cd5f7294ccedfba3f3d94d4d15e975d0ac2c1','f9e06b76df5b222d529197779f5f0474076bd4832fd2cc8aaa181f0d7ae2d140',[0x398558]),
 ('job','00AB',0x3ac150,0x3ac170,'27aff9b6ae33c7b13ce927e574d6f715963a9eafb4a4235e114a105290591530','aed29cf8eae88b87a83eebfdd3fa8b489722511a0cb89f4dea1d20df30dcc17a',[0x3ac150,0x3ac168])]
def extract(raw,elf,out):
 data=elf.read_bytes()
 assert hashlib.sha256(data).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
 inc=''
 for name,unit,start,end,aot_hash,elf_hash,entries in RANGES:
  source=(raw/f'unit_{unit}.cpp').read_text();body=source[source.index(f'L_{start:08X}:\n'):source.index(f'L_{end:08X}:\n')]
  assert hashlib.sha256(body.encode()).hexdigest()==aot_hash
  assert hashlib.sha256(data[start-0xff000:end-0xff000]).hexdigest()==elf_hash
  dispatch='switch(pc){'+''.join(f'case 0x{p:x}:goto L_{p:08X};' for p in entries)+'default:throw std::runtime_error("unknown entry");}'
  inc+=f'namespace original_{name} {{using namespace proof;using proof::ld16;using proof::ld32;using proof::ld64;using proof::st16;using proof::st32;using proof::st64;void run(Cpu&c,unsigned pc){{[[maybe_unused]] const unsigned depth=0;'+dispatch+'\n'+body+'}}\n'
 out.write_text(inc)
class GameAot(unittest.TestCase):
 def test_whole_track_original_completion(self):
  if not os.environ.get('AT1_GENERATED') or not os.environ.get('AT1_ELF'):self.skipTest('requires private pinned AT1_GENERATED and AT1_ELF')
  with tempfile.TemporaryDirectory() as tmp:
   tmp=Path(tmp);extract(Path(os.environ['AT1_GENERATED']),Path(os.environ['AT1_ELF']),tmp/'native_music_game_aot.inc')
   runtime=ROOT/'upstream/runtime/runtime/src/iop';exe=tmp/'game-aot'
   cmd=[os.environ.get('CXX','g++'),'-std=c++20','-O1','-Wall','-Wextra','-Wno-unused-label','-Wno-misleading-indentation','-fsanitize=undefined','-fno-sanitize-recover=all',
    '-I'+str(tmp),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(runtime),
    str(ROOT/'tests/audio/native_music_game_aot_cpu.cpp'),str(ROOT/'native/at1_native_music.cpp'),str(runtime/'native_lossless_game.cpp'),str(runtime/'native_lossless_music.cpp'),'-o',str(exe)]
   subprocess.run(cmd,check=True,timeout=90)
   manifest=tmp/'manifest.txt'
   for total in [1,17,31,32,33,2047,2049,16383,16384,16385]:
    pcm=b''.join(struct.pack('<hh',(i*7919)%65536-32768,32767-(i*7919)%65536) for i in range(total))
    with wave.open(str(tmp/'track.wav'),'wb') as wav:
     wav.setnchannels(2);wav.setsampwidth(2);wav.setframerate(48000);wav.writeframes(pcm)
    formats=['wav']
    if shutil.which('ffmpeg'):
     subprocess.run(['ffmpeg','-y','-nostdin','-v','error','-i',str(tmp/'track.wav'),'-c:a','flac',str(tmp/'track.flac')],check=True,timeout=30);formats.append('flac')
    for fmt in formats:
     manifest.write_text(f'AT1_LOSSLESS_MUSIC_V3\n0 17 "track.{fmt}" - - - -\n')
     subprocess.run([str(exe),str(manifest),str(total)],check=True,timeout=30)
   # The same original consumer with an explicitly aligned album window.
   # Nonzero prefix is deliberately unrelated; only [37,37+total) may play.
   for total in [33,2049,16385]:
    pcm=b''.join(struct.pack('<hh',(i*7919)%65536-32768,32767-(i*7919)%65536) for i in range(total))
    with wave.open(str(tmp/'album.wav'),'wb') as wav:
     wav.setnchannels(2);wav.setsampwidth(2);wav.setframerate(48000)
     wav.writeframes(struct.pack('<hh',111,222)*37+pcm+struct.pack('<hh',333,444)*51)
    formats=['wav']
    if shutil.which('ffmpeg'):
     subprocess.run(['ffmpeg','-y','-nostdin','-v','error','-i',str(tmp/'album.wav'),'-c:a','flac',str(tmp/'album.flac')],check=True,timeout=30);formats.append('flac')
    for fmt in formats:
     manifest.write_text(f'AT1_LOSSLESS_MUSIC_V3\n0 17 "album.{fmt}" - - 37 {37+total}\n')
     subprocess.run([str(exe),str(manifest),str(total)],check=True,timeout=30)
   # Genuine 24-bit sources carry nonzero low bits. The existing mixer is16-bit:
   # nearest-even conversion must reproduce the expected original PCM and clocks.
   for total in [33,2049]:
    values=[v*256+127 for i in range(total) for v in ((i*7919)%65536-32768,32767-(i*7919)%65536)]
    pcm=b''.join((v&0xffffff).to_bytes(3,'little') for v in values)
    with wave.open(str(tmp/'album24.wav'),'wb') as wav:
     wav.setnchannels(2);wav.setsampwidth(3);wav.setframerate(48000)
     wav.writeframes(b'\x01\x00\x00'*74+pcm+b'\x02\x00\x00'*102)
    formats=['wav']
    if shutil.which('ffmpeg'):
     subprocess.run(['ffmpeg','-y','-nostdin','-v','error','-i',str(tmp/'album24.wav'),'-c:a','flac','-sample_fmt','s32','-bits_per_raw_sample','24',str(tmp/'album24.flac')],check=True,timeout=30);formats.append('flac')
    for fmt in formats:
     manifest.write_text(f'AT1_LOSSLESS_MUSIC_V3\n0 17 "album24.{fmt}" - - 37 {37+total}\n')
     subprocess.run([str(exe),str(manifest),str(total)],check=True,timeout=30)
   # Retail-compatible v4 finite header is40bytes; its final6bytes are the
   # CRI marker, not a loop extension. Original completion must still replace.
   for total in [33,2049]:
    pcm=b''.join(struct.pack('<hh',(i*7919)%65536-32768,32767-(i*7919)%65536) for i in range(total))
    with wave.open(str(tmp/'finite40.wav'),'wb') as wav:
     wav.setnchannels(2);wav.setsampwidth(2);wav.setframerate(48000);wav.writeframes(pcm)
    manifest.write_text('AT1_LOSSLESS_MUSIC_V3\n0 17 "finite40.wav" - - - -\n')
    subprocess.run([str(exe),str(manifest),str(total),'40'],check=True,timeout=30)
   # Mutation gate: accounting source frames incorrectly must break the proof.
   inc=tmp/'native_music_game_aot.inc';body=inc.read_text();old='set32(c.r[3], c.r[3].w[0] + c.r[6].w[0]);';assert old in body
   inc.write_text(body.replace(old,'set32(c.r[3], c.r[3].w[0] + c.r[6].w[0] + 32u);',1));subprocess.run(cmd,check=True,timeout=90)
   mutant=subprocess.run([str(exe),str(manifest),str(total)],capture_output=True,timeout=30);self.assertNotEqual(mutant.returncode,0)
if __name__=='__main__':unittest.main()
