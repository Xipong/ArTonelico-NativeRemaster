"""Dormant HSE append/PATH3 scopes, composed after source-owner hooks."""
import hashlib
import instrument_hse_owner_units as owner_hooks
SPANS={
 'unit_0001.cpp':(0x10694c,0x106a0c,'05ed51bdc2c573ae2f01b4d99d0262984b61fde7269e15463cc82df4512761be','5b815340e28a08c19911a54ca1764f09dd744fe34bf678959354ab10ff4b37fe'),
 'unit_0009.cpp':(0x126328,0x126f18,'84146cc968f547e8851091b1697adcc284a2a2f18cd958e0ab82b770ccf78c3c','f0aeb939819dac10900ce692d5a39e5c46b4830bb3c14cbc1f21d036f5199242'),
}
OWNERS=('unit_0001.cpp','unit_0009.cpp','unit_0036.cpp')
HEADER='#include "at1_hse_dma_hooks.hpp"\n'
once=owner_hooks.replace_once
FIELD_MARKER_HEADER = '#include "at1_widescreen.hpp"\n'
FIELD_MARKER_CALL = 'ps2::at1_widescreen::session().field_marker_x('

def validate_body(source, unit):
    # The widescreen producer observes exactly two original stores inside the
    # unit 9 append span. Recover the pinned bytes for validation only.
    raw = source
    edits = []
    if unit == 'unit_0009.cpp' and FIELD_MARKER_CALL in source:
        for offset, reg in ((64, 14), (96, 15)):
            value = f'c.r[{reg}].w[0]'
            raw_store = f'    st32((c.r[12].w[0] + {offset}u), {value});\n'
            import instrument_widescreen_units as wide
            wide_store = wide.observed_store(raw_store, f'{FIELD_MARKER_CALL}c, {value})')
            raw = once(raw, wide_store, raw_store)
            edits.append((raw_store, wide_store))
    if hashlib.sha256(raw.encode()).hexdigest() != SPANS[unit][2]:
        raise ValueError('HSE DMA source body drift')
    for old, new in edits:
        raw = once(raw, old, new)
    if raw != source:
        raise ValueError('HSE DMA field marker predecessor drift')

def transform_body(original,unit):
    validate_body(original, unit)
    if unit=='unit_0001.cpp':
        changed=once(original,'L_0010694C:\n','L_0010694C:\n    ps2::at1_hse_dma_hooks::flush_begin(c);\n')
        return once(changed,'c.pc = t; return;','ps2::at1_hse_dma_hooks::flush_complete(c); c.pc = t; return;')
    changed=original
    for pc,call in ((0x126790,'append_begin'),(0x126abc,'reject_rotated'),(0x126ea0,'append_complete')):
        label=f'L_{pc:08X}:\n';changed=once(changed,label,label+f'    ps2::at1_hse_dma_hooks::{call}(c);\n')
    return changed

def instrument(source,unit):
    if unit not in OWNERS or 'at1_hse_dma_hooks' in source:raise ValueError('HSE DMA unsupported/already instrumented')
    if unit in owner_hooks.SPANS:owner_hooks.inverse(source,unit) # authenticate composed owner hooks
    if unit in SPANS:
        lo,hi,*_=SPANS[unit];a=f'L_{lo:08X}:\n';b=f'L_{hi:08X}:\n'
        if source.count(a)!=1 or source.count(b)!=1:raise ValueError('HSE DMA source boundaries')
        original=source[source.index(a):source.index(b)]
        if unit == 'unit_0009.cpp' and (FIELD_MARKER_HEADER in source or FIELD_MARKER_CALL in source):
            # Accept the actual wide -> owner order, with or without the
            # preceding resource sprite-capture insertion on this same unit.
            prefixes = tuple(owner_hooks.HEADER + scene + FIELD_MARKER_HEADER + '#include "units.hpp"\n'
                             for scene in ('', '#include "at1_scene_capture.hpp"\n'))
            if (not source.startswith(prefixes) or source.count(FIELD_MARKER_HEADER) != 1 or
                    source.count(FIELD_MARKER_CALL) != 2 or original.count(FIELD_MARKER_CALL) != 2):
                raise ValueError('HSE DMA field marker composition drift')
        source=once(source,original,transform_body(original,unit))
    calls={'unit_0009.cpp':(('reset_begin','cancel_if_tracking'),),'unit_0036.cpp':(('draw_begin','cancel_if_tracking'),('draw_admit','begin_after_admit'),('draw_complete','complete_after_receipt'),('draw_abort','abort_after_wrapper'))}
    for before,after in calls.get(unit,()):
        line=f'    ps2::at1_hse_owner_hooks::{before}(c);\n';source=once(source,line,line+f'    ps2::at1_hse_dma_hooks::{after}(c);\n')
    return HEADER+source

def inverse(source,unit):
    changed=source
    source=once(source,HEADER,'')
    calls={'unit_0001.cpp':('flush_begin',),'unit_0009.cpp':('append_begin','reject_rotated','append_complete','cancel_if_tracking'),'unit_0036.cpp':('cancel_if_tracking','begin_after_admit','complete_after_receipt','abort_after_wrapper')}
    for call in calls[unit]:source=once(source,f'    ps2::at1_hse_dma_hooks::{call}(c);\n','')
    if unit=='unit_0001.cpp':source=once(source,'ps2::at1_hse_dma_hooks::flush_complete(c); ','')
    # Full forward equality validates that no unknown edits were erased.
    if instrument(source,unit)!=changed:raise ValueError('HSE DMA inverse drift')
    return source
