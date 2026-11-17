import importlib.util
from pathlib import Path
import unittest
SPEC=importlib.util.spec_from_file_location('summary',Path(__file__).resolve().parents[1]/'tools/summarize_music_trace.py')
M=importlib.util.module_from_spec(SPEC);SPEC.loader.exec_module(M)
class Timelines(unittest.TestCase):
 def event(self,pc,ordinal,handle=4096,status=3,**changes):
  regs=[0]*32;regs[4]=regs[16]=handle;regs[5]=regs[17]=0;regs[6]=regs[18]=17
  raw=bytearray(200);raw[1]=status
  e={'pc':pc,'ordinal':ordinal,'registers_u32':regs,'argument_handle':{'address':handle,'readable':True,'raw_hex':raw.hex()},
    'time_outputs':[ordinal*100,48000], 'clock':{'timeline_valid':True,'pipe_valid':True,
    'ee_ticks':ordinal*1000,'accepted_frames':ordinal*100,'dropped_frames':0,'played_frames':ordinal*90,
    'silence_frames':0,'dry_events':0,'source_position_frames':ordinal*90}}
  e.update(changes);return e
 def trace(self,events,**changes):
  t={'format':'at1-adxt-passive-v1','elf_sha256':M.ELF_SHA256,'events':events,'retained':len(events),'observed':len(events),'loss':{}}
  t.update(changes);return M.summarize(t)
 def start(self):return [self.event(0x3aa378,0),self.event(0x3aa4a8,2,status=1)]
 def test_success_nested_stop_controls_and_no_takeover(self):
  events=self.start();nested=self.event(0x3a7968,1);nested['registers_u32'][31]=0x3aa408;events.insert(1,nested)
  events += [self.event(0x3a96b0,3),self.event(0x3a7e0c,4),self.event(0x3a7e0c,5),self.event(0x3a7968,6)]
  report=self.trace(events);r=report['track_timelines'][0]
  self.assertEqual((r['archive'],r['member'],r['time_polls']),(0,17,2));self.assertEqual(r['ended_by'],'stop')
  self.assertEqual(r['controls'][0]['kind'],'pause');self.assertFalse(r['issues'])
  self.assertFalse(report['replacement_allowed']);self.assertFalse(r['playback_synchronized'])
  self.assertNotIn('raw_hex',str(report));self.assertNotIn('address',str(report))
 def test_failed_start_wrong_identity_and_orphan(self):
  e=self.start();e[1]['registers_u32'][18]=18
  self.assertEqual(self.trace(e+[self.event(0x3a7e0c,3)])['track_timelines'],[])
  e=self.start();e[1]['argument_handle']['raw_hex']='00'*200
  self.assertEqual(self.trace(e)['track_timelines'],[])
  self.assertEqual(self.trace([self.event(0x3a7e0c,0)])['track_timelines'],[])
 def test_reuse_separates_generations(self):
  e=self.start()+[self.event(0x3a7e0c,3),self.event(0x3aa378,4),self.event(0x3aa4a8,5,status=1)]
  e[-2]['registers_u32'][6]=22;e[-1]['registers_u32'][18]=22
  rows=self.trace(e)['track_timelines'];self.assertEqual([r['member'] for r in rows],[17,22]);self.assertEqual(rows[0]['ended_by'],'handle_reused')
 def test_discontinuity_and_loss_are_reported(self):
  e=self.start()+[self.event(0x3a7e0c,3),self.event(0x3a7e0c,4,time_outputs=[1,48000])]
  e[-1]['clock']['ee_ticks']=1;e[-1]['clock']['silence_frames']=5
  issues=self.trace(e,loss={'control_capacity_dropped':1})['track_timelines'][0]['issues']
  for issue in ['control_events_lost','original_time_rewind_requires_loop_or_reset_evidence','host_clock_discontinuity','host_drop_or_underrun']:self.assertIn(issue,issues)
 def test_adma_epoch_accounting_and_fail_closed(self):
  e=self.start()+[self.event(0x3a7e0c,3),self.event(0x3a7e0c,4)]
  a={'valid':True,'epoch':1,'iop_cycles':100,'output_frames':32,'sink_frames':32,
     'accepted':[256,0],'consumed':[32,0],'queued':[448,0],'padding':[224,0],'discarded':[0,0]}
  e[-2]['clock']['adma']=a;e[-1]['clock']['adma']={**a,'epoch':2,'queued':[449,0]}
  row=self.trace(e)['track_timelines'][0]
  self.assertIn('adma_epoch_changed',row['issues']);self.assertIn('adma_queue_accounting_mismatch',row['issues'])
  self.assertEqual(row['first_clock']['adma']['padding'],[224,0]);self.assertFalse(row['replacement_allowed'])
  e[-1]['clock']['adma']={'valid':False}
  self.assertIn('adma_clock_unavailable_or_invalidated',self.trace(e)['track_timelines'][0]['issues'])
 def test_invalid_clock_time_and_order(self):
  e=self.start()+[self.event(0x3a7e0c,3,time_outputs=[1,0]),self.event(0x3a7e0c,4,clock={})]
  issues=self.trace(e)['track_timelines'][0]['issues'];self.assertIn('invalid_time_outputs',issues);self.assertIn('missing_host_clock',issues)
  e[-1]['ordinal']=3
  with self.assertRaises(ValueError):self.trace(e)
  with self.assertRaises(ValueError):self.trace([],elf_sha256='wrong')
if __name__=='__main__':unittest.main()
