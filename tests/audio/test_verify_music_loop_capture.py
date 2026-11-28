"""Synthetic state-machine witnesses, never presented as live game evidence."""
import copy
import importlib.util
from pathlib import Path
import unittest
ROOT=Path(__file__).resolve().parents[2]
spec=importlib.util.spec_from_file_location('verify_loop',ROOT/'tools/verify_music_loop_capture.py')
v=importlib.util.module_from_spec(spec);spec.loader.exec_module(v)

def fixture():
    rows=[];pub=32;count=0;frame=32;segment=0
    def row(pc,source,relative,history=111):
        nonlocal pub,count
        groups={g:{offset:0 for offset in offsets} for g,offsets in v.OFFSETS.items()}
        groups['h'].update({2:1,108:1,76:count,80:1892,140:1,144:64})
        groups['t'].update({44:pub,48:pub//32*36,52:source,60:64,64:relative,68:48+source//32*36,72:v.REPEAT,76:0x1000})
        groups['d'].update({24:128,36:1,40:32,44:84,48:96,52:156,136:pub,20:48000,16:32,80:2,84:18,12:0x12020403})
        groups['j'].update({12:3,20:2,16:2,28:2,32:0x8000,36:0x9000})
        item={'sequence':len(rows)+1,'generation':1,'pc':pc,'reason':0,'archive':0,'member':17,
              'owners':[0x1000,0x2000,0x3000,0x4000],
              'saved_history_hash':111,'current_history_hash':history,
              'header':{'bytes':48 if pc==v.HEADER else 0,'version':3 if pc==v.HEADER else 0,'hash':123 if pc==v.HEADER else 0}}
        item.update({g:[groups[g][offset] for offset in offsets] for g,offsets in v.OFFSETS.items()})
        rows.append(item);return item
    row(v.HEADER,0,0)
    intro=row(v.INTRO,32,32);intro['t'][v.OFFSETS['t'].index(60)]=32
    row(v.INTRO_DONE,32,0)
    for _ in range(2):
        for frame in (32,64):
            row(v.PRE,frame,frame-32);pub+=32;row(v.POST,frame+32,frame)
        row(v.REPEAT,96,64);row(v.RESTORED,32,0);count+=1;row(v.WRAPPED,32,0)
    return {'format':'at1-loop-capture-v1','boot_elf_sha256':v.BOOT,'field_offsets':copy.deepcopy(v.OFFSETS),
            'observed':len(rows),'dropped':0,'evicted_samples':500,'records':rows}

class VerifyLoop(unittest.TestCase):
    def test_consistent_metadata_is_not_playback_approval(self):
        result=v.analyze(fixture())
        self.assertEqual(result['tracks'][0]['status'],'consistent_witness')
        self.assertEqual(result['tracks'][0]['wraps'],2)
        self.assertEqual(result['tracks'][0]['publication_pairs'],4)
        self.assertFalse(result['playback_qualified']);self.assertFalse(result['replacement_enabled'])
    def test_disabled_exit_is_not_loop(self):
        data=fixture();data['records']=[r for r in data['records'] if r['pc']!=v.RESTORED]
        report=v.analyze(data)['tracks'][0]
        self.assertEqual(report['wraps'],0);self.assertEqual(report['status'],'insufficient')
    def test_mismatches_and_losses(self):
        for field in ('saved_history_hash','current_history_hash'):
            data=fixture();next(r for r in data['records'] if r['pc']==v.RESTORED)[field]=222
            self.assertEqual(v.analyze(data)['tracks'][0]['status'],'inconsistent')
        data=fixture();data['dropped']=1
        self.assertEqual(v.analyze(data)['tracks'][0]['status'],'insufficient')
        data=fixture();data['records'][0]['header']={'bytes':0,'version':0,'hash':0}
        self.assertEqual(v.analyze(data)['tracks'][0]['status'],'insufficient')
    def test_discontinuity_forbids_stitching(self):
        data=fixture();data['records'][9]['reason']=3
        self.assertTrue(all(r['status']!='consistent_witness' for r in v.analyze(data)['tracks']))
    def test_shadow_mapping_is_diagnostic_and_validated(self):
        data=fixture();data['records'][0]['shadow_mapping']={'state':6,'source_frame':0,'frames':0,'replacement_allowed':False}
        report=v.analyze(data)['tracks'][0]
        self.assertEqual(report['status'],'insufficient');self.assertTrue(report['shadow_mapping']['rejected'])
        data['records'][0]['shadow_mapping']['replacement_allowed']=True
        with self.assertRaises(ValueError):v.analyze(data)
    def test_schema_bounds(self):
        for mutate in (lambda d:d.update(observed=-1),lambda d:d['records'][0].update(sequence=True),
                       lambda d:d.update(records=d['records']*20),lambda d:d['field_offsets']['h'].reverse()):
            data=fixture();mutate(data)
            with self.assertRaises(ValueError):v.analyze(data)
        with self.assertRaises(ValueError):v.unique([('x',1),('x',2)])
if __name__=='__main__':unittest.main()
