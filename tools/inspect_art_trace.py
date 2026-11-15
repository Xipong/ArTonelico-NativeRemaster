#!/usr/bin/env python3
"""Read-only AT1_ART_TRACE01 + ungrouped [gs-raw] inspection; no dependencies.

Source contracts (runtime-desktop-v2/runtime/src/gs relative to private build):
  native/at1_desktop_pointer.cpp::art_trace_row: packet lanes and projected copies.
  native/at1_battle_pointer.cpp::Bridge::body_draw: signed native XY /16 -1728/1824.
  gif.cpp::feed / gs.cpp::packed_one, vertex, kick: GIF tag, masks, strip queue.
  raster.cpp::make_setup, triangle, sprite: actual XYOFFSET and inclusive SCISSOR.
This is geometry/submission evidence, never a displayed-image or pixel verdict.
"""
from __future__ import annotations

import argparse
from collections import Counter, defaultdict
from dataclasses import dataclass
import json
import math
from pathlib import Path
import struct
import sys

PRODUCER_LIMIT = 4096
GS_STATE = ('xyoffset scissor tex0 tex1 clamp alpha test frame zbuf texa pabe fba '
            'colclamp scanmsk').split()


@dataclass(frozen=True)
class Limits:
    max_rows: int = PRODUCER_LIMIT
    max_line_bytes: int = 65536
    max_lines: int = 200000
    max_bytes: int = 64 * 1024 * 1024
    max_links: int = 16384
    max_overlaps: int = 1024

    def __post_init__(self):
        for key, value in vars(self).items():
            if type(value) is not int or value < 1:
                raise ValueError(f'{key} must be a positive integer')
        if self.max_rows > PRODUCER_LIMIT:
            raise ValueError('max_rows exceeds the supported producer bound 4096')


class Issues:
    def __init__(self):
        self.counts = Counter()
        self.examples = []

    def add(self, code, line=None, detail=None):
        self.counts[code] += 1
        if len(self.examples) < 64:
            self.examples.append(dict(code=code, line=line, detail=detail))

    def report(self):
        return dict(counts=dict(self.counts), examples=self.examples,
                    omitted_examples=sum(self.counts.values()) - len(self.examples))


def uint(value, bits=64):
    if type(value) is not int or not 0 <= value < (1 << bits):
        raise ValueError(f'expected uint{bits}')
    return value


def vector(value, size, bits):
    if not isinstance(value, list) or len(value) != size:
        raise ValueError(f'expected {size}-element list')
    return [uint(v, bits) for v in value]


def hex_bytes(value, size):
    if not isinstance(value, str) or len(value) != size * 2:
        raise ValueError(f'expected exactly {size} hex bytes')
    result = bytes.fromhex(value)
    if len(result) != size:
        raise ValueError('noncanonical hex length')
    return result


def _object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f'duplicate JSON key: {key}')
        result[key] = value
    return result


def _constant(value):
    raise ValueError(f'non-finite JSON constant: {value}')


def _float(value):
    result = float(value)
    if not math.isfinite(result):
        raise ValueError(f'non-finite JSON float: {value}')
    return result


def decode(text):
    row = json.loads(text, object_pairs_hook=_object, parse_constant=_constant,
                     parse_float=_float)
    if not isinstance(row, dict):
        raise ValueError('expected JSON object')
    return row


def lines(path, limits, issues):
    """Read at most one bounded lookahead; never allocate an unbounded line."""
    consumed = 0
    with Path(path).open('rb') as stream:
        for number in range(1, limits.max_lines + 2):
            remaining = limits.max_bytes - consumed
            raw = stream.readline(min(limits.max_line_bytes, remaining) + 1)
            if not raw:
                return
            if number > limits.max_lines:
                issues.add('parser_line_limit', number)
                return
            if len(raw) > remaining:
                issues.add('parser_byte_limit', number)
                return
            consumed += len(raw)
            if len(raw) > limits.max_line_bytes:
                issues.add('parser_line_byte_limit', number)
                return
            try:
                yield number, raw.decode('utf-8').strip()
            except UnicodeDecodeError as exc:
                issues.add('invalid_utf8', number, str(exc))


