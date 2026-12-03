"""Optional real-disc source-bound ADX parity; never exports media or raw headers."""
from pathlib import Path
from functools import lru_cache
import hashlib,json,os,struct,subprocess,sys,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools'))
from test_adx_original_coefficients import original_coefficients
from extract_native_audio_modules import PakReader,root_files,ELF_SHA256,ISO_BYTES,ISO_SHA256,SECTOR
from install_stream_audio import ARCHIVE_BYTES, ARCHIVE_SHA256, exact, header_info


@lru_cache(maxsize=1)
def installed_stream_index(path):
    with path.open('rb') as stream:
        if path.stat().st_size != ARCHIVE_BYTES or hashlib.file_digest(stream, 'sha256').hexdigest() != ARCHIVE_SHA256:
            raise ValueError('installed STREAM.AFS identity mismatch')
        stream.seek(0)
        return header_info(exact(stream, SECTOR))[0]


def original_stream_member(boot, member):
    if installed := os.environ.get('AT1_STREAM_AFS'):
        path = Path(installed)
        offset, size = installed_stream_index(path)[member]
        with path.open('rb') as stream:
            stream.seek(offset)
            return exact(stream, size)
    reader = PakReader(Path(os.environ['AT1_DISC_PAK']))
    try:
        if (reader.logical_bytes, reader.source_sha256) != (ISO_BYTES, ISO_SHA256):
            raise ValueError('retail disc identity mismatch')
        files = root_files(reader)
        offset, size, is_dir = files['SLPS_256.04']
        if is_dir or size != len(boot) or reader.read(offset, size) != boot:
            raise ValueError('disc and boot ELF mismatch')
        sound = subdirectory(reader, files['SOUND'])
        stream = subdirectory(reader, sound['STREAM'])
        base, length, is_dir = stream['STREAM.AFS']
        if is_dir or length != ARCHIVE_BYTES:
            raise ValueError('retail STREAM.AFS size mismatch')
        rows, _, _ = header_info(reader.read(base, SECTOR))
        offset, size = rows[member]
        return reader.read(base + offset, size)
    finally:
        reader.close()

def subdirectory(reader,extent):
 at,size,isdir=extent
 if not isdir or not 34<=size<=16<<20:raise ValueError('directory bounds')
 data=reader.read(at,size);items={};pos=0
 while pos<len(data):
  n=data[pos]
  if not n:pos=(pos//SECTOR+1)*SECTOR;continue
  if n<34 or pos+n>len(data):raise ValueError('record bounds')
  row=data[pos:pos+n];ln=row[32]
  if 33+ln>n or row[25]&128:raise ValueError('record type')
  name=row[33:33+ln].split(b';')[0]
  if name not in (b'\0',b'\1'):
   name=name.decode('ascii').upper();off=struct.unpack_from('<I',row,2)[0]*SECTOR;length=struct.unpack_from('<I',row,10)[0]
   if name in items or off>reader.logical_bytes or length>reader.logical_bytes-off:raise ValueError('member bounds')
   items[name]=(off,length,bool(row[25]&2))
  pos+=n
 return items

class RealADX(unittest.TestCase):
 def test_seeded_retail_blocks_against_original(self):
  required=['AT1_GENERATED','AT1_ELF','AT1_DISC_PAK']
  if any(not os.environ.get(k) for k in required):self.skipTest('private generated/ELF/disc inputs required')
  elf=Path(os.environ['AT1_ELF']);boot=elf.read_bytes();self.assertEqual(hashlib.sha256(boot).hexdigest(),ELF_SHA256)
  source=(Path(os.environ['AT1_GENERATED'])/'unit_00B0.cpp').read_text();start=source.index('L_003C0418:\n');end=source.index('    set32(c.r[6], ld32((c.r[29].w[0] + 20u)));',start);body=source[start:end]
  self.assertEqual(hashlib.sha256(body.encode()).hexdigest(),'aa974f52f226d916d449080ff4caa483b248ba1feffd96b941fdefceaabe711f')
  self.assertEqual(hashlib.sha256(boot[0x3c0418-0xff000:0x3c0674-0xff000]).hexdigest(),'eae380a0a21f55f5e3e6269566d7ea928d612cc6e1dd31355ae60f7c5069c947')
  coefficients=original_coefficients(os.environ["AT1_GENERATED"],elf);self.assertEqual(coefficients,(7400,-3342))
  reader=PakReader(Path(os.environ['AT1_DISC_PAK']));records=[];nonzero=0
  try:
   self.assertEqual((reader.logical_bytes,reader.source_sha256),(ISO_BYTES,ISO_SHA256))
   files=root_files(reader);offset,size,isdir=files['SLPS_256.04'];self.assertFalse(isdir);self.assertEqual(size,len(boot));self.assertEqual(reader.read(offset,size),boot)
   sound=subdirectory(reader,files['SOUND']);stream=subdirectory(reader,sound['STREAM']);base,size,isdir=stream['STREAM.AFS'];self.assertFalse(isdir)
   header=reader.read(base,8);self.assertEqual(header[:4],b'AFS\0');count=struct.unpack_from('<I',header,4)[0];self.assertEqual(count,121)
   self.assertLessEqual(8+count*8,size)
   for member,(offset,length) in enumerate(struct.iter_unpack('<II',reader.read(base+8,count*8))):
    self.assertLessEqual(offset,size);self.assertLessEqual(length,size-offset);self.assertGreaterEqual(length,40)
    h=reader.read(base+offset,40);self.assertEqual(h[:2],b'\x80\0');self.assertEqual(h[4:8],bytes([3,18,4,2]));self.assertEqual(h[18:20],b'\x04\x00')
    self.assertEqual(int.from_bytes(h[8:12],'big'),48000);self.assertEqual(int.from_bytes(h[16:18],'big'),500)
    header_bytes=int.from_bytes(h[2:4],'big')+4;frames=int.from_bytes(h[12:16],'big');self.assertGreater(frames,0)
    n=min(256,(frames+31)//32);self.assertLessEqual(header_bytes+n*36,length)
    history=struct.unpack('>hhhh',h[24:32]);nonzero+=bool(any(history))
    # These coefficients are from the pinned original builder and original
    # libcos, not a guessed generic ADX formula or host cosine substitute.
    records.append(' '.join(map(str,[member,n,*history,*coefficients]))+' '+reader.read(base+offset+header_bytes,n*36).hex())
  finally:reader.close()
  self.assertEqual(nonzero,13)
  with tempfile.TemporaryDirectory() as tmp:
   tmp=Path(tmp);(tmp/'native_adx_real_aot.inc').write_text('namespace original_block {using namespace ps2;void run(Cpu&c){'+body+'L_003C06AC: return;}}\n')
   exe=tmp/'real';subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O2','-Wall','-Wextra','-Werror','-Wno-unused-label','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(tmp),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'tests/audio/native_adx_real_disc_cpu.cpp'),str(ROOT/'native/at1_native_music.cpp'),'-o',str(exe)],check=True,timeout=90)
   result=subprocess.run([str(exe),str(elf)],input='\n'.join(records)+'\n',text=True,capture_output=True,check=True,timeout=180)
   report=json.loads(result.stdout);self.assertEqual(report['tracks'],121);self.assertEqual(report['blocks'],121*256);self.assertEqual(report['nonzero_history_tracks'],13);self.assertGreater(report['zero_seed_changed_first_block'],0);print(json.dumps(report))
if __name__=='__main__':unittest.main()
