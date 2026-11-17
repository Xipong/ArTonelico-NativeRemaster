"""Optional offscreen test, using complete production WGSL plus a test entrypoint.
Requires wgpu-py. Software adapters establish sampling parity, not game FPS.
"""
from pathlib import Path
from array import array
from wgpu.utils.compute import compute_with_buffers
shader = (Path(__file__).resolve().parents[1] / 'upstream/runtime/runtime/src/gs/gpu/gs.wgsl').read_text()
shader += '''
@compute @workgroup_size(1)
fn main(@builtin(global_invocation_id) gid: vec3<u32>) {
 var s: Setup; s.hd=0u; s.tw=1u; s.th=1u;
 s.modes=1u<<24u | 1u<<26u;
 let i=gid.x;
 if (i<4u) { scratch[i]=sample_hd(s,f32(i%2u),f32(i/2u)); }
 else if (i==4u) { scratch[i]=hd_tap(s,-1,-1); }
 else if (i==5u) { scratch[i]=hd_tap(s,99,99); }
 else { s.flags=F_BILINEAR; scratch[i]=sample_hd(s,1.0,1.0); }
}
'''
rgba=[0x00102030,0x40405060,0x80708090,0xffa0b0c0]
def swap(v): return (v&0xff00ff00)|((v&255)<<16)|((v>>16)&255)
# Bilinear blends four channels separately; production blend4 rounds to nearest.
for fmt in (4,5):
    packed=rgba if fmt==4 else [swap(x) for x in rgba]
    data=array('I',[8,2,2,0,0,2,2,fmt]+packed)
    out=list(compute_with_buffers({3:data},{5:(7,'I')},shader,n=7)[5])
    expected=rgba+[rgba[0],rgba[-1],0x70586878]
    assert out==expected,(fmt,[hex(x) for x in out],[hex(x) for x in expected])
print('complete WGSL RGBA/BGRA nearest/clamp/bilinear sampling PASS')