def bounds(points):
    return [min(p[0] for p in points), min(p[1] for p in points),
            max(p[0] for p in points), max(p[1] for p in points)]


def intersect(a, b):
    result = [max(a[0], b[0]), max(a[1], b[1]),
              min(a[2], b[2]), min(a[3], b[3])]
    return result if result[0] < result[2] and result[1] < result[3] else None


def source_sprite(row, line):
    """Decode source bounds even when packet attribution is unsupported."""
    for key in ('ee_frame', 'sequence', 'pc', 'sp', 'sprite', 'part', 'ra',
                'packet', 'writer', 'writer_end'):
        uint(row[key])
    if (type(row['projector_result']) is not int or
            not -(1 << 31) <= row['projector_result'] < (1 << 31)):
        raise ValueError('projector_result must be int32')
    for key in ('source_word_ok', 'projected_matches', 'emission_certificate'):
        if type(row[key]) is not bool:
            raise ValueError(f'{key} must be boolean')
    if row['emission_certificate']:
        raise ValueError('unsupported emission certificate')
    saved = row['saved_returns']
    if not isinstance(saved, list) or len(saved) != 3:
        raise ValueError('expected three saved returns')
    for value in saved + [row['part_ordinal'], row['part_count']]:
        if value is not None:
            uint(value, 32)
    out = {key: row[key] for key in ('ee_frame', 'sequence', 'pc', 'sp', 'sprite',
           'part', 'ra', 'saved_returns', 'part_ordinal', 'part_count', 'projector_result',
           'packet_status', 'packet', 'writer', 'writer_end')}
    out.update(line=line, supported=False, emission_certificate=False,
               unknowns=[], primitive_correspondences=[])
    part = hex_bytes(row['part_hex'], 28) if row['part_hex'] != '' else None
    wh = list(struct.unpack_from('<2H', part, 12)) if part else [None, None]
    out['part_wh'] = wh
    if row['part_wh'] != wh:
        raise ValueError('part_wh disagrees with source bytes')
    projected = hex_bytes(row['projected_hex'], 64) if row['projected_hex'] != '' else None
    if projected:
        xy = [struct.unpack_from('<2i', projected, 16*i) for i in range(4)]
        out['projected_native_xy'] = [[x/16-1728, y/16-1824] for x, y in xy]
        out['projected_native_bounds'] = bounds(out['projected_native_xy'])
        out['projected_raw_four_slot_bounds'] = out['projected_native_bounds']
        out['projected_bounds_scope'] = 'raw_four_slots_unknown_activity'
    nbytes = uint(row['packet_bytes'], 32)
    if nbytes not in (0, 112, 176):
        raise ValueError('unsupported packet size')
    packet = hex_bytes(row['packet_hex'], nbytes)
    status = row['packet_status']
    if status not in ('candidate', 'no_packet', 'unsupported_source', 'unsupported_packet'):
        raise ValueError('unknown packet_status')
    if status != 'candidate':
        out['unknowns'].append('No supported packet; not evidence of cull or non-submission.')
        return out
    if not (row['source_word_ok'] and row['pc'] == 0x128728 and
            row['projected_matches'] and projected and nbytes in (112, 176)):
        raise ValueError('candidate lacks source/projected binding')
    if row['packet'] < 0x100000 or row['writer_end'] - row['packet'] != nbytes:
        raise ValueError('candidate writer endpoint disagrees')
    count = 2 if nbytes == 112 else 4
    # 128050 copies only slots0/1 for the112-byte sprite. Slots2/3 in the
    # captured64-byte stack window may be stale; they cannot enlarge its bounds.
    out['projected_active_slots'] = count
    out['projected_native_bounds'] = bounds(out['projected_native_xy'][:count])
    out['projected_bounds_scope'] = 'source_packet_active_slots'
    words = [struct.unpack_from('<4I', packet, 64+32*i) for i in range(count)]
    if any(struct.pack('<2I', *w[:2]) != projected[16*i:16*i+8]
           for i, w in enumerate(words)):
        raise ValueError('candidate projected copies disagree')
    native = [struct.unpack_from('<2i', packet, 64+32*i) for i in range(count)]
    out['packet_native_xy'] = [[x/16-1728, y/16-1824] for x, y in native]
    out['packet_native_bounds'] = bounds(out['packet_native_xy'])
    uv_words = [list(struct.unpack_from('<2I', packet, 48+32*i)) for i in range(count)]
    out['packet_uv_words'] = uv_words
    out['packet_uv_texel_bounds'] = bounds([[u/16, v/16] for u, v in uv_words])
    tag, regs = struct.unpack_from('<2Q', packet)
    nreg = (tag >> 60) & 15 or 16
    prim = (tag >> 47) & 0x7ff
    descriptors = [(regs >> (4*i)) & 15 for i in range(nreg)]
    out['gif'] = dict(nloop=tag & 0x7fff, pre=bool(tag & (1 << 46)),
                      mode=(tag >> 58) & 3, prim=prim, registers=descriptors)
    expected = [6 + ((prim >> 9) & 1), 1] + [3, 5]*count
    if ((tag & 0x7fff) != 1 or not tag & (1 << 46) or
            ((tag >> 58) & 3) != 0 or descriptors != expected or
            (prim & 7) != (6 if count == 2 else 4)):
        out['unknowns'].append('Unsupported GIF topology/register layout; no tuple matching.')
        return out
    # GS packed_one XYZ2: X/Y low16, full Z; UV low14. ADC inhibits kick.
    vertices = [dict(xyz=[w[0] & 0xffff, w[1] & 0xffff, w[2]],
                     uv=[u & 0x3fff, v & 0x3fff], adc=bool(w[3] & 0x8000))
                for w, (u, v) in zip(words, uv_words)]
    out['packet_gs_vertices'] = vertices
    out['packet_gs_uv_texel_bounds'] = bounds([[u/16, v/16] for u, v in
                                              (v['uv'] for v in vertices)])
    out['packet_rgba'] = [v & 255 for v in struct.unpack_from('<4I', packet, 32)]
    out['packet_tex0'] = struct.unpack_from('<Q', packet, 16)[0]
    out['supported'] = True
    windows = [(0, 1)] if count == 2 else [(0, 1, 2), (1, 2, 3)]
    out['expected_primitives'] = [dict(vertex_indices=list(ids),
        kick_enabled=not vertices[ids[-1]]['adc']) for ids in windows]
    out['unknowns'].append('Candidate bytes and tuple equality do not certify emission or attribution.')
    return out


