"""Authored audio boundaries and resumable ADX leaves in the retail program."""
from aot_stage import retail_instruction as instruction
from native_sources import AUDIO_PROJECT_ADAPTERS, AUDIO_RUNTIME_ADAPTERS


HOOKS = {
    0x1482D0: (0x27BDFFE0, 'game_play'),
    0x148348: (0x27BDFFB0, 'game_control'),
    0x148628: (0x27BDFFC0, 'game_volume'),
    0x3A7968: (0x27BDFFF0, 'Stop'),
    0x3A7984: (0xDFB00000, 'Stop_return'),
    0x3A7A58: (0x27BDFFF0, 'GetStat'),
    0x3A7A74: (0x0C0E695C, 'GetStat_result_r2'),
    0x3A8770: (0x27BDFFE0, 'SetOutVol'),
    0x3A8798: (0xDFB00000, 'SetOutVol_return'),
    0x3A9428: (0x27BDFFE0, 'SetLpFlg'),
    0x3A9450: (0xDFB00000, 'SetLpFlg_return'),
    0x3A96B0: (0x27BDFFE0, 'Pause'),
    0x3A96D8: (0xDFB00000, 'Pause_return'),
    0x3A7DD8: (0x27BDFFE0, 'GetTime'),
    0x3A7E0C: (0xDFB00000, 'GetTime_return'),
    0x3A81A8: (0x27BDFFF0, 'GetNumSmpl'),
    0x3A81C4: (0x0C0E695C, 'GetNumSmpl_result_r2'),
    0x3A9120: (0x27BDFFF0, 'IsCompleted'),
    0x3A913C: (0x0C0E695C, 'IsCompleted_result_r2'),
    0x3A93C0: (0x27BDFFF0, 'GetLpCnt'),
    0x3A93DC: (0x0C0E695C, 'GetLpCnt_result_r2'),
}
MONO_SPANS = (
    (0x14801c, 0x1481b0, 'initialize'), (0x1481b0, 0x1482d0, 'reset'),
    (0x1482d0, 0x148348, 'start'), (0x148348, 0x148484, 'control'),
    (0x148628, 0x148740, 'volume'),
    (0x148740, 0x1487f0, 'heartbeat'),
)
SEQUENCE_SPANS = (
    (0x1448e4, 0x144a0c, 'initialize_bgm'),
    (0x144a9c, 0x144de0, 'load_bgm_instruments'),
    (0x144f3c, 0x145048, 'attach_bgm_instruments'),
    (0x145088, 0x1451e4, 'prepare_bgm'),
    (0x1451e4, 0x1452ac, 'play_bgm'),
    (0x145f44, 0x146108, 'initialize_effects'),
    (0x146414, 0x1466f0, 'load_effect_instruments'),
    (0x1466f0, 0x146804, 'attach_effect_instruments'),
    (0x146fd0, 0x147008, 'preload_effect'),
    (0x147008, 0x147040, 'preload_environment'),
    (0x147510, 0x147614, 'prepare_effect'),
    (0x147638, 0x147724, 'play_effect'),
    (0x147724, 0x14776c, 'stop_effect'),
    (0x14776c, 0x1477e4, 'set_effect_parameters'),
    (0x1477e4, 0x14791c, 'attach_environment_music'),
    (0x148894, 0x148a24, 'command'),
)
CONTROL_SPANS = (
    (0x143800, 0x143864, 'initialize_sound'),
    (0x143864, 0x1438a8, 'clear_reverb_work'),
    (0x143a1c, 0x143a58, 'await_voice_transfers'),
)
ADX_PAIRS = (
    (0x3bfeb8, 0x3bff00, 0x3bff68, 'decode_adx_pair', 'finish_adx_pair'),
    (0x3c04e8, 0x3c04ec, 0x3c0658, 'decode_adx_stereo_pair', 'decode_adx_stereo_payload'),
)
AUDIO_ADAPTERS = (*('native/' + name for name in AUDIO_PROJECT_ADAPTERS),
                  *('upstream/runtime/' + name for name in AUDIO_RUNTIME_ADAPTERS))


def hook_pcs():
    return frozenset(f'{pc:08X}' for pc in (
        *HOOKS, *(first for first, _, _ in (*MONO_SPANS, *SEQUENCE_SPANS, *CONTROL_SPANS)),
        *(pc for first, resume, *_ in ADX_PAIRS for pc in (first, resume)),
        0x148544, 0x1485bc, 0x108c30, 0x1437b8, 0x145d7c, 0x14c958, 0x14ca60))


def audio(plan, image):
    def replace(first, last, owner, method, *args, result='return'):
        plan.replace(first, last, instruction(image, first), owner + '.hpp',
                     'ps2::' + owner + '::' + method, *args, result=result, retired='remove')

    for pc, (word, _) in HOOKS.items():
        plan.before(pc, word, 'at1_native_music.hpp', 'ps2::at1_native_music::observe', 'cpu', 'pc')
    for first, last, method in MONO_SPANS:
        callback = method not in ('initialize', 'reset', 'heartbeat')
        replace(first, last, 'at1_mono_audio', method, *(('cpu',) if callback else ()),
                result='return' if callback else 'guest_return')
    # The original 0x1485b4 call to 0x106c68 yields until the next field and
    # returns to the readiness poll at 0x1485bc. Don't block the EE on host I/O.
    plan.retire(0x148544, 0x1485f0)
    for pc in (0x148544, 0x1485bc):
        plan.entry(pc, instruction(image, pc), 'at1_mono_audio.hpp',
                   'ps2::at1_mono_audio::prefetch', 'cpu', 'pc', 'call:00106C68:001485BC')
    for first, last, method in SEQUENCE_SPANS:
        replace(first, last, 'at1_sequence_source', method, 'cpu', result='guest_return')
    for first, last, method in CONTROL_SPANS:
        replace(first, last, 'at1_sound_control', method, 'cpu')
    plan.before(0x108c30, instruction(image, 0x108c30), 'at1_sound_control.hpp',
                'ps2::at1_sound_control::omit_sound_module', 'cpu', result='return_true')
    replace(0x1437b8, 0x1437cc, 'at1_sequence_source', 'initialize', result='jump:001437CC')
    replace(0x145d7c, 0x145de8, 'at1_sequence_source', 'bind_current_bgm', 'cpu', result='jump:00145DE8')
    # Keep the two source stores/setup instructions at 14c950. Their decoded
    # budget debit is the old native boundary's complete two-instruction cost.
    replace(0x14c958, 0x14c9bc, 'at1_sound_control', 'begin_movie', result='jump:0014C9BC')
    replace(0x14ca60, 0x14ca80, 'at1_sound_control', 'end_movie', result='jump:0014CA80')
    for first, last in ((0x1438a8, 0x1439c8), (0x35c120, 0x35c9a0), (0x1487f0, 0x148894)):
        plan.retire(first, last)
    for first, resume, last, method, continuation in ADX_PAIRS:
        replace(first, last, 'at1_native_music', method, 'cpu', result=f'jump:{last:08X}')
        plan.entry(resume, instruction(image, resume), 'at1_native_music.hpp',
                   'ps2::at1_native_music::' + continuation, 'cpu', result=f'jump:{last:08X}')
