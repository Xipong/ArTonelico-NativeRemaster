"""Read the bounded opt-in native timestamp journal; never infer missing GPU time."""
from collections import defaultdict
import math
import re

PREFIX = '[at1-gpu-pass] '
COUNTER_PREFIX = '[at1-gpu-invocations] '
COUNTERS = re.compile(r'submit=(\d+) list=(\d+) scope=(\d+) pass=(\d+) vertex=(\d+) fragment=(\d+) compute=(\d+)')
BEGIN = re.compile(r'begin version=1 period_ns=([\d.eE+-]+) valid_bits=(\d+) first=(\d+) last=(\d+)')
LIST = re.compile(r'submit=(\d+) list=(\d+) scopes=(\d+) dropped=(\d+)')
SCOPE = re.compile(r'submit=(\d+) list=(\d+) scope=(\d+) pass=(\d+) kind=(render_pass|graphics|compute|transfer) '
                   r'phase_hex=([0-9a-f]+|-) label_hex=([0-9a-f]+|-) pipeline=(\d+) '
                   r'begin_tick=(\d+|-) end_tick=(\d+|-) elapsed_ns=(\d+|-)')
END = re.compile(r'end lists=(\d+) scopes=(\d+) dropped=(\d+) skipped_lists=(\d+) skipped_scopes=(\d+) pending=(\d+)')


def _decode(value):
    try:
        return '' if value == '-' else bytes.fromhex(value).decode('utf-8')
    except (ValueError, UnicodeError) as error:
        raise ValueError('invalid GPU scope label') from error


def read_passes(lines):
    header = footer = None
    lists = {}
    scope_count = 0
    counts = {}
    for raw in lines:
        # Optional invocation records are not included in the footer totals.
        if header is not None and footer is None and raw.startswith('[log] local log truncated '):
            raise ValueError('incomplete GPU pass journal in local log; use the full launcher log or stderr')
        if raw.startswith(COUNTER_PREFIX):
            match = COUNTERS.fullmatch(raw[len(COUNTER_PREFIX):].rstrip('\r\n'))
            if not match or header is None or footer is not None:
                raise ValueError('invalid GPU invocation record')
            submit, ordinal, scope, pass_id, vs, fs, cs = map(int, match.groups())
            key = submit, ordinal, scope
            if key in counts:
                raise ValueError('duplicate GPU invocation record')
            counts[key] = pass_id, dict(vertex=vs, fragment=fs, compute=cs)
            continue
        if not raw.startswith(PREFIX):
            continue
        line = raw[len(PREFIX):].rstrip('\r\n')
        if match := BEGIN.fullmatch(line):
            if header is not None:
                raise ValueError('multiple GPU pass journals: submission indices may be reused across devices')
            period, bits, first, last = float(match[1]), *map(int, match.groups()[1:])
            if not math.isfinite(period) or period <= 0 or not 1 <= bits <= 64 or not 1 <= first <= last:
                raise ValueError('invalid GPU timestamp clock or capture range')
            header = dict(period_ns=period, valid_bits=bits, first_submit=first, last_submit=last)
            continue
        if line.startswith('disabled:'):
            if header is not None:
                raise ValueError('ambiguous GPU pass journal/device reset')
            continue
        if header is None or footer is not None:
            raise ValueError('GPU pass row outside its journal')
        if match := LIST.fullmatch(line):
            submit, ordinal, count, dropped = map(int, match.groups())
            key = submit, ordinal
            if key in lists or not header['first_submit'] <= submit <= header['last_submit']:
                raise ValueError('duplicate or out-of-range GPU command list')
            lists[key] = dict(submit=submit, list=ordinal, expected=count, dropped=dropped, scopes=[])
        elif match := SCOPE.fullmatch(line):
            submit, ordinal, scope, pass_id = map(int, match.groups()[:4])
            kind, phase, label, pipeline, a, b, ns = match.groups()[4:]
            key = submit, ordinal
            if key not in lists or scope != len(lists[key]['scopes']) or scope >= lists[key]['expected']:
                raise ValueError('missing, duplicate or reordered GPU scope')
            if (kind in ('render_pass', 'graphics')) != bool(pass_id):
                raise ValueError('invalid render pass association')
            if (a, b, ns) == ('-', '-', '-'):
                start = end = elapsed = None
            elif '-' in (a, b, ns):
                raise ValueError('partially available GPU timestamp pair')
            else:
                start, end, elapsed = map(int, (a, b, ns))
                mask = (1 << header['valid_bits']) - 1
                if start > mask or end > mask:
                    raise ValueError('GPU tick outside valid-bit range')
                calculated = ((end - start) & mask) * header['period_ns']
                if abs(elapsed - calculated) > max(1.0, math.ulp(calculated)):
                    raise ValueError('GPU elapsed time does not match timestamp pair')
            lists[key]['scopes'].append(dict(scope=scope, pass_id=pass_id, kind=kind,
                phase=_decode(phase), label=_decode(label), pipeline=int(pipeline),
                begin_tick=start, end_tick=end, elapsed_ns=elapsed))
            scope_count += 1
        elif match := END.fullmatch(line):
            count, scopes, dropped, skipped_lists, skipped_scopes, pending = map(int, match.groups())
            if (count != len(lists) or scopes != scope_count or
                dropped != sum(row['dropped'] for row in lists.values()) or
                any(row['expected'] != len(row['scopes']) for row in lists.values())):
                raise ValueError('incomplete GPU pass journal')
            footer = dict(lists=count, scopes=scopes, dropped=dropped, skipped_lists=skipped_lists,
                          skipped_scopes=skipped_scopes, pending=pending)
        else:
            raise ValueError('malformed GPU pass journal row')
    if header is None or footer is None:
        raise ValueError('missing or incomplete GPU pass journal (enable AT1_VK_PASS_TIMING=1 and exit normally)')
    by_submit = defaultdict(list)
    for (submit, ordinal), row in sorted(lists.items()):
        for scope in row['scopes']:
            counters = counts.pop((submit, ordinal, scope['scope']), None)
            if counters is not None:
                pass_id, stages = counters
                if pass_id != scope['pass_id'] or scope['kind'] not in ('graphics', 'compute'):
                    raise ValueError('GPU invocation record does not match its shader scope')
                scope['invocations'] = stages
        del row['expected']
        by_submit[submit].append(row)
    if counts:
        raise ValueError('GPU invocations refer to a missing scope')
    unavailable = sum(s['elapsed_ns'] is None for row in lists.values() for s in row['scopes'])
    header.update(footer, unavailable=unavailable,
        complete=not any((footer['dropped'], footer['skipped_lists'], footer['skipped_scopes'], footer['pending'], unavailable)))
    return header, dict(by_submit)