def parse_art(path, limits):
    issues = Issues()
    header = footer = None
    rows = []
    seen = 0
    for number, text in lines(path, limits, issues):
        if not text:
            continue
        try:
            row = decode(text)
            kind = row.get('type')
            if footer is not None:
                raise ValueError('record after footer')
            if kind == 'header':
                if header is not None or seen:
                    raise ValueError('duplicate/late header')
                if row['format'] != 'AT1_ART_TRACE01' or row['record_limit'] != 4096:
                    raise ValueError('unsupported art trace format/bound')
                if uint(row['first']) > uint(row['last']):
                    raise ValueError('reversed EE interval')
                header = row
            elif kind == 'end':
                if uint(row['records']) != seen:
                    issues.add('footer_record_mismatch', number)
                if row['coverage_complete'] is not False:
                    raise ValueError('unsupported complete-coverage claim')
                footer = row
                if row['reason'] not in ('record_limit', 'frame_interval_end',
                                         'process_exit', 'session_end', 'output_failure'):
                    issues.add('unsupported_footer_reason', number, row['reason'])
                elif row['reason'] in ('record_limit', 'output_failure'):
                    issues.add('producer_' + row['reason'], number)
            elif kind == 'sprite':
                seen += 1
                if seen > limits.max_rows:
                    issues.add('parser_row_limit', number)
                    break
                item = source_sprite(row, number)
                rows.append(item)
                if header and not header['first'] <= item['ee_frame'] <= header['last']:
                    issues.add('ee_frame_outside_header', number)
                if not item['supported']:
                    issues.add('unsupported_sprite', number, item['packet_status'])
            else:
                issues.add('unsupported_art_record', number, str(kind))
        except (KeyError, ValueError, TypeError, RecursionError, struct.error) as exc:
            issues.add('invalid_art_record', number, str(exc))
    if header is None:
        issues.add('missing_header')
    if footer is None:
        issues.add('missing_footer')
    if not rows:
        issues.add('no_sprite_rows')
    return dict(path=str(path), header=header, footer=footer, rows_seen=seen,
                rows_decoded=len(rows), coverage_complete=False,
                issues=issues.report()), rows


