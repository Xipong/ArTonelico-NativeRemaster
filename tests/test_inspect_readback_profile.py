"""Offline observer completeness/refusals, not native GPU timing acceptance."""
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import zipfile

TOOL=Path(__file__).resolve().parents[1]/'tools/inspect_readback_profile.py'
spec=importlib.util.spec_from_file_location('readback_observer',TOOL)
m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m)


def trace(reason=None):
    lines=[]
    for owner in ('ee','render','post'):
        for frame in (5399,5400):
            metric=' ee_post_wake_ns=2/6000000/2000000/4000000' if owner=='ee' else ''
            lines.append(f'{m.MARKER}frame={frame} owner={owner} values=n/sum/min/max'+metric)
        why=reason or ('interval_complete' if owner=='ee' else 'fifo_interval_complete')
        lines.append(f'{m.MARKER}terminal owner={owner} reason={why} interval=5399:5400 wall_ns_overlap_not_cpu_or_gpu=1 map_ready=render_observation_upper_bound')
    return '\n'.join(lines)+'\n'


def test_complete_owner_separation_and_units():
    r=m.inspect(trace())
    assert r['status']=='complete' and r['row_count']==6 and not r['errors']
    assert r['interval']==[5399,5400]
    assert r['aggregate']['ee']['ee_post_wake_ns']=={'n':4,'sum':12000000,'min':2000000,'max':4000000,'sum_ms':12.0,'min_ms':2.0,'max_ms':4.0}
    assert r['aggregate']['render']=={} and r['aggregate']['post']=={}
    assert 'total_cpu_ms' not in r


def test_partial_or_absent_is_not_complete():
    assert m.inspect('unrelated native stderr\n')['status']=='absent'
    r=m.inspect(trace('session_stop_snapshot'))
    assert r['status']=='partial' and all(v['reason']=='session_stop_snapshot' for v in r['terminals'].values())
    r=m.inspect(trace().replace(f'{m.MARKER}frame=5400 owner=post values=n/sum/min/max\n',''))
    assert r['status']=='partial' and r['missing_rows']==[{'frame':5400,'owner':'post'}]


def test_duplicate_and_malformed_identity_refused():
    data=trace()
    first=data.splitlines()[0]
    assert m.inspect(data+first+'\n')['status']=='invalid'
    assert m.inspect(data+data.splitlines()[2]+'\n')['status']=='invalid'
    assert m.inspect(data.replace('owner=ee','owner=wrong',1))['status']=='invalid'
    assert m.inspect(data.replace('interval=5399:5400','interval=0:64',1))['status']=='invalid'
    assert m.inspect(data.replace('frame=5399','frame=4294967296',1))['status']=='invalid'
    assert m.inspect(data.replace('interval=5399:5400','interval=5399:5401',1))['status']=='invalid'


def test_prefix_recovered_multiple_markers_refused():
    assert m.inspect('[guestPC 123] '+trace())['status']=='complete'
    lines=trace().splitlines()
    lines[0]=lines[0]+lines[1]
    assert m.inspect('\n'.join(lines))['status']=='invalid'


def test_metric_integrity_and_forward_compatible_cache_counts():
    for bad in ('x=0/0/0/0','x=1/5/6/6','x=1/-1/0/0','x=1/1/2/1','x=1/18446744073709551616/0/0','x=1/1/1/1 x=1/1/1/1'):
        assert m.inspect(trace().replace(' ee_post_wake_ns=2/6000000/2000000/4000000',' '+bad,1))['status']=='invalid'
    data=trace().replace('owner=render values=n/sum/min/max','owner=render values=n/sum/min/max cache_hit=840/840/1/1 gpu_physical_maps=280/280/1/1',1)
    r=m.inspect(data)
    assert r['status']=='complete'
    assert r['aggregate']['render']['cache_hit']['sum']==840
    assert r['aggregate']['render']['gpu_physical_maps']['sum']==280


def test_cli_exact_zip_member_hash_and_no_overwrite(tmp_path):
    source=tmp_path/'evidence.zip'
    with zipfile.ZipFile(source,'w') as z:z.writestr('native.log',b'legacy \x82\xa0\n'+trace().encode())
    out=tmp_path/'result.json'
    cmd=[sys.executable,str(TOOL),'--archive',str(source),'--output',str(out)]
    q=subprocess.run(cmd,capture_output=True,text=True)
    assert q.returncode==0,q.stdout+q.stderr
    value=json.loads(out.read_text());assert value['status']=='complete' and value['input']['identity'].endswith('!native.log')
    before=out.read_bytes()
    assert subprocess.run(cmd,capture_output=True).returncode!=0
    assert out.read_bytes()==before
    assert subprocess.run([*cmd[:-2],'--member','missing'],capture_output=True).returncode!=0
