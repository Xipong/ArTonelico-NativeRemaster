#!/usr/bin/env python3
"""Offscreen CT16->CT24 painter replay; no historical log is required.

--slice DIR: 32 consecutive draw(State, Vertex[2], 2) calls in ONE actual
vblank, plus zero or more load_clut calls in their original order. Recorder
owns the boundary: no other operations, native-only pixels or pending work.
Raw little-endian x86-64 events.bin ABI: 'L'+u64 tex0+u64 texclut, or
'D'+u32 g_setup_generation+native gs::State+two gs::Vertex. before/after.vram
are complete interleaved sample storage (4 MiB * scale²), before/after.clut
are each the active 512 raw u32 words. manifest.json requires only vblank,
gs_hpp_sha256 and sha256 (all five binary filenames). This is a cold-cache
compute replay, not a full frame or a performance measurement.

Raster batch positions are 1-based triggering event indices (N+1 = drain);
scalar ends the batch AFTER D, normal usually before the triggering L/D.
The forensic schedule is calibrated at observed production cuts before force-one
is admitted. It keeps kick order, hoists CLUT reads and freezes texture
reads at each batch start. Changes are measured against BOTH real endpoints.
--probe-before-event N is repeatable: insert a boundary BEFORE original event N.
A pass/fail diagnoses that schedule/input only, not a general minimum.
--capture-trace checks and replays the live capture's canonical raster cuts
separately from the cold natural schedule; it does not replay native-only pixels.
--audit-draws checks per-draw VRAM changes with extra submits/readbacks.
--near-negative changes one CBP bit on the final CLUT load, not the painter.
--inspect alone examines the separate historical V14 log; --smoke serializes
invented slices with scalar-generated endpoints (not independent retail data).
"""
import argparse
import csv
import fcntl
import hashlib
import io
import json
from math import isqrt
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
W = Path('/home/xipong/agent-work-main')
EVIDENCE = W / 'logs/agent-runs/at-vfx-frame27380-3646843f2ad04af295b02ded5bdd4165/kept/out/vfx-evidence.zip'
LOG_SHA = 'f0ea91c3be2708ce3acfdf8253e97e63bc874a524e093cac7fe29ed355efb957'
GPU = ROOT / 'upstream/runtime/runtime/src/gs/gpu'
WINDOW_LOCK = Path('/home/xipong/.hermes/cache/scratch/at1-render-route-window.lock')


def require(ok, reason):
    if not ok:
        raise RuntimeError(reason)


def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def witness(path):
    with ZipFile(path) as outer, ZipFile(io.BytesIO(outer.read('probe-evidence.zip'))) as inner:
        raw = inner.read('native.log')
    require(hashlib.sha256(raw).hexdigest() == LOG_SHA, 'wrong historical native.log')
    lines = raw.decode().splitlines()
    text = '\n'.join(lines)
    def fields(pattern):
        match = re.search(pattern,text)
        if match is None:
            raise ValueError(f'missing bench record: {pattern}')
        return match.groups()
    frame, game = map(int, fields(r'capturing the chip work of vblank (\d+) \(game frame (\d+)\)'))
    submits, commands, cluts, rasters = map(int, fields(
        r'\[bench\] (\d+) submits, (\d+) commands:[^\n]*?load_clut (\d+) display \d+ raster (\d+)'))
    endpoint, = fields(r'\[bench\] memory after the frame: hash ([\da-f]+)')
    rows = {}
    for line in lines:
        m = re.fullmatch(r'\[bench-run\] (\d+)\.(\d+) raster us [\d.]+ (.*)', line)
        if m:
            parts = m[3].split()
            rows[int(m[1]), int(m[2])] = dict(zip(parts[::2], map(int, parts[1::2]), strict=True))
    sprites = {k:v for k,v in rows.items() if (v['prims'],v['sprite'],v['tpsm']) == (1,1,2)}
    runs = []
    for submit,index in sorted(sprites):
        if not runs or (runs[-1]['submit'],runs[-1]['last']+2)!=(submit,index):
            runs.append(dict(submit=submit,first=index,last=index,count=1))
        else:
            runs[-1]['last'] = index
            runs[-1]['count'] += 1
    # The historical "glow" bench name refers only to >=400-tile all-sprite
    # rasters; its time is not an isolated measurement of the CT16 workload.
    selected_by_glow = sum(v['tiles']>=400 for v in sprites.values())
    fragment = [sprites[0,n] for n in range(7,70,2)]
    require(len(rows)==rasters and len(sprites)==1838 and all(
        (v['fpsm'],v['tex'],v['blend'],v['bilinear'],v['ztest'],v['zwrite'])==(1,1,1,1,1,0)
        for v in sprites.values()), 'wrong CT16 witness')
    return dict(vblank=frame, game_frame=game, raster_commands=len(rows), ct16_single_sprite=len(sprites),
                commands=commands, clut_commands=cluts, submits=submits, final_frame_vram_fnv=endpoint,
                slice='submit 0, raster 7..69 step 2', draws=len(fragment), log_sha256=LOG_SHA,
                ct16_runs=runs, ct16_selected_by_glow_filter=selected_by_glow,
                nearest_interruption=dict(command='0.1843', **rows[0,1843]),
                v14_replay_ms={k:float(fields(r'\[bench\] '+re.escape(k)+r'\s+([\d.]+) ms per frame')[0])
                               for k in ('everything','raster only','clut only','raster, sprite-only runs (glow) only')},
                contains_replay_payload=False)