def gs_primitive(row, line, index, segment):
    for key in ['render_frame', 'primitive', 'attr'] + GS_STATE:
        uint(row[key])
    if type(row['admitted_by_draw_filter']) is not bool:
        raise ValueError('draw-filter admission must be boolean')
    vertices = row['vertices']
    if not isinstance(vertices, list) or not 1 <= len(vertices) <= 3:
        raise ValueError('expected one to three GS vertices')
    for v in vertices:
        vector(v['xyz'], 3, 32)
        vector(v['uv'], 2, 14)
        vector(v['rgba'], 4, 8)
        vector(v['stq_bits'], 3, 32)
        uint(v['fog'], 8)
        if any(x > 0xffff for x in v['xyz'][:2]):
            raise ValueError('GS XY exceeds packed coordinate range')
    attr = row['attr']
    kind = attr & 7
    needed = 1 if kind in (0, 7) else 2 if kind in (1, 2, 6) else 3
    if len(vertices) != needed:
        raise ValueError('vertex count disagrees with primitive topology')
    ofx = row['xyoffset'] & 0xffff
    ofy = (row['xyoffset'] >> 32) & 0xffff
    xy = [[(v['xyz'][0]-ofx)/16, (v['xyz'][1]-ofy)/16] for v in vertices]
    box = bounds(xy)
    sc = row['scissor']
    scissor = [sc & 0x7ff, (sc >> 32) & 0x7ff,
               (sc >> 16) & 0x7ff, (sc >> 48) & 0x7ff]
    valid_scissor = scissor[0] <= scissor[2] and scissor[1] <= scissor[3]
    sc_area = [scissor[0], scissor[1], scissor[2]+1, scissor[3]+1]
    clipped = intersect(box, sc_area) if valid_scissor else None
    # This is the raster.cpp triangle/sprite integer bounding loop, NOT coverage.
    lattice = None
    if kind in (3, 4, 5, 6) and valid_scissor:
        candidate = [max(scissor[0], math.ceil(box[0])), max(scissor[1], math.ceil(box[1])),
                     min(scissor[2], math.ceil(box[2])-1), min(scissor[3], math.ceil(box[3])-1)]
        if candidate[0] <= candidate[2] and candidate[1] <= candidate[3]:
            lattice = candidate
    if not valid_scissor:
        relation = 'empty_scissor'
    elif kind in (0, 1, 2, 7):
        relation = 'point_line_or_reserved_not_classified'
    elif clipped is None:
        relation = 'bbox_outside_scissor_or_degenerate'
    else:
        relation = 'bbox_inside_scissor' if clipped == box else 'bbox_partially_clipped'
    tex0, clamp = row['tex0'], row['clamp']
    raw_uv = [[v['uv'][0]/16, v['uv'][1]/16] for v in vertices]
    return dict(index=index, line=line, segment=segment, render_frame=row['render_frame'],
        primitive=row['primitive'], attr=attr, kind=kind,
        admitted_by_draw_filter=row['admitted_by_draw_filter'],
        state={key: row[key] for key in GS_STATE}, vertices=vertices,
        xyoffset_fixed=[ofx, ofy], screen_xy=xy, screen_bbox=box,
        scissor_inclusive=scissor, bbox_scissor_intersection=clipped,
        scissor_relation=relation, raster_bbox_samples_inclusive=lattice,
        raw_uv_texel_bounds=bounds(raw_uv),
        uv_interpretation=('fixed_uv' if attr & 0x100 else 'stq_not_analyzed') if attr & 0x10
                          else 'texture_disabled',
        texture=dict(tbp=tex0 & 0x3fff, tbw=(tex0 >> 14) & 63, psm=(tex0 >> 20) & 63,
                     declared_wh=[1 << ((tex0 >> 26) & 15), 1 << ((tex0 >> 30) & 15)],
                     clamp_modes=[clamp & 3, (clamp >> 2) & 3],
                     region_u=[(clamp >> 4) & 1023, (clamp >> 14) & 1023],
                     region_v=[(clamp >> 24) & 1023, (clamp >> 34) & 1023]))