def _max_scope(lists):
    return max((scope['elapsed_ns'] for row in lists for scope in row['scopes']
                if scope['elapsed_ns'] is not None), default=-1)


def describe_submission(index, lists, roles):
    # Scope intervals are intentionally nested/overlapping. The maximum is
    # useful for ranking; sums are non-exclusive and never queue-frame time.
    if lists is None:
        return dict(submit=index, roles=roles, recorded=False, max_scope_ns=None,
                    lists=[], pipeline_groups=[], top_scopes=[])
    ranked = []
    groups = defaultdict(list)
    for row in lists:
        for scope in row['scopes']:
            if scope['elapsed_ns'] is None:
                continue
            ranked.append(dict(list=row['list'], **scope))
            if scope['kind'] in ('graphics', 'compute'):
                key = scope['phase'], scope['kind'], scope['label'], scope['pipeline']
                groups[key].append(scope['elapsed_ns'])
    ranked.sort(key=lambda s: s['elapsed_ns'], reverse=True)
    pipelines = [dict(phase=key[0], kind=key[1], label=key[2], pipeline=key[3],
                      samples=len(values), max_ns=max(values), nonexclusive_sum_ns=sum(values))
                 for key, values in groups.items()]
    pipelines.sort(key=lambda row: row['max_ns'], reverse=True)
    return dict(submit=index, roles=roles, recorded=True,
                max_scope_ns=ranked[0]['elapsed_ns'] if ranked else None,
                dropped=sum(row['dropped'] for row in lists),
                unavailable=sum(s['elapsed_ns'] is None for row in lists for s in row['scopes']),
                lists=lists, pipeline_groups=pipelines, top_scopes=ranked[:12])


def select_submissions(capture, *, explicit=(), presents=None, lookback=0, limit=8):
    header, by_submit = capture
    roles = defaultdict(list)
    for index in explicit:
        if 'explicit' not in roles[index]:
            roles[index].append('explicit')
    if presents is not None:
        for index in presents:
            roles[index].append('exact-present')
            for previous in by_submit:
                if max(1, index - lookback) <= previous < index:
                    role = f'preceding:{index}'
                    if role not in roles[previous]:
                        roles[previous].append(role)
    elif not explicit:
        for index in sorted(by_submit, key=lambda n: (-_max_scope(by_submit[n]), n))[:limit]:
            roles[index].append('ranked-by-max-scope')
    return dict(gpu_capture=header, gpu_submissions=[describe_submission(i, by_submit.get(i), r)
                for i, r in roles.items()], note='GPU intervals are non-exclusive; preceding submissions are not attributed to the Present frame.')
