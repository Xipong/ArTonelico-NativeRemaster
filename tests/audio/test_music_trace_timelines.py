import importlib.util
from pathlib import Path
import json
import subprocess
import sys
import tempfile
import unittest
SPEC=importlib.util.spec_from_file_location('summary',Path(__file__).resolve().parents[2]/'tools/summarize_music_trace.py')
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
 def trace(self,events,include_cue_witnesses=False,**changes):
  t={'format':'at1-adxt-passive-v1','elf_sha256':M.ELF_SHA256,'events':events,'retained':len(events),'observed':len(events),'loss':{}}
  t.update(changes);return M.summarize(t,include_cue_witnesses)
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
 def lifecycle(self):
  def time_at(n):
   e=self.event(M.POLL['time'],n)
   e['clock']['adma']={'valid':True,'epoch':1,'iop_cycles':n*100,'output_frames':n*16,
                      'sink_frames':n*16,'accepted':[256,0],'consumed':[n*16,0],
                      'queued':[256-n*16,0],'padding':[0,0],'discarded':[0,0]}
   return e
  pause=self.event(M.CONTROL['pause'],4);pause['registers_u32'][5]=1
  resume=self.event(M.CONTROL['pause'],5)
  return self.start()+[time_at(3),pause,resume,time_at(6),time_at(7),
                       self.event(M.CONTROL['stop'],8),self.event(0x3a7984,9,status=0)]
 def qualify(self,events,loss=None):
  baseline={'control_capacity_dropped':0,'poll_capacity_dropped':0,'poll_evicted':0,
            'poll_coalesced':25,'clock_sampled':19}
  report=self.trace(events,include_cue_witnesses=True,loss=baseline if loss is None else loss)
  return M.qualify_cue(report,0,17)
 def test_qualified_cue_is_only_observation(self):
  result=self.qualify(self.lifecycle())
  self.assertTrue(result['observed_lifecycle_complete'])
  self.assertFalse(result['playback_synchronized'])
  self.assertFalse(result['replacement_allowed'])
 def test_qualification_requires_full_lifecycle_and_progress(self):
  e=self.lifecycle()
  self.assertIn('missing_stop_return',self.qualify(e[:-1])['issues'])
  self.assertIn('expected_one_pause_then_resume',self.qualify(e[:4]+e[5:])['issues'])
  self.assertIn('missing_pre_pause_time_and_adma',self.qualify(e[:2]+e[3:])['issues'])
  self.assertIn('missing_post_resume_time_and_adma',self.qualify(e[:6]+e[7:])['issues'])
  e[6]['time_outputs']=e[5]['time_outputs']
  self.assertIn('no_post_resume_clock_progress',self.qualify(e)['issues'])
 def test_qualification_rejects_cap_loss_overlap_and_adma_reset(self):
  e=self.lifecycle()
  q=self.qualify(e,{'control_capacity_dropped':1,'poll_capacity_dropped':1,'poll_evicted':1})
  self.assertTrue({'control_capacity_dropped','poll_capacity_dropped','poll_evicted'}<=set(q['issues']))
  self.assertIn('missing_or_invalid_poll_evicted',self.qualify(e,{})['issues'])
  contender=[self.event(M.CONTROL['start'],10,handle=8192),
             self.event(0x3aa4a8,11,handle=8192,status=1)]
  contender[0]['registers_u32'][6]=42; contender[1]['registers_u32'][18]=42
  self.assertTrue(self.qualify(e+contender)['observed_lifecycle_complete'])
  e[-1]['ordinal']=12
  self.assertIn('overlapping_observed_cue',self.qualify(e[:-1]+contender+e[-1:])['issues'])
  e[6]['clock']['adma']['epoch']=2
  self.assertIn('adma_epoch_changed',self.qualify(e)['issues'])
 def test_cli_require_and_default_compatibility(self):
  e=self.lifecycle()
  capture={'format':'at1-adxt-passive-v1','elf_sha256':M.ELF_SHA256,'events':e,
           'retained':len(e),'observed':len(e),'loss':{'control_capacity_dropped':0,
           'poll_capacity_dropped':0,'poll_evicted':0}}
  with tempfile.TemporaryDirectory() as folder:
   path=Path(folder)/'capture.json';path.write_text(json.dumps(capture))
   cmd=[sys.executable,SPEC.origin,str(path)]
   for archive_member,status in [((),0),(('0','0x11'),0),(('0','18'),1)]:
    run=subprocess.run(cmd+(['--qualify-cue',*archive_member] if archive_member else []),
                       capture_output=True,text=True)
    self.assertEqual(run.returncode,status,run.stderr)
    out=json.loads(run.stdout)
    if not archive_member:
     self.assertNotIn('cue_qualification',out)
     self.assertNotIn('time_witnesses',out['track_timelines'][0])
    else:
     self.assertEqual(out['cue_qualification']['observed_lifecycle_complete'],status==0)
    self.assertFalse(out['replacement_allowed'])
    self.assertNotIn('raw_hex',run.stdout)
if __name__=='__main__':unittest.main()