def parse_gs(path, limits):
    issues = Issues()
    rows = []
    seen = 0
    limit_marker = False
    previous = None
    segment = 0
    prefixed = 0
    for number, text in lines(path, limits, issues):
        if text.startswith('[gs-raw-limit]'):
            limit_marker = True
            issues.add('producer_record_limit', number, text)
            continue
        marker = text.find('[gs-raw]')
        if marker < 0:
            continue
        if text.count('[gs-raw]') != 1:
            issues.add('ambiguous_gs_raw_marker', number)
            continue
        # Native stderr can contain a partial prefix from another thread before
        # this one atomic fwrite. Its JSON + newline itself is not interleaved.
        if marker:
            prefixed += 1
        text = text[marker:]
        seen += 1
        if seen > limits.max_rows:
            issues.add('parser_row_limit', number)
            break
        try:
            row = decode(text[len('[gs-raw]'):].strip())
            identity = (uint(row['render_frame']), uint(row['primitive']))
            if previous is not None and identity <= previous:
                segment += 1
                issues.add('nonmonotonic_gs_identity_new_segment', number)
            item = gs_primitive(row, number, len(rows), segment)
            rows.append(item)
            previous = identity
        except (KeyError, ValueError, TypeError, RecursionError) as exc:
            issues.add('invalid_gs_record', number, str(exc))
    if seen == 4096 and not limit_marker:
        issues.add('producer_limit_possible_without_marker')
    if not rows:
        issues.add('no_ungrouped_gs_rows')
    return dict(path=str(path), rows_seen=seen, rows_decoded=len(rows),
                interleaved_prefix_rows=prefixed, producer_limit_marker=limit_marker, coverage_complete=False,
                footer_contract='GS raw has no footer; EOF does not certify coverage.',
                issues=issues.report()), rows


def tuple_key(vertices):
    return tuple(tuple(v['xyz'] + v['uv']) for v in vertices)


def correspond(sprites, primitives, limits):
    index = defaultdict(list)
    for gs in primitives:
        index[(gs['kind'], tuple_key(gs['vertices']))].append(gs)
    remaining = limits.max_links
    total = emitted = 0
    anchors = set()
    for sprite in sprites:
        if not sprite['supported']:
            continue
        vertices = sprite['packet_gs_vertices']
        for expected in sprite['expected_primitives']:
            ids = expected['vertex_indices']
            matches = index.get((sprite['gif']['prim'] & 7,
                                 tuple_key([vertices[i] for i in ids])), []) if expected['kick_enabled'] else []
            total += len(matches)
            selected = matches[:remaining]
            remaining -= len(selected)
            emitted += len(selected)
            result = dict(vertex_indices=ids, kick_enabled=expected['kick_enabled'],
                match_count=len(matches), matches_omitted_by_limit=len(matches)-len(selected),
                status='ambiguous_tuple_candidates' if len(matches) > 1 else
                       'single_tuple_candidate' if matches else 'no_observed_tuple_match', matches=[])
            for gs in selected:
                anchors.add(gs['index'])
                result['matches'].append(dict(gs_index=gs['index'], line=gs['line'],
                    segment=gs['segment'], render_frame=gs['render_frame'], primitive=gs['primitive'],
                    admitted_by_draw_filter=gs['admitted_by_draw_filter'],
                    attr_equals_packet_prim=gs['attr'] == sprite['gif']['prim'],
                    tex0_equals_packet=gs['state']['tex0'] == sprite['packet_tex0'],
                    rgba_equals_packet=all(v['rgba'] == sprite['packet_rgba'] for v in gs['vertices']),
                    active_fixed_uv=gs['uv_interpretation'] == 'fixed_uv'))
            sprite['primitive_correspondences'].append(result)
    return dict(basis='Ordered XYZ2/UV after GS packed masks + primitive topology; no clock join. '
                     'State comparisons are separate; tuple match is not unique attribution.',
                total_tuple_candidates=total, emitted_links=emitted,
                links_omitted_by_limit=total-emitted), anchors


