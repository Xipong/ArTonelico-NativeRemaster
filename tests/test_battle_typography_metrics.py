import importlib.util
from pathlib import Path
import struct
import sys
import unittest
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
