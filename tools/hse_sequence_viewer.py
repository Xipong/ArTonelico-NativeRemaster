#!/usr/bin/env python3
"""Generate a private offline original-cel sequence viewer, never live interpolation."""
import argparse
import base64
import json
from pathlib import Path
from hse_replay_preview import WIDTH, HEIGHT, png_rgb

# The same function is exercised by Node in the synthetic timing test.
TIMELINE = '''function frameAt(ms,durations,hz,loop){
 const total=durations.reduce((a,b)=>a+b,0);
 const raw=Math.floor(Math.max(0,ms)*hz/1000);
 const done=!loop&&raw>=total;
 const tick=loop?raw%total:Math.min(total-1,raw);
 let frame=0,start=0;while(frame+1<durations.length&&tick>=start+durations[frame])start+=durations[frame++];
 return {frame,tick,done};
}'''

def render(directory):
    with (directory/'sequence.json').open('rb') as f:
        metadata=f.read(8193)
    if len(metadata)>8192:raise ValueError('oversized sequence metadata')
    manifest=json.loads(metadata)
    if manifest.get('format')!='at1-private-sequence-v1' or manifest.get('source_hz')!=60 or manifest.get('width')!=WIDTH or manifest.get('height')!=HEIGHT:
        raise ValueError('unsupported sequence fixture')
    durations=manifest.get('durations')
    if not isinstance(durations,list) or len(durations)!=9 or any(type(d) is not int or not 0<d<600 for d in durations) or sum(durations)>=3600:
        raise ValueError('invalid bounded source durations')
    frames=[]
    for i in range(9):
        with (directory/f'gpu-{i}.rgba').open('rb') as f:raw=f.read(WIDTH*HEIGHT*4+1)
        if len(raw)!=WIDTH*HEIGHT*4:raise ValueError('wrong readback size')
        rgb=bytearray(WIDTH*HEIGHT*3)
        for p in range(WIDTH*HEIGHT):rgb[p*3:p*3+3]=raw[p*4:p*4+3]
        frames.append('data:image/png;base64,'+base64.b64encode(png_rgb(rgb)).decode('ascii'))
    data=json.dumps(dict(durations=durations,hz=60,frames=frames)).replace('<','\\u003c')
    return '''<!doctype html><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>Private original sequence viewer</title>
<style>body{font:16px system-ui;background:#111827;color:#e5e7eb;margin:24px}main{max-width:850px;margin:auto}button,label{font:inherit;padding:8px;margin:4px}canvas{width:100%;max-width:640px;image-rendering:pixelated;background:#000;border:1px solid #64748b}.warn{color:#fbbf24}p{line-height:1.5}</style>
<main><h1>B01_01INI: isolated replay</h1><p class="warn">Private game-derived images. Do not publish this HTML.</p><p>B01_01INI nine cels and source duration ticks, rendered through the compute GS fixture. Display refresh does not advance the source timer. No live gameplay or interpolation. RGB shown opaque.</p>
<button id="play" disabled>Play</button><button id="restart" disabled>Restart</button><button id="previous" disabled>Previous cel</button><button id="next" disabled>Next cel</button><label><input type="checkbox" id="loop">Preview loop (not source behavior)</label><p id="status">Loading local images…</p><canvas id="view" width="640" height="448"></canvas><p>Default playback ends on the final cel, matching the tested source clamp. Hidden tabs pause rather than silently advancing. Frame stepping is a viewer control, not an input sent to the game.</p></main>
<script>
''' + TIMELINE + '\nconst data=' + data + ''';
const ctx=document.getElementById('view').getContext('2d'),status=document.getElementById('status'),play=document.getElementById('play'),loop=document.getElementById('loop');
let images=[],elapsed=0,start=0,playing=false,last=-1,generation=0;
function current(now){return elapsed+(playing?now-start:0);}
function paint(now){const state=frameAt(current(now),data.durations,data.hz,loop.checked);if(last!==state.frame){ctx.clearRect(0,0,640,448);ctx.drawImage(images[state.frame],0,0);last=state.frame;}
 status.textContent=`Cel ${state.frame+1}/9 · source tick ${state.tick}/${data.durations.reduce((a,b)=>a+b,0)} · ${data.hz} source ticks/s`;
 if(state.done&&playing){elapsed=current(now);playing=false;play.textContent='Play';}return state;}
function pause(now){++generation;if(playing){elapsed=current(now);playing=false;play.textContent='Play';}}
function animate(now,token){if(token!==generation||!playing)return;paint(now);if(playing)requestAnimationFrame(next=>animate(next,token));}
function step(delta){const now=performance.now(),state=paint(now);pause(now);const frame=Math.max(0,Math.min(8,state.frame+delta));elapsed=Math.ceil(data.durations.slice(0,frame).reduce((a,b)=>a+b,0)*1000000/data.hz)/1000;paint(now);}
Promise.all(data.frames.map(src=>new Promise((resolve,reject)=>{const image=new Image();image.onload=()=>resolve(image);image.onerror=reject;image.src=src;}))).then(loaded=>{images=loaded;document.querySelectorAll('button').forEach(b=>b.disabled=false);paint(performance.now());}).catch(()=>{status.textContent='Cannot decode local preview images';});
play.onclick=()=>{const now=performance.now();if(playing){pause(now);return;}if(frameAt(elapsed,data.durations,data.hz,false).done)elapsed=0;playing=true;start=now;play.textContent='Pause';const token=++generation;requestAnimationFrame(next=>animate(next,token));};
document.getElementById('restart').onclick=()=>{const now=performance.now();pause(now);elapsed=0;paint(now);};
document.getElementById('previous').onclick=()=>step(-1);document.getElementById('next').onclick=()=>step(1);loop.onchange=()=>{if(images.length)paint(performance.now());};
document.addEventListener('visibilitychange',()=>{if(document.hidden)pause(performance.now());});
</script>'''

def main():
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('readback_directory',type=Path);parser.add_argument('output_html',type=Path);args=parser.parse_args()
    document=render(args.readback_directory)
    output=args.output_html.open('x',encoding='utf-8')
    try:
        with output:output.write(document)
    except BaseException:
        args.output_html.unlink(missing_ok=True);raise
    print('Private sequence viewer created; do not upload or commit it.')
if __name__=='__main__':main()
