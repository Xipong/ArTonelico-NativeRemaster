import importlib.util,json,sys,types,zipfile
from pathlib import Path
import pytest
from PIL import Image
ROOT=Path(__file__).resolve().parents[1]
spec=importlib.util.spec_from_file_location('probe_native_window',ROOT/'tools/probe_native.py');module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)

@pytest.mark.parametrize('case,expected',[('native',0),('live-status',0),('missing-frame',2),('software-fallback',2),
    ('wide-no-hit',2),('wide-hit',0),('wide-mixed',2),('wide-movie',0),('wide-movie-stretch',2),('skip-no-cleanup',2),('skip-cleanup',0),('timing-ok',0),('timing-missing',2),
    ('present-ok',0),('present-missing',2),('present-truncated',2),('present-wrong-source',2)])
def test_private_native_window_requires_real_capture_and_gpu_owner(tmp_path,monkeypatch,case,expected):
    out=tmp_path/'out';out.mkdir()
    runner,elf,index=[tmp_path/n for n in ['owned.exe','game.elf','disc.at1layout']]
    for p in [runner,elf,index]:p.write_bytes(b'fixture boundary')
    monkeypatch.setenv('AGENT_OUT_DIR',str(out));monkeypatch.setenv('AGENT_RUN_DIR',str(tmp_path))
    monkeypatch.setattr(sys,'argv',['probe','--runner',str(runner),'--elf',str(elf),'--disc',str(index),
        '--native-window','--paced','--frames','600','--resolution','1600x900'])
    monkeypatch.setenv('PS2_SCALE','4');monkeypatch.setenv('PS2_RENDER_PERCENT','75')
    if case=='native':sys.argv.extend(['--render-percent','150'])
    if case=='live-status':sys.argv.extend(['--scale','2'])
    if case.startswith('wide-'):sys.argv.append('--widescreen')
    if case.startswith('skip-'):sys.argv.extend(['--skip-opening','--require-opening-skip'])
    if case.startswith('timing-'):sys.argv.append('--frame-timing')
    if case.startswith('present-'):sys.argv.extend(['--present-at','120','--present-at','80','--present-at','120'])
    live_status=out/'live.json'
    if case=='live-status':sys.argv.extend(['--live-status',str(live_status)])
    monkeypatch.setattr(module.subprocess,'check_output',lambda cmd,**kw:cmd[-1]+'\n')
    def run(cmd,**kw):
        assert cmd[0].endswith('powershell.exe')
        cfg=json.loads(Path(cmd[-1]).read_text());env=cfg['environment']
        if case=='live-status':assert cfg['live_status']==str(live_status)
        else:assert 'live_status' not in cfg
        assert '--window' in cfg['command_line'] and '--frames-dir' not in cfg['command_line']
        assert env['PS2_GS_BACKEND']=='' and env['PS2_GS']=='gpu' and env['PS2_NO_LIMIT']=='0'
        assert env['PS2_WINDOW_WIDTH']=='1600' and env['PS2_WINDOW_HEIGHT']=='900'
        if case=='live-status':assert env['PS2_SCALE']=='2' and 'PS2_RENDER_PERCENT' not in env
        else:assert env['PS2_RENDER_PERCENT']==('150' if case=='native' else '100') and 'PS2_SCALE' not in env
        backend='SDL' if case=='software-fallback' else 'WebGPU'
        log=f'[window] presenting through {backend}\n[ee] halted: frame limit reached\n[ee] stopped after 600 frames\n'
        if case.startswith('wide-'):log+=f"[at1-wide] 3d_hits={int(case in ('wide-hit','wide-mixed'))} 2d_hits=0\n"
        if case=='wide-mixed':log+='[at1-wide-frame] unsupported_mixed frame=600\n'
        if case in ('wide-movie','wide-movie-stretch'):log+=f"[at1-wide-frame] frame=600 dar={'4:3' if case=='wide-movie' else '16:9'} ui=0 movie_strips=5\n"
        if case.startswith('skip-'):log+=f"[at1-fastboot] skip_requests=1 cleanups_seen={int(case=='skip-cleanup')}\n"
        Path(cfg['log']).write_text(log)
        if case=='timing-ok':
            Path(env['PS2_FRAME_LOG']).write_text('frame wall_ms cpu_ms wait_window_ms wait_sound_ms shapes interpreted audio_ms\n2 16 2 1 13 4 0 50\n3 18 2 1 15 4 0 50\n')
        if case!='missing-frame':Image.new('RGB',(16,12),'green').save(env['PS2_NATIVE_SNAPSHOT'])
        if case.startswith('present-'):
            assert env['PS2_PRESENT_CAPTURE_FRAMES']=='80,120'
            for frame in (80,120):
                if frame==80 and case=='present-missing':continue
                stamp=79 if frame==80 and case=='present-wrong-source' else frame
                data=(f'P6\n# native-wgpu-drawable source_frame={stamp} gs=16x14 viewport=2,0,12,9 blit_flags=0x8\n16 9\n255\n'
                      .encode()+bytes(16*9*3))
                target=Path(env['PS2_PRESENT_CAPTURE_DIR'])/f'present_{frame:05d}.ppm'
                target.write_bytes(data[:-1] if frame==80 and case=='present-truncated' else data)
        else:assert 'PS2_PRESENT_CAPTURE_FRAMES' not in env
        kw['stdout'].write(json.dumps({'child_exit_code':0,'timed_out':False,'pid':123}).encode()+b'\n')
        return types.SimpleNamespace(returncode=0)
    monkeypatch.setattr(module.subprocess,'run',run)
    assert module.main()==expected
    receipt=json.loads((out/'probe-receipt.json').read_text());assert receipt['native_renderer']['backend']=='own WGPU'
    assert receipt['native_renderer']['paced'] is True
    if case=='wide-movie':
        assert receipt['widescreen']['native_movie_aspect_observed'] is True
        assert receipt['widescreen']['world_projection_observed'] is False
    if case=='timing-ok':
        assert receipt['frame_timing']['samples']==2
        assert receipt['frame_timing']['frame_ms_median']==17
        assert receipt['frame_timing']['refreshes_per_second']==pytest.approx(2000/34)
    if case.startswith('present-'):
        evidence=receipt['present_capture']
        assert evidence['requested_frames']==[80,120]
        assert evidence['captures'][-1]=={'source_frame':120,'drawable':[16,9],'gs':[16,14],
            'viewport':[2,0,12,9],'blit_flags':8,'image':'frames/present_00120.ppm'}
        assert not evidence['failures'] if case=='present-ok' else evidence['failures'][0]['source_frame']==80
        with zipfile.ZipFile(out/'probe-evidence.zip') as archive:
            assert archive.read('frames/present_00120.ppm')==(out/'frames/present_00120.ppm').read_bytes()
            assert ('frames/present_00080.ppm' in archive.namelist())==(case=='present-ok')


@pytest.mark.parametrize('existing',[False,True])
def test_live_status_refuses_nonwindow_or_existing_output(tmp_path,monkeypatch,capsys,existing):
    status=tmp_path/'live.json'
    if existing:status.write_text('protected fixture')
    monkeypatch.setenv('AGENT_OUT_DIR',str(tmp_path))
    args=['probe','--runner','unused.exe','--elf','unused.elf','--disc','unused.iso','--live-status',str(status)]
    if existing:args.append('--native-window')
    monkeypatch.setattr(sys,'argv',args)
    with pytest.raises(SystemExit) as error:module.main()
    assert error.value.code==2
    assert '--live-status requires a private window route and a new output path' in capsys.readouterr().err
    if existing:assert status.read_text()=='protected fixture'
