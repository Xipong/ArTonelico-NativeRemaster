"""CPU-only analyzer tests. Retained production-writer rows vs labelled synthetic edges.

The retail fixture executes actual native projector/packet builder with controlled RAM;
it is NOT a scene capture. Synthetic GS rows below are derived from those packets,
not claimed to be runtime emission evidence. The Linux/Windows raw rows are retained
outputs of the actual gs.cpp::raw_draw CPU witness.
"""
from copy import deepcopy
import importlib.util
import json
import os
from pathlib import Path
import struct
import subprocess
import sys

import pytest

P = Path(__file__).resolve().parents[1]
W = Path('/home/xipong/agent-work-main')
EVIDENCE = W / 'logs/agent-runs/at-art-trace-cpu-646a817b127b4859b8cc8bcfae8e2ddf/kept/out'
TOOL = P / 'tools/inspect_art_trace.py'
spec = importlib.util.spec_from_file_location('inspect_art_trace', TOOL)
m = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = m
spec.loader.exec_module(m)


@pytest.fixture
def retail_rows():
    receipt = json.loads((EVIDENCE / 'retail-art-trace.json').read_text())
    assert receipt['status'] == 'passed' and receipt['cpu_ram_unchanged']
    assert receipt['elf_sha256'] == '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    return receipt['rows']


def art_file(tmp_path, rows, *, footer=True, reason='process_exit'):
    # Synthetic envelope only; native rows below retain the producer's exact bytes.
    records = [dict(type='header', format='AT1_ART_TRACE01', first=42, last=42,
                    record_limit=4096, frame_domain='EE clock, not presented image'), *rows]
    if footer:
        records.append(dict(type='end', reason=reason, records=len(rows), coverage_complete=False))
    target = tmp_path / 'art.jsonl'
    target.write_text(''.join(json.dumps(x) + '\n' for x in records))
    return target


def gs_file(tmp_path, rows, suffix=''):
    target = tmp_path / 'gs.log'
    target.write_text('[gs-draw] unrelated grouped data must not become a primitive\n' +
                      ''.join('[gs-raw] ' + json.dumps(x) + '\n' for x in rows) + suffix)
    return target


def synthetic_gs_from_packet(row, *, render_frame=900, first=10):
    """Independent packed XYZ2/UV unpack oracle; only synthetic GS fixture rows."""
    packet = bytes.fromhex(row['packet_hex'])
    n = 2 if len(packet) == 112 else 4
    vertices = []
    rgba = [x & 255 for x in struct.unpack_from('<4I', packet, 32)]
    for i in range(n):
        x, y, z = struct.unpack_from('<3I', packet, 64+32*i)
        u, v = struct.unpack_from('<2I', packet, 48+32*i)
        vertices.append(dict(xyz=[x & 65535, y & 65535, z], uv=[u & 16383, v & 16383],
                             rgba=rgba, stq_bits=[0, 0, 0x3f800000], fog=0))
    tag = struct.unpack_from('<Q', packet)[0]
    groups = [[0, 1]] if n == 2 else [[0, 1, 2], [1, 2, 3]]
    return [dict(render_frame=render_frame, primitive=first+i, attr=(tag >> 47) & 2047,
                 admitted_by_draw_filter=True,
                 xyoffset=(1728*16) | ((1824*16) << 32),
                 scissor=(639 << 16) | (447 << 48),
                 tex0=struct.unpack_from('<Q', packet, 16)[0],
                 **{key: 0 for key in m.GS_STATE if key not in ('xyoffset', 'scissor', 'tex0')},
                 vertices=[deepcopy(vertices[j]) for j in group])
            for i, group in enumerate(groups)]


def test_retained_source_bounds_uv_and_no_packet_unknown(tmp_path, retail_rows):
    result = m.analyze(art_file(tmp_path, retail_rows))
    a, b, c = result['sprites']
    assert a['supported'] and b['supported'] and not c['supported']
    assert a['packet_native_bounds'] == [300, 100, 364, 196]
    assert b['packet_native_bounds'] == [300, 430, 364, 526]
    assert c['projected_native_bounds'] == [300, 600, 364, 696]
    assert a['packet_uv_texel_bounds'] == [0, 0, 64, 96]
    assert a['part_wh'] == [64, 96]
    assert a['packet_gs_vertices'][1]['xyz'] == [33472, 30784, 0]
    assert a['packet_gs_vertices'][2]['uv'] == [0, 1536]
    assert c['packet_status'] == 'no_packet' and c['projector_result'] == -1
    assert 'not evidence of cull' in c['unknowns'][0]
    assert result['conclusions'] == dict(foreground_defect='not_established',
        pixel_visibility='unknown', displayed_image_binding='unknown', coverage_complete=False)
    assert result['inputs']['art']['footer']['records'] == 3