PAYLOADS = ('before.vram','after.vram','before.clut','after.clut','events.bin')


def admit(folder):
    m = json.loads((folder/'manifest.json').read_text())
    require(type(m['vblank']) is int and 0 <= m['vblank'] < 2**64, 'invalid actual vblank')
    require(m['gs_hpp_sha256']==digest(GPU.parent/'gs.hpp'), 'GS record ABI source mismatch')
    size = (folder/'before.vram').stat().st_size
    scale = isqrt(size//(4<<20))
    require(scale and size==(4<<20)*scale**2, 'invalid VRAM sample grid')
    require(m.get('scale',scale)==scale, 'manifest/sample grid disagreement')
    for name in PAYLOADS:
        p = folder/name
        length = p.stat().st_size
        require((0<length<=1024*1024 if name=='events.bin' else length==(2048 if name.endswith('.clut') else size)), f'{name}: size')
        require(digest(p)==m['sha256'][name], f'{name}: checksum')
    return m,scale


def captured_schedule(path, folder, manifest):
    """Map recorded canonical emissions to exact L/D replay event positions."""
    require(manifest['format']=='AT1-CT16-local-v1' and (manifest['state_bytes'],manifest['vertex_bytes'])==(2536,40),
            'unsupported trace ABI')
    raw = (folder/'events.bin').read_bytes()
    offset=event=0
    emitted=[]; clipped=[]; appended=[]; closed=False; live_rasters=live_cluts=0
    sha=digest(path)
    capture_cluts=0
    geometry={}
    with path.open(newline='') as f:
        for row in csv.DictReader(f, delimiter='\t'):
            kind=row['event']
            if row['phase']=='observe':
                live_rasters += kind=='raster'
                live_cluts += kind=='load_clut'
                continue
            require(row['phase']=='capture' and int(row['vblank'])==manifest['vblank'], 'trace vblank mismatch')
            a,b,c,d=(int(row[k]) for k in 'abcd')
            if kind=='source-L':
                require(raw[offset:offset+17]==struct.pack('<cQQ',b'L',a,b), 'trace CLUT event mismatch')
                offset+=17; event+=1
            elif kind=='source-D':
                ordinal=int(row['source_draw_ordinal'])
                require(ordinal==manifest['first_ordinal']+a-1 and raw[offset:offset+5]==struct.pack('<cI',b'D',b),
                        'trace draw event mismatch')
                # The admitted gs.hpp hash binds this little-endian State ABI.
                state=offset+5
                prim,prmode,cont=struct.unpack_from('<3Q',raw,state)
                attr=prim if cont&1 else (prim&7)|(prmode&~7)
                ctx=state+8*(19+13*(attr>>9&1))
                xy,_,_,sc=struct.unpack_from('<4Q',raw,ctx+8*4)
                def axis(pos, origin, scissor):
                    a,b=sorted(struct.unpack_from('<I',raw,state+2536+at+pos)[0]-origin for at in (0,40))
                    low,high=(a+15)//16,(b+15)//16-1  # logical GS samples, before scissor
                    return (a,b), (low,high), (max(0,low,scissor&2047),min(2047,high,scissor>>16&2047))
                x,y=axis(0,xy&65535,sc),axis(4,xy>>32&65535,sc>>32)
                geometry[event+1]=dict(geometry_16ths=[*x[0],*y[0]],logical_samples=[*x[1],*y[1]],
                                       scissored_samples=[*x[2],*y[2]])
                offset+=5+manifest['state_bytes']+2*manifest['vertex_bytes']; event+=1
            elif kind=='end-boundary': closed=True
            elif kind=='no-coverage': clipped.append(event)
            elif kind=='append-shape': appended.append(event)
            elif kind=='emit-raster': emitted.append({'event':event+closed,'prims':d})
            elif kind=='load_clut': capture_cluts+=1
    require(offset==len(raw) and closed and emitted and sum(b['prims'] for b in emitted)==len(appended), 'incomplete captured trace')
    def empty(box): return box[0]>box[1] or box[2]>box[3]
    require(clipped==[i for i,g in geometry.items() if empty(g['scissored_samples'])], 'trace geometry disagrees with GS coverage')
    cuts=sorted({b['event'] for b in emitted if 1<b['event']<=event})
    return dict(sha256=sha,split_before_event=cuts,raster_batches=emitted,clipped_draw_events=clipped,admitted_draw_events=appended,
                clipped_geometry=[dict(event=i,**geometry[i]) for i in clipped],
                empty_before_scissor=[i for i in clipped if empty(geometry[i]['logical_samples'])],
                emptied_by_scissor=[i for i in clipped if not empty(geometry[i]['logical_samples'])],
                live_capture_clut_dispatches=capture_cluts,
                previous_live_vblank=manifest['observed_vblank'],previous_live_trace_raster_rows=live_rasters,
                previous_live_trace_clut_rows=live_cluts,native_scene_in_live_capture=bool(manifest['pc_scene']))


def only(text,old,new):
    require(text.count(old)==1, 'harness source anchor changed: '+old)
    return text.replace(old,new)


def staged(source):
    # Only the disposable test TU is instrumented. No change to runtime sources.
    # Production always takes its own scheduling/texture paths. Headless stock
    # init ignores PS2_SCALE, so inject the captured grid BEFORE allocation.
    text=only(source, 'int requested_scale = 1;', 'int requested_scale = ct16::scale;')
    # Keep the original lattice, full snapshot span and binding offsets. If
    # the adapter cannot bind production scratch, omit the two presentation-only
    # fields; the staged submit refuses anything that could touch those slots.
    text=only(text, 'const auto required = native_video::resources(requested_scale);', '''auto required = native_video::resources(requested_scale);
    const auto storage_cap = std::min(g_video_limits.maxStorageBufferBindingSize, g_video_limits.maxBufferSize);
    if (required.scratch > storage_cap && required.vram <= storage_cap) {
        if (target) throw std::runtime_error("presentation forbidden on replay scratch");
        ct16::compact_scratch = true;
        required.scratch = required.vram;
    }''')
    text=only(text, 'if (!native_video::supports_scale(requested_scale, g_video_limits.maxStorageBufferBindingSize, g_video_limits.maxBufferSize)) {',
        'if (!requested_scale || required.vram > storage_cap || required.scratch > storage_cap) {')
    text=only(text, '(static_cast<std::uint64_t>(g_copy_words) + 2ull * g_field_words) * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc',
        'required.scratch, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc')
    anchor='void submit(WGPUTextureView present_view, std::uint64_t present_frame, ReadbackCopy readback) {'
    text=only(text,anchor,anchor+'''
    if (ct16::compact_scratch) {
        const auto check=[](bool ok) { if (!ok) throw std::runtime_error("command exceeds draw-only scratch contract"); };
        check(!present_view && !readback.source && !g_pc_scene);
        for (const auto &c : g_commands) {
            const auto &p=g_param_records.at(c.param);
            const auto n=std::uint64_t(g_scale)*g_scale;
            check(c.pipeline==kLoadClut || c.pipeline==kSnapshot || c.pipeline==kRaster || c.pipeline==kDecode);
            if (c.pipeline==kSnapshot) check(std::uint64_t(p[0])*n + p[1] <= g_copy_words);
            if (c.pipeline==kRaster) check(p[5]<=p[6] && std::uint64_t(p[6]-p[5])*n <= g_copy_words);
        }
    }''')
    text=only(text, '    if (minx > maxx || miny > maxy) {\n        draw_native_unclipped',
                    '    if (minx > maxx || miny > maxy) {\n        ct16::clipped = true;\n        draw_native_unclipped')
    text=only(text, '    else append_batch_shape(b,rec);',
                    '    else append_batch_shape(b,rec);\n    ct16::appended = true;')
    anchor='note_raster(prims, lists.tiles, lists.total, snapshot);'
    text=only(text,anchor,'ct16::batches.push_back({ct16::event,prims,lists.tiles,snapshot,ct16::active ? kWhyName[g_why] : ct16::boundary});\n    '+anchor)
    # Only the specific palette queue-order check and texture RAW cuts are
    # removable. Unknown flush sites still reach emit_all, which refuses.
    anchor='if ((!op.clut && !op.rect_unaliased) || op.range.hi > kMemorySize || batch_conflict(op.range, op.clut)) emit_all();'
    text=only(text,anchor,anchor.replace(' emit_all();',
        ' { if(!ct16::forensic || !op.clut || op.range.hi>kMemorySize) emit_all(); }'))
    for condition in ('if (written(tex) && cache.mip_top)', 'if (!exact_ok || !exact_join())',
                      'g_why = frame ? (same ? kWhyUnder : kWhyOverlap) : kWhyZ;'):
        i=text.index(condition); j=text.index('emit_all();',i)+len('emit_all();')
        block=text[i:j]; require(len(block)<600,'unexpected draw barrier source')
        text=only(text,block,block.replace('emit_all();','if(!ct16::forensic || g_why==kWhyZ) emit_all();'))
    anchor='void emit_all() {'
    text=only(text,anchor,anchor+'\n    ct16::model(!ct16::forensic || !ct16::active || g_batch.prims.empty(),"unmodelled production barrier site");')
    anchor='std::uint32_t snapshot_batch(std::uint32_t prims, std::uint32_t &lo, std::uint32_t &hi) {'
    return only(text,anchor,anchor+'''
    if(ct16::forensic) {
        ct16::model(g_assigned.empty() && g_decodes.empty() && !g_title_backdrop.batch,"unmodelled decoded or native texture");
        lo=0; hi=kMemorySize/4; const auto words=hi*g_scale*g_scale;
        dispatch_linear(kSnapshot,words,push_params({lo,words})); return words;
    }''')


def difference(ref,actual,scale):
    import numpy as np
    require(ref.stat().st_size==actual.stat().st_size, 'readback length')
    a=np.memmap(ref,mode='r',dtype='<u4'); b=np.memmap(actual,mode='r',dtype='<u4')
    count=logical=0; examples=[]; samples=scale*scale
    for start in range(0,len(a),65536*samples):
        x=a[start:start+65536*samples]; z=b[start:start+len(x)]; mask=x!=z
        count+=int(mask.sum()); logical+=int(mask.reshape(-1,samples).any(axis=1).sum())
        if count and len(examples)<4:
            for i in np.flatnonzero(mask)[:4-len(examples)]:
                examples.append(dict(word=(start+int(i))//samples, sample=(start+int(i))%samples,
                                     reference=f'{x[i]:08x}',actual=f'{z[i]:08x}'))
    return dict(different_u32=count,different_logical_words=logical,examples=examples)


def run(args):
    if args.inspect:
        print(json.dumps({'historical':witness(args.evidence)}), flush=True)
        return
    from run_pc_scene_wgpu import R, painter_sources
    from gs_date24_native import COMPILER, WGPU, POWERSHELL, winpath
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env.update(XDG_RUNTIME_DIR=str(obj),XDG_CACHE_HOME=str(obj/'cache'),PS2_GPU_BACKEND='vulkan',
               PS2_TILE_THREAD='0',PS2_GPU_SUBMIT_THREAD='0')
    if args.windows:
        sdk, cxx = WGPU, str(COMPILER)
        patharg = winpath
        env.update(TEMP=winpath(obj), TMP=winpath(obj))
        forward = {'TEMP', 'TMP', *(k for k in env if k.startswith('PS2_'))}
        env['WSLENV'] = ':'.join([k for k in env.get('WSLENV', '').split(':') if k and not k.startswith('PS2_')
                                  and k.split('/')[0] not in forward | {'PATH'}] + sorted(forward))
        library = sdk/'lib/libwgpu_native.dll.a'
        links = ['-static-libgcc','-static-libstdc++','-luser32','-lsynchronization']
    else:
        env['PS2_GPU_FALLBACK']='1'  # the renderer tests presence, not value
        sdk = Path(os.environ.get('AT1_LINUX_WGPU_ROOT', W/'toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1'))
        cxx, patharg = os.environ.get('CXX','clang++'), str
        library = sdk/'lib/libwgpu_native.so'
        links = ['-pthread','-Wl,-rpath,'+str(library.parent)]
    expected = admit(args.slice) if args.slice else None
    trace = captured_schedule(args.capture_trace,args.slice,expected[0]) if args.capture_trace and expected else None
    shader_sha = digest(GPU/'gs.wgsl')
    sources = painter_sources(obj)[1:]
    bounds=obj/'boundaries.cpp'
    bounds.write_text('#include <cstdint>\nnamespace ct16 { extern std::uint64_t frame; }\n'+only(bounds.read_text(),'std::uint64_t frame_count(){return 0;}',
        'std::uint64_t frame_count(){return ::ct16::frame;}'))
    fixture = ROOT/'tests/ct16_effect_replay.cpp'
    flags = ['-std=c++20','-O1','-ffp-contract=off','-DPS2_GPU','-ffunction-sections','-fdata-sections',
             *['-I'+patharg(p) for p in (GPU,R/'src',R/'include',R.parent/'engine/include',ROOT/'native',sdk/'include')]]
    objects = []
    for src in sources:
        target = obj/(src.name+'.o')
        subprocess.run([cxx,*flags,'-c',patharg(src),'-o',patharg(target)],check=True,env=env,timeout=240)
        objects.append(patharg(target))
    def build(name, source):
        # Stage only gpu.cpp; resolve its local includes against the same checkout in both legs.
        content = source.read_bytes()
        frozen = obj/(name+'-gpu.cpp')
        frozen.write_text(staged(content.decode()))
        binary = obj/('ct16-'+name+('.exe' if args.windows else ''))
        subprocess.run([cxx,*flags,'-DCT16_REPLAY_GPU_CPP='+json.dumps(patharg(frozen)),patharg(fixture),*objects,
                        '-Wl,--gc-sections',patharg(library),*links,'-o',patharg(binary)],
                       check=True,env=env,timeout=240)
        return binary, hashlib.sha256(content).hexdigest()
    batch = build('batch',GPU/'gpu.cpp')
    legs={'scalar':batch, 'normal':batch}
    if args.baseline_gpu:
        legs['baseline']=build('baseline',args.baseline_gpu)
    operands=obj/'scalar-operands.bin'
    def invoke(binary,folder,mode,base,scale,frame,cuts=()):
        command=[patharg(binary),patharg(folder) if isinstance(folder,Path) else folder,
                 mode,patharg(base),str(scale),str(frame),patharg(operands),*map(str,cuts)]
        def child(cmd):
            return subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=240)
        if args.windows:
            quote = lambda s: "'" + s.replace("'", "''") + "'"
            script = "$ErrorActionPreference='Stop'; $env:PATH=" + quote(winpath(sdk/'lib')) + "+';'+$env:PATH; & "
            script += ' '.join(map(quote, command)) + '; exit $LASTEXITCODE'
            with WINDOW_LOCK.open('rb') as lock:
                fcntl.flock(lock, fcntl.LOCK_EX)
                proc=child([POWERSHELL,'-NoProfile','-NonInteractive','-Command',script])
        else:
            proc=child(command)
        print(proc.stderr, file=sys.stderr, end='')
        proc.check_returncode()
        result=json.loads(proc.stdout.splitlines()[-1])
        result['adapter_log']=[line for line in proc.stderr.splitlines() if ' on Vulkan' in line]
        if 'refused' in result:
            result['diagnostics']=[line for line in proc.stderr.splitlines() if line.startswith('ct16 proof decline:')]
        elif args.windows:
            require(not result['software_adapter'], 'Windows hardware replay selected a software adapter')
        return result
    cases=[(args.slice.resolve(),expected)] if expected else []
    if not args.slice:
        for name,scale,frame in [('synthetic',1,11),('synthetic-alias',1,19),('synthetic-feedback',1,41),('synthetic-inert',2,73),('synthetic-depth',2,97)]:
            folder=obj/name; folder.mkdir()
            invoke(batch[0],'--'+name,'scalar',folder,scale,frame)
            (folder/'manifest.json').write_text(json.dumps(dict(vblank=frame,gs_hpp_sha256=digest(GPU.parent/'gs.hpp'),
                sha256={k:digest(folder/k) for k in PAYLOADS})))
            cases.append((folder,admit(folder)))
    all_ok=True; outcomes={}
    for folder,(manifest,scale) in cases:
        frame=manifest['vblank']; counts={}; endpoints={}
        checks={}
        deltas={k:difference(folder/('before.'+k),folder/('after.'+k),scale if k=='vram' else 1) for k in ('vram','clut')}
        cuts=args.probe_before_event or ([] if expected else {'synthetic-alias':[63],'synthetic-feedback':[32]}.get(folder.name,[]))
        modes=dict(legs); calibrated=False
        if args.audit_draws: modes['scalar-audit']=batch
        scheduled={'observed':batch, 'force-one':batch}
        if cuts: scheduled['probe']=batch
        if trace: scheduled['recorded']=batch
        if args.near_negative: scheduled['near-negative']=batch
        for mode,(binary,sha_gpu) in (modes | scheduled).items():
            if mode in ('force-one','probe','near-negative') and not calibrated:
                counts[mode]={'refused':'forensic model not validated at observed production cuts'}; continue
            if mode not in modes and not all(endpoints.get(k,False) for k in modes):
                counts[mode]={'refused':'production endpoint mismatch'}; continue
            base=obj/('result-'+mode)
            schedule=cuts if mode=='probe' else []
            if mode=='observed':
                normal=counts['normal']; end=normal['draws']+normal['loads']+1
                schedule=sorted({b['event'] for b in normal['raster_batches'] if 1<b['event']<end})
            if mode=='recorded' and trace: schedule=trace['split_before_event']
            stats=invoke(binary,folder,mode,base,scale,frame,schedule)
            if mode in ('observed','probe','recorded'): stats['split_before_event']=schedule
            counts[mode]=stats
            if 'refused' in stats: continue
            stats['gpu_cpp_sha256']=sha_gpu
            diffs={}; hashes={}
            for k in ('vram','clut'):
                p=base.with_suffix('.'+k)
                diffs[k]=difference(folder/('after.'+k),p,scale if k=='vram' else 1)
                hashes[k]=digest(p); p.unlink()
            stats.update(vs_captured_after=diffs,endpoint_sha256=hashes)
            matches=all(hashes[k]==manifest['sha256']['after.'+k] for k in hashes)
            stats['matches_endpoint']=matches
            if mode in modes: endpoints[mode]=matches
            if mode=='observed':
                pairs=lambda leg: [(b['event'],b['prims']) for b in leg['raster_batches']]
                calibrated=matches and pairs(stats)==pairs(counts['normal'])
        ok=all(endpoints.get(k,False) for k in modes); all_ok &= ok
        if 'scalar_step_different_u32' in counts.get('scalar-audit',{}):
            audit=counts['scalar-audit']
            checks['no_canonical_vram_change_in_any_admitted_draw']=all(not d['different_u32'] for d in audit['scalar_step_different_u32'])
        if trace:
            recorded=counts['recorded']
            checks['matches_recorded_canonical_raster_schedule']=(recorded.get('matches_endpoint',False) and
                [{k:b[k] for k in ('event','prims')} for b in recorded['raster_batches']]==trace['raster_batches'] and
                all(recorded[k]==trace[k] for k in ('clipped_draw_events','admitted_draw_events')))
            all_ok &= checks['matches_recorded_canonical_raster_schedule']
        if args.near_negative:
            red=counts['near-negative'].get('vs_captured_after',{})
            checks['near_negative_detected_only_in_clut']=bool(red and not red['vram']['different_u32'] and red['clut']['different_u32'])
            all_ok &= counts['force-one'].get('matches_endpoint',False) and checks['near_negative_detected_only_in_clut']
        if args.require_reduction:
            control='baseline' if args.baseline_gpu else 'scalar'
            all_ok &= 0<counts['normal']['rasters']<counts[control]['rasters']
        report=dict(vblank=frame,scale=scale,captured_before_vs_after=deltas,production_endpoints_match=ok,forensic_calibrated=calibrated,
                    inputs=manifest['sha256'],gs_hpp_sha256=manifest['gs_hpp_sha256'],gs_wgsl_sha256=shader_sha,
                    checks=checks,runs=counts,native_scene_pixels_tested=False)
        if trace: report['live_capture_trace']=trace
        outcomes[folder.name]=report
        print(json.dumps(dict(scope='private captured slice' if expected else 'synthetic',case=str(folder),**report)),flush=True)
    require(all_ok,'production endpoint or requested proof check failed; see per-leg results above')
    if not expected:
        pos,alias,feedback,inert=(outcomes[k] for k in ('synthetic','synthetic-alias','synthetic-feedback','synthetic-inert'))
        for rec,normal_rasters,loads in [(pos,1,32),(alias,2,32),(feedback,2,0),(inert,1,0)]:
            runs=rec['runs']; require(runs['scalar']['rasters']==32 and runs['normal']['rasters']==normal_rasters and
                runs['normal']['loads']==loads and runs['force-one']['rasters']==1,'synthetic schedule')
            if rec is not inert: require(rec['captured_before_vs_after']['vram']['different_u32']>0,'inert positive control')
            for k in ('vram','clut'):
                d=runs['force-one']['vs_captured_after'][k]['different_u32']
                require((d>0)==((rec is alias and k=='clut') or (rec is feedback and k=='vram')),'synthetic forensic endpoint')
                if 'probe' in runs: require(not runs['probe']['vs_captured_after'][k]['different_u32'],'restored cut did not match')
        negative=outcomes['synthetic-depth']
        require(negative['runs']['observed'].get('refused')=='unmodelled depth or target alias' and
                'refused' in negative['runs']['force-one'],'unknown depth dependency did not refuse')
        require(not any(v['different_u32'] for v in inert['captured_before_vs_after'].values()),'expected no-op slice')


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__,formatter_class=argparse.RawDescriptionHelpFormatter)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--inspect',action='store_true'); mode.add_argument('--smoke',action='store_true'); mode.add_argument('--slice',type=Path)
    parser.add_argument('--evidence',type=Path,default=EVIDENCE)
    parser.add_argument('--baseline-gpu',type=Path,help='Compare normal paths with the previous gpu.cpp; headers and shaders unchanged')
    parser.add_argument('--probe-before-event',action='append',type=int,help='additional forensic schedule: split before this 1-based event (repeatable, --slice only)')
    parser.add_argument('--require-reduction',action='store_true')
    parser.add_argument('--windows',action='store_true',help='Use the locked Windows/Vulkan hardware-only headless test')
    parser.add_argument('--capture-trace',type=Path,help='trace.tsv accompanying the exact --slice')
    parser.add_argument('--audit-draws',action='store_true')
    parser.add_argument('--near-negative',action='store_true')
    args = parser.parse_args()
    if args.inspect and args.require_reduction:
        parser.error('--inspect does not run WGPU')
    if (args.probe_before_event or args.capture_trace or args.audit_draws or args.near_negative) and not args.slice:
        parser.error('capture trace, audit, near-negative and probe options require --slice')
    run(args)
