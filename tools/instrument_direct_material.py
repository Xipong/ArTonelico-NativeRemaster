#!/usr/bin/env python3
"""Emit a private direct/decoded T8 witness patch; leave supplied runtime untouched.

Pass the exact runtime source checkout (with the census patch already applied
if you want to collect both). Apply the output only in a private build root.
The resulting patch has no path dependency on this helper or its .inc file.

Retail probe (diagnostic, not timing): compose after the census; take a new
source_tree_binding.py snapshot of the staged upstream/runtime, and build the
private PLAYER with --qualify-authored-effects. Cold replay the same route.
Set these in the PLAYER process, not only its outer launcher:

    AT1_MATERIAL_CENSUS_SERIAL=33365
    AT1_RENDER_TAIL_TRACE=33147:33155
    AT1_DIRECT_MATERIAL=33365:38907:642:37c0,33365:42567:662:37c0,33365:57076:740:37c0,33365:82138:878:37c0
    AT1_DIRECT_MATERIAL_FILE=<fresh absolute PLAYER-local .bin path>

These are witness selectors from one retained run, not runtime admission keys.
Retain native.log and the .bin separately. If a tuple changed or refused, do
not relabel another frame/slot: first recover its actual reader/command/CLUT
order with the narrow census. Compare with read_direct_material.py --tim2
using an independently RPK/lease-bound eff_1 (ID 231) and its pinned SHA-256
528f7fd317dcef0003efb92c82be4f3a5164fcc1d6d5357437c2b34702b4b5bc.

For the decoded reader, replace AT1_DIRECT_MATERIAL with (do not set both):

    AT1_DECODED_MATERIAL=33365:27239:562:3780,33365:27311:564:3780

Use AT1_DECODED_MATERIAL=source:33151:3780 if setup/slot ordinals vary across
otherwise repeatable renders. It takes up to four distinct command/decoded
ranges directly in an admitted submit for that source (candidate offers at
its marker or the previous marker); it never exports an adjacent submit.
Keep AT1_DIRECT_MATERIAL_FILE and AT1_RENDER_TAIL_TRACE. Check explicit
serial/setup/slot selectors against the exact EXE's census; the values
above are from a retained submission.
Compare the AT1DM02 result with the independently bound eff_2 (ID 232), SHA-256
56572a29b6119f5e293f259b9a07ce52937b103b945dc8c9fd189bf83accad56.
AT1DM02 copies the full row-major RGBA cache range selected by setup[24]
before its ordinary GS kRaster; the concurrent raw latch is only context.
The cached pixels may come from an earlier palette; the PC mirror can fetch
raw T8/CLUT separately. Neither read proves the other.

A cut must authorize the same ordered producer/consumer and live generation,
match all raw indices in every lane and all 256 latch words (raw alpha), and
preserve effective sampler state including filtering/CLAMP/TEXA. Confirm every
reader at that generation and independently close CLUT inheritance, PC mirror,
and packed color/depth dependents. This probe is not an admission decision for
other batches, frame IDs, slot generations, or a default cut.
"""
import argparse
import difflib
from pathlib import Path
import sys

from instrument_material_origin_census import GPU, insert

HERE = Path(__file__).resolve().parent


def patch_gpu(text: str) -> str:
    if 'namespace direct_material {' in text:
        raise ValueError('direct material probe is already staged')
    text = insert(text, '#include "ps2/os.hpp"\n', '#include <bit>\n')
    text = insert(text, 'std::uint32_t snapshot_batch(std::uint32_t prims, std::uint32_t &lo, std::uint32_t &hi) {\n',
                  'namespace direct_material { void offer(const Batch &, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t); }\n\n', before=True)
    text = insert(text, '    g_commands.back().native_zero_clear = producer.zero_clear;\n',
                  '    direct_material::offer(b,prims,setup_offset,snapshot_lo,snapshot_hi);\n')
    text = insert(text, 'void submit(WGPUTextureView present_view, std::uint64_t present_frame, ReadbackCopy readback) {\n',
                  (HERE/'direct_material_wgpu.inc').read_text(encoding='utf-8')+'\n', before=True)
    decoded = ('    g_decoded = make_buffer((static_cast<std::uint64_t>(kCachedWords) + kDecodedWords) * 4, '
               'WGPUBufferUsage_Storage | replay_copy_source);  // the kept textures, then this submit\'s pictures\n')
    if text.count(decoded) != 1:
        raise ValueError('decoded allocation anchor drift')
    text = text.replace(decoded, decoded.replace(' | replay_copy_source);',
                        ' | replay_copy_source | direct_material::decoded_copy_source());'), 1)
    text = insert(text, '        record_rgb24();\n        ++command_index;\n',
                  '        if (direct_material_selected) direct_material::encode(enc,pass,current,cd,c,command_index-1,skip);\n')
    start = text.index('void submit(WGPUTextureView present_view, std::uint64_t present_frame, ReadbackCopy readback) {\n')
    end = text.index('\nbool readback_log_enabled() {\n', start)
    body = insert(text[start:end], '    const bool measure = g_timestamps && !g_query_pending && !card_work &&\n',
                  '    const bool direct_material_selected = direct_material::selected(\n'
                  '        tail_trace::range().first ? trace_frame : 0);\n', before=True)
    body = body.replace('const bool measure = g_timestamps', 'const bool measure = !direct_material_selected && g_timestamps', 1)
    body = insert(body, '    g_commands.clear();\n    g_command_info.clear();\n    ++g_serial;\n',
                  '    if (direct_material_selected) direct_material::publish(\n'
                  '        tail_trace::range().first ? trace_frame : 0,tail_trace::source_frame,frame_count());\n', before=True)
    return text[:start] + body + text[end:]


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    args = p.parse_args()
    old = (args.source/GPU).read_text(encoding='utf-8')
    sys.stdout.writelines(difflib.unified_diff(old.splitlines(True), patch_gpu(old).splitlines(True), f'a/{GPU}', f'b/{GPU}'))


if __name__ == '__main__':
    main()
