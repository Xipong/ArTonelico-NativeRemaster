import base64
from html.parser import HTMLParser
import io
import json
from pathlib import Path
import shutil
import subprocess
import sys
import pytest
ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/'tools'))
import hse_sequence_viewer as viewer

def test_sequence_timeline(tmp_path):
    node=shutil.which('node')
    if not node:pytest.skip('requires Node for the exact browser timeline function')
    code=viewer.TIMELINE+r'''
const assert=require('assert');const durations=[3,5,7,11,13,2,4,9,22],total=76;
for(const hz of [30,60,75,120,144,165,240]){
 let previous=-1;for(let sample=0;sample<=hz*3;sample++){
  const ms=sample*1000/hz,s=frameAt(ms,durations,60,false);
  const tick=Math.min(75,Math.floor(ms*60/1000));assert.equal(s.tick,tick);assert(s.frame>=previous);previous=s.frame;
 }
 assert.deepEqual(frameAt(2000,durations,60,false),{frame:8,tick:75,done:true});
}
let tick=0;for(let i=0;i<9;i++){assert.equal(frameAt(Math.ceil(tick*1000000/60)/1000,durations,60,false).frame,i);tick+=durations[i];}
assert.deepEqual(frameAt(-1,durations,60,false),{frame:0,tick:0,done:false});
assert.deepEqual(frameAt(2000,durations,60,true),frameAt((120%76)*1000/60,durations,60,true));
assert.equal(frameAt(76*1000/60,durations,60,false).done,true);
'''
    script=tmp_path/'timeline.js';script.write_text(code);subprocess.run([node,str(script)],check=True)

def test_sequence_preview(tmp_path):
    metadata=dict(format='at1-private-sequence-v1',source_hz=60,width=640,height=448,durations=[3,5,7,11,13,2,4,9,22])
    (tmp_path/'sequence.json').write_text(json.dumps(metadata))
    for i in range(9):(tmp_path/f'gpu-{i}.rgba').write_bytes(bytes((i,0,0,128))*640*448)
    doc=viewer.render(tmp_path)
    node=shutil.which('node')
    if not node:pytest.skip('Node is required to execute the delivered viewer controls')
    class Page(HTMLParser):
        def __init__(self):
            super().__init__();self.elements=[];self.scripts=[];self.current=None;self.script=False
        def handle_starttag(self,tag,attrs):
            attrs=dict(attrs)
            if tag in ('script','img','link'):
                url=attrs.get('src') or attrs.get('href')
                assert not url or url.startswith('data:'), 'viewer must work offline'
            if tag=='script':self.script=True;self.scripts.append('')
            if 'id' in attrs:
                self.current=dict(tag=tag,id=attrs['id'],type=attrs.get('type'),
                                  disabled='disabled' in attrs,textContent='')
                self.elements.append(self.current)
        def handle_endtag(self,tag):
            if tag=='script':self.script=False
            if self.current and self.current['tag']==tag:self.current=None
        def handle_data(self,data):
            if self.script:self.scripts[-1]+=data
            elif self.current:self.current['textContent']+=data
    page=Page();page.feed(doc)
    delivery=tmp_path/'page.json'
    delivery.write_text(json.dumps(dict(elements=page.elements,scripts=page.scripts)))
    result=subprocess.run([node,str(Path(__file__).with_name('hse_sequence_viewer_actions.js')),str(delivery)],
                          check=True,text=True,capture_output=True,timeout=20)
    from PIL import Image
    images=json.loads(result.stdout)
    assert len(images)==9
    for index,url in enumerate(images):
        with Image.open(io.BytesIO(base64.b64decode(url.split(',',1)[1]))) as decoded:
            assert decoded.size==(640,448)
            assert decoded.convert('RGB').getextrema()==((index,index),(0,0),(0,0))
    out=tmp_path/'viewer.html';out.write_text('preserve')
    run=subprocess.run([sys.executable,str(ROOT/'tools/hse_sequence_viewer.py'),str(tmp_path),str(out)],capture_output=True)
    assert run.returncode!=0 and out.read_text()=='preserve'
    metadata['durations']=[True]*9;(tmp_path/'sequence.json').write_text(json.dumps(metadata))
    with pytest.raises(ValueError):viewer.render(tmp_path)
    (tmp_path/'sequence.json').write_bytes(b'x'*8193)
    with pytest.raises(ValueError):viewer.render(tmp_path)