@pytest.mark.parametrize('platform', ['linux', 'windows'])
def test_retained_actual_gs_writer_rows(tmp_path, retail_rows, platform):
    raw = json.loads((EVIDENCE / f'{platform}-art-trace.json').read_text())['gs']
    result = m.analyze(art_file(tmp_path, retail_rows[:1]), gs_file(tmp_path, [raw]))
    gs = result['gs_primitives'][0]
    assert gs['vertices'] == raw['vertices'] and gs['state']['xyoffset'] == raw['xyoffset']
    assert gs['render_frame'] == 900 and gs['primitive'] == 7
    assert gs['admitted_by_draw_filter'] is False
    assert gs['xyoffset_fixed'] == [raw['xyoffset'] & 65535, (raw['xyoffset'] >> 32) & 65535]
    assert gs['screen_xy'][0] == [(456-57072)/16, (789-22136)/16]
    assert result['correspondence']['total_tuple_candidates'] == 0
    assert result['inputs']['gs']['rows_decoded'] == 1


def test_synthetic_gs_scissor_partial_empty_and_actual_offset_not_source_bias(tmp_path, retail_rows):
    gs = synthetic_gs_from_packet(retail_rows[1])
    extra = deepcopy(gs[0]); extra['primitive'] = 12
    extra['xyoffset'] = (1800*16) | ((1900*16) << 32)
    empty = deepcopy(gs[0]); empty['primitive'] = 13
    empty['scissor'] = 8 | (7 << 16) | (3 << 32) | (2 << 48)
    outside = deepcopy(gs[0]); outside['primitive'] = 14; outside['xyoffset'] = 0
    result = m.analyze(art_file(tmp_path, retail_rows[1:2]),
                       gs_file(tmp_path, gs+[extra, empty, outside]))
    a, b, shifted, no_scissor, offscreen = result['gs_primitives']
    assert a['screen_bbox'] == b['screen_bbox'] == [300, 430, 364, 526]
    assert a['scissor_inclusive'] == [0, 0, 639, 447]
    assert a['bbox_scissor_intersection'] == [300, 430, 364, 448]
    assert a['raster_bbox_samples_inclusive'] == [300, 430, 363, 447]
    assert a['scissor_relation'] == 'bbox_partially_clipped'
    assert shifted['screen_bbox'] == [228, 354, 292, 450]
    assert shifted['bbox_scissor_intersection'] == [228, 354, 292, 448]
    assert no_scissor['scissor_relation'] == 'empty_scissor'
    assert no_scissor['bbox_scissor_intersection'] is None
    assert offscreen['scissor_relation'] == 'bbox_outside_scissor_or_degenerate'
    assert offscreen['bbox_scissor_intersection'] is None
    assert offscreen['raster_bbox_samples_inclusive'] is None


def test_synthetic_tuple_matching_ambiguity_wrong_order_z_uv_and_no_clock_join(tmp_path, retail_rows):
    gs = synthetic_gs_from_packet(retail_rows[0])
    duplicate = deepcopy(gs[0]); duplicate['primitive'] = 12
    wrong_order = deepcopy(gs[0]); wrong_order['primitive'] = 13
    wrong_order['vertices'].reverse()
    wrong_z = deepcopy(gs[0]); wrong_z['primitive'] = 14; wrong_z['vertices'][0]['xyz'][2] += 1
    wrong_uv = deepcopy(gs[0]); wrong_uv['primitive'] = 15; wrong_uv['vertices'][0]['uv'][0] += 1
    state_conflict = deepcopy(gs[0]); state_conflict['primitive'] = 16
    state_conflict['attr'] ^= 0x100; state_conflict['tex0'] ^= 1
    state_conflict['vertices'][0]['rgba'][3] ^= 1
    result = m.analyze(art_file(tmp_path, retail_rows[:1]),
                       gs_file(tmp_path, gs+[duplicate, wrong_order, wrong_z, wrong_uv, state_conflict]))
    first, second = result['sprites'][0]['primitive_correspondences']
    assert first['match_count'] == 3 and first['status'] == 'ambiguous_tuple_candidates'
    assert [x['primitive'] for x in first['matches']] == [10, 12, 16]
    assert all(x['render_frame'] == 900 for x in first['matches'])  # EE frame is 42.
    assert second['match_count'] == 1 and second['matches'][0]['primitive'] == 11
    assert first['matches'][0]['attr_equals_packet_prim']
    last = first['matches'][-1]
    assert not last['attr_equals_packet_prim'] and not last['active_fixed_uv']
    assert not last['tex0_equals_packet'] and not last['rgba_equals_packet']
    assert result['conclusions']['foreground_defect'] == 'not_established'
    assert result['later_bbox_overlap_candidates']['candidates']