def later_overlaps(primitives, anchors, limits):
    output = []
    for anchor in sorted(anchors):
        a = primitives[anchor]
        if not a['admitted_by_draw_filter'] or a['bbox_scissor_intersection'] is None:
            continue
        for b in primitives[anchor+1:]:
            if (a['segment'] != b['segment'] or a['render_frame'] != b['render_frame'] or
                    b['primitive'] <= a['primitive'] or not b['admitted_by_draw_filter'] or
                    b['bbox_scissor_intersection'] is None):
                continue
            overlap = intersect(a['bbox_scissor_intersection'], b['bbox_scissor_intersection'])
            if overlap:
                if len(output) == limits.max_overlaps:
                    return dict(candidates=output, scan_complete=False,
                                reason='overlap_output_limit; further overlaps unknown')
                output.append(dict(anchor_gs_index=anchor, later_gs_index=b['index'],
                    render_frame=a['render_frame'], bbox_intersection=overlap,
                    same_frame_register=a['state']['frame'] == b['state']['frame']))
    return dict(candidates=output, scan_complete=True,
                reason='Only decoded, selected same-segment/render-frame bbox candidates; not pixel proof.')


def analyze(art_path, gs_path=None, limits=None):
    limits = limits or Limits()
    art, sprites = parse_art(art_path, limits)
    gs, primitives = parse_gs(gs_path, limits) if gs_path is not None else (None, [])
    matching, anchors = correspond(sprites, primitives, limits)
    overlaps = later_overlaps(primitives, anchors, limits)
    partial = (bool(art['issues']['counts']) or bool(gs and gs['issues']['counts']) or
               matching['links_omitted_by_limit'] > 0 or not overlaps['scan_complete'])
    return dict(format='AT1_ART_INSPECTION01', status='partial' if partial else 'ok',
        limits=vars(limits), inputs=dict(art=art, gs=gs), sprites=sprites, gs_primitives=primitives,
        correspondence=matching, later_bbox_overlap_candidates=overlaps,
        conclusions=dict(foreground_defect='not_established', pixel_visibility='unknown',
                         displayed_image_binding='unknown', coverage_complete=False),
        caveats=[
            'EE clock, render_frame and acknowledged image are separate domains; never joined numerically.',
            'Native XY subtracts source bias 1728/1824; GS screen XY subtracts actual XYOFFSET instead.',
            'Scissor intersection and raster bbox samples are geometry bounds, not triangle pixel coverage.',
            'Raw UV extrema, TEX0 dimensions and CLAMP do not establish artwork/atlas content or sampled alpha.',
            'Missing tuple matches do not prove cull; multiple source/GS matches retain ambiguity.',
            'Later bbox overlap alone proves neither foreground identity nor depth/alpha/blend/pixel occlusion.',
            'No native/GS rows certify the final displayed image; capture filtering and timing remain external.'
        ])


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--art', required=True, type=Path, help='NEW native JSONL, including header/footer')
    parser.add_argument('--gs', type=Path, help='log containing ungrouped [gs-raw] JSON (not [gs-draw])')
    parser.add_argument('--output', type=Path, help='new report path (exclusive create); default stdout')
    for key, value in vars(Limits()).items():
        parser.add_argument('--' + key.replace('_', '-'), type=int, default=value)
    args = parser.parse_args(argv)
    try:
        limits = Limits(**{key: getattr(args, key) for key in vars(Limits())})
        result = analyze(args.art, args.gs, limits)
        text = json.dumps(result, ensure_ascii=False, indent=2, allow_nan=False) + '\n'
        if args.output:
            with args.output.open('x', encoding='utf-8') as stream:
                stream.write(text)
        else:
            sys.stdout.write(text)
        return 0 if result['status'] == 'ok' else 2
    except (OSError, ValueError) as exc:
        print(f'inspect_art_trace: {exc}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
