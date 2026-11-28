from pathlib import Path
import subprocess
ROOT=Path(__file__).resolve().parents[1]
def test_refresh_settings_transaction(tmp_path):
    binary=tmp_path/'refresh-settings'
    subprocess.run(['c++','-std=c++20','-Wall','-Wextra','-Werror',
                    '-I'+str(ROOT/'upstream/runtime/host'),'-I'+str(ROOT/'native'),
                    str(ROOT/'tests/refresh_settings_cpu.cpp'),'-o',str(binary)],check=True)
    subprocess.run([str(binary),str(tmp_path/'settings/player.ini')],check=True)


def test_resolution_detection_only_edits_draft():
    text=(ROOT/'upstream/runtime/host/window.cpp').read_text()
    edit=text.split('if (command == Command::resolution) {',1)[1].split('} else if (command == Command::fullscreen)',1)[0]
    assert 'SDL_GetWindowDisplayIndex(g_window)' in edit
    assert 'SDL_GetDesktopDisplayMode(display,&mode)==0' in edit
    assert 'SDL_GetNumDisplayModes(display)' in edit and 'SDL_GetDisplayMode(display, index, &supported)' in edit
    assert 'host_settings::sizes_for_display' in edit
    assert 'g_settings.draft.width = next.first' in edit
    assert 'set_player_video' not in edit and 'g_settings.current' not in edit


def test_fullscreen_snapshots_windowed_restore_before_apply():
    text=(ROOT/'upstream/runtime/host/window.cpp').read_text()
    toggle=text.split('void toggle_fullscreen() {',1)[1].split('void window_pixels(',1)[0]
    assert 'if (!g_window) return;' in toggle
    assert 'if (g_settings.preview && !g_settings.cancel(set_player_video)) return;' in toggle
    assert 'if(!fullscreen)SDL_GetWindowSize(g_window,&width,&height);' in toggle
    assert toggle.index('host_settings::windowed_restore') < toggle.index('if(set_player_video(target,error))')
    assert 'g_settings.current.width=g_live_video.width' in toggle
