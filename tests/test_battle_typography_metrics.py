import importlib.util
from pathlib import Path
import struct
import sys
import unittest
import tempfile
ROOT=Path(__file__).resolve().parents[1];sys.path.insert(0,str(ROOT/'tools'))
import compare_battle_typography as c
class MetricsTests(unittest.TestCase):
    def fixture(self):
        data=bytearray(16+48+2+64);data[:4]=b'TIM2';data[4]=4
        struct.pack_into('<H',data,6,1)
        struct.pack_into('<IIIHH4BHHQQ',data,16,114,64,2,48,16,0,1,3,4,2,2,20<<20,0)
        data[64:66]=bytes([0x10,0x01]);data[70:74]=bytes([240,230,220,128])
        return data
    def test_t4_decode(self):
        rgba,w,h=c.decode_linear_t4(self.fixture())
        self.assertEqual((w,h),(2,2));self.assertEqual(rgba[4:8],bytes([240,230,220,128]))
        self.assertEqual([rgba[i] for i in (3,7,11,15)],[0,128,128,0])
    def test_unsupported_layouts(self):
        for pos,value in [(5,1),(6,2),(33,2),(34,0x83),(35,5)]:
            data=self.fixture();data[pos]=value
            with self.subTest(pos=pos),self.assertRaises(ValueError):c.decode_linear_t4(data)
        for data in (b'',self.fixture()[:-1],self.fixture()+b'\0'):
            with self.assertRaises(ValueError):c.decode_linear_t4(data)
    def test_t8_csm1_palette(self):
        data=bytearray(16+48+256+1024);data[:4]=b'TIM2';data[4]=4
        struct.pack_into('<H',data,6,1)
        struct.pack_into('<IIIHH4BHHQQ',data,16,48+256+1024,1024,256,48,256,0,1,3,5,16,16,19<<20,0)
        data[64:320]=bytes(range(256))
        for i in range(256):data[320+i*4:324+i*4]=bytes([i,255-i,i//2,i%129])
        rgba,w,h=c.decode_linear_indexed(data)
        self.assertEqual((w,h),(16,16))
        for i in range(256):
            # Independent 32-entry CLUT groups exchange the middle octets.
            group,within=divmod(i,32)
            order=list(range(8))+list(range(16,24))+list(range(8,16))+list(range(24,32))
            stored=group*32+order[within]
            self.assertEqual(rgba[i*4:i*4+4],data[320+stored*4:324+stored*4])
        for offset,value in [(34,0x83),(35,4),(30,16),(40,0)]:
            bad=bytearray(data);bad[offset]=value
            if offset==40:struct.pack_into('<Q',bad,40,(19<<20)|(1<<55))
            with self.subTest(offset=offset),self.assertRaises(ValueError):c.decode_linear_indexed(bad)
        with self.assertRaises(ValueError):c.decode_linear_t4(data)

    def test_bounded_read(self):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)/'bytes';p.write_bytes(b'1234')
            self.assertEqual(c.bounded_read(p,4),b'1234')
            with self.assertRaises(ValueError):c.bounded_read(p,3)

    def test_metrics_scale_invariance(self):
        rgba,w,h=c.decode_linear_t4(self.fixture());a=c.measure(rgba,w,h)
        big=b''.join(b''.join(rgba[(y*2+x)*4:(y*2+x+1)*4]*4 for x in range(2))*4 for y in range(2))
        b=c.measure(big,8,8,4)
        self.assertEqual(a,b)
        self.assertEqual(a['centroid'],[1,1]);self.assertEqual(a['alpha_area'],2)
        self.assertEqual(c.compare(a,b)['centroid_delta'],[0,0])
    def test_threshold_empty_bounds_and_alpha(self):
        empty=c.measure(bytes(16),2,2);self.assertTrue(empty['empty'])
        self.assertFalse(c.compare(empty,empty)['comparable_ink'])
        self.assertTrue(c.measure(bytes([0,0,0,7]),1,1,threshold=8)['empty'])
        for args in [(bytes(4),2,2),(bytes([0,0,0,255]),1,1)]:
            with self.assertRaises(ValueError):c.measure(*args)
        with self.assertRaises(ValueError):c.crop(bytes(16),2,2,(1,1,2,2))
        rgba,_,_=c.decode_linear_t4(self.fixture());self.assertEqual(c.crop(rgba,2,2,(1,0,1,1)),rgba[4:8])
if __name__=='__main__':unittest.main()