def test_synthetic_two_vertex_packet_masks_adc_and_uv_not_active(tmp_path, retail_rows):
    row = deepcopy(retail_rows[0])
    packet = bytearray(bytes.fromhex(row['packet_hex'])[:112])
    prim = 0x156  # Synthetic FST/TME/ABE sprite; observed fixture above is a strip.
    tag = 1 | (1 << 15) | (1 << 46) | (prim << 47) | (6 << 60)
    regs = sum(v << (4*i) for i, v in enumerate([6, 1, 3, 5, 3, 5]))
    struct.pack_into('<2Q', packet, 0, tag, regs)
    projected = bytearray(bytes.fromhex(row['projected_hex']))
    struct.pack_into('<I', packet, 64, 0x10001)
    struct.pack_into('<I', projected, 0, 0x10001)
    struct.pack_into('<2I', packet, 48, 0x4001, 0x8002)
    row.update(packet_bytes=112, packet_hex=packet.hex(), projected_hex=projected.hex(),
               writer_end=row['packet']+112)
    gs = synthetic_gs_from_packet(row)
    result = m.analyze(art_file(tmp_path, [row]), gs_file(tmp_path, gs))
    decoded = result['sprites'][0]
    assert decoded['packet_gs_vertices'][0]['xyz'][0] == 1
    assert decoded['projected_active_slots']==2
    assert decoded['projected_bounds_scope']=='source_packet_active_slots'
    assert decoded['projected_native_bounds']==m.bounds(decoded['projected_native_xy'][:2])
    assert decoded['packet_gs_vertices'][0]['uv'] == [1, 2]
    assert decoded['packet_uv_words'][0] == [0x4001, 0x8002]
    assert decoded['primitive_correspondences'][0]['match_count'] == 1
    # Synthetic ADC disables this kick even with identical recorded tuples elsewhere.
    struct.pack_into('<I', packet, 108, 0x8000)
    row['packet_hex'] = packet.hex()
    result = m.analyze(art_file(tmp_path, [row]), gs_file(tmp_path, gs))
    assert not result['sprites'][0]['expected_primitives'][0]['kick_enabled']
    assert result['correspondence']['total_tuple_candidates'] == 0


def test_synthetic_clipping_is_bounds_not_foreground_or_pixel_proof(tmp_path, retail_rows):
    gs = synthetic_gs_from_packet(retail_rows[0])
    blocked = deepcopy(gs[0]); blocked['primitive'] = 12; blocked['admitted_by_draw_filter'] = False
    other_frame = deepcopy(gs[0]); other_frame.update(render_frame=901, primitive=0)
    reset = deepcopy(gs[0]); reset['primitive'] = 1  # New segment, same frame later below.
    reset['render_frame'] = 900
    result = m.analyze(art_file(tmp_path, retail_rows[:1]),
                      gs_file(tmp_path, gs+[blocked, other_frame, reset]))
    pairs = result['later_bbox_overlap_candidates']['candidates']
    assert [(x['anchor_gs_index'], x['later_gs_index']) for x in pairs] == [(0, 1)]
    assert result['gs_primitives'][4]['segment'] == 1
    assert result['inputs']['gs']['issues']['counts']['nonmonotonic_gs_identity_new_segment'] == 1
    assert result['gs_primitives'][0]['scissor_relation'] == 'bbox_inside_scissor'
    assert result['conclusions']['pixel_visibility'] == 'unknown'


@pytest.mark.parametrize('limit, value, code', [
    ('max_rows', 1, 'parser_row_limit'),
    ('max_line_bytes', 32, 'parser_line_byte_limit'),
    ('max_lines', 1, 'parser_line_limit'),
    ('max_bytes', 8, 'parser_byte_limit'),
])
def test_synthetic_parser_bounds_are_explicit(tmp_path, retail_rows, limit, value, code):
    path = art_file(tmp_path, retail_rows[:2])
    result = m.analyze(path, limits=m.Limits(**{limit: value}))
    assert result['status'] == 'partial'
    assert result['inputs']['art']['issues']['counts'][code] == 1
    assert not result['inputs']['art']['coverage_complete']


def test_synthetic_footer_limit_malformed_unsupported_and_missing_raw(tmp_path, retail_rows):
    path = art_file(tmp_path, retail_rows[:1], footer=False)
    with path.open('a') as stream:
        stream.write('{"type":"alien"}\n{bad json\n')
        stream.write('{"type":"sprite","type":"sprite"}\n')
        stream.write('{"x":NaN}\n{"x":1e999}\n')
    result = m.analyze(path, gs_file(tmp_path, [], '[gs-raw-limit] records=4096 coverage_complete=false\n'))
    issues = result['inputs']['art']['issues']['counts']
    assert issues['unsupported_art_record'] == 1 and issues['invalid_art_record'] == 4
    assert issues['missing_footer'] == 1
    assert result['inputs']['gs']['producer_limit_marker']
    assert result['inputs']['gs']['issues']['counts']['no_ungrouped_gs_rows'] == 1
    path = art_file(tmp_path, retail_rows[:1], reason='record_limit')
    result = m.analyze(path)
    assert result['inputs']['art']['issues']['counts']['producer_record_limit'] == 1
    row = deepcopy(retail_rows[0]); row['projected_hex'] = '00'*64
    result = m.analyze(art_file(tmp_path, [row]))
    assert result['inputs']['art']['issues']['counts']['invalid_art_record'] == 1
    assert result['sprites'] == []
    row = deepcopy(retail_rows[0]); packet = bytearray(bytes.fromhex(row['packet_hex']))
    packet[8] ^= 1; row['packet_hex'] = packet.hex()
    result = m.analyze(art_file(tmp_path, [row]))
    assert not result['sprites'][0]['supported']
    assert 'Unsupported GIF' in result['sprites'][0]['unknowns'][0]


def test_synthetic_output_budgets_and_cli_exclusive_report(tmp_path, retail_rows):
    art = art_file(tmp_path, retail_rows[:1])
    gs = gs_file(tmp_path, synthetic_gs_from_packet(retail_rows[0]))
    result = m.analyze(art, gs, m.Limits(max_links=1))
    assert result['correspondence']['total_tuple_candidates'] == 2
    assert result['correspondence']['emitted_links'] == 1
    assert result['correspondence']['links_omitted_by_limit'] == 1
    more = synthetic_gs_from_packet(retail_rows[0])
    extra = deepcopy(more[0]); extra['primitive'] = 12
    result = m.analyze(art, gs_file(tmp_path, more+[extra]), m.Limits(max_overlaps=1))
    assert len(result['later_bbox_overlap_candidates']['candidates']) == 1
    assert not result['later_bbox_overlap_candidates']['scan_complete']
    # Real CLI boundary, including explicit refusal to overwrite source/evidence.
    gs = gs_file(tmp_path, more)
    report = tmp_path / 'report.json'
    env = dict(os.environ, PYTHONDONTWRITEBYTECODE='1')
    command = [sys.executable, '-B', str(TOOL), '--art', str(art), '--gs', str(gs), '--output', str(report)]
    run = subprocess.run(command, capture_output=True, text=True, env=env, timeout=30)
    assert run.returncode == 0, run.stderr
    assert json.loads(report.read_text())['status'] == 'ok'
    original = report.read_bytes()
    refusal = subprocess.run(command, capture_output=True, text=True, env=env, timeout=30)
    assert refusal.returncode == 1 and report.read_bytes() == original
    partial = subprocess.run(command[:-2] + ['--max-rows', '1'], capture_output=True, text=True, env=env, timeout=30)
    assert partial.returncode == 2
    assert json.loads(partial.stdout)['inputs']['gs']['issues']['counts']['parser_row_limit'] == 1


def test_mixed_native_stderr_prefix_preserves_atomic_raw_record(tmp_path, retail_rows):
    # Synthetic framing of real retained GS-writer payload, reproducing the
    # partial guest-PC prefix observed in the actual story-room capture.
    row=json.loads((EVIDENCE/'linux-art-trace.json').read_text())['gs']
    gs=tmp_path/'mixed.log'
    gs.write_text(' 0018BDA0 0018BD00[gs-raw] '+json.dumps(row)+'\n')
    result=m.analyze(art_file(tmp_path,retail_rows[:1]),gs)
    assert result['inputs']['gs']['rows_seen']==1
    assert result['inputs']['gs']['rows_decoded']==1
    assert result['inputs']['gs']['interleaved_prefix_rows']==1
    assert result['gs_primitives'][0]['vertices']==row['vertices']
    assert not result['inputs']['gs']['issues']['counts']


@pytest.mark.parametrize('reason,known',[('session_end',True),('invented_shutdown',False)])
def test_explicit_native_session_close_footer(tmp_path,retail_rows,reason,known):
    result=m.analyze(art_file(tmp_path,retail_rows[:1],reason=reason))
    assert result['inputs']['art']['footer']['reason']==reason
    assert ('unsupported_footer_reason' not in result['inputs']['art']['issues']['counts']) is known
    assert result['status']==('ok' if known else 'partial')


def test_multiple_raw_markers_are_not_silently_attributed(tmp_path,retail_rows):
    gs=tmp_path/'ambiguous.log'
    gs.write_text('[gs-raw] [gs-raw] {}\n')
    result=m.analyze(art_file(tmp_path,retail_rows[:1]),gs)
    assert result['inputs']['gs']['rows_decoded']==0
    assert result['inputs']['gs']['issues']['counts']['ambiguous_gs_raw_marker']==1
    assert result['status']=='partial'
