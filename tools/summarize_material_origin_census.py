#!/usr/bin/env python3
"""Validate one retained material-origin census and report observed CLUT lineage.

No draw admission: recorded addresses and decoded offsets are observations,
not asset identities. No slot state is assumed at the start of a submit.
"""
import argparse
from collections import Counter, defaultdict
from hashlib import sha256
import json
from pathlib import Path
from zipfile import ZipFile

from at1_tim2 import inspect_tim2

PREFIX = '[material-census] '
TAIL = '[at1-tail-work] '
SLOTS = 2048
ENTRIES = 512
LOG_LIMIT = 64 << 20
JOURNAL_LIMIT = 96 << 20
INDEXED = {0x13: 256, 0x1B: 256, 0x14: 16, 0x24: 16, 0x2C: 16}
NO_DECODE = 0xFFFFFFFF


def fields(line):
    pairs = [word.split('=', 1) for word in line.split()]
    row = dict(pairs)
    if len(row) != len(pairs):
        raise ValueError('duplicate census field')
    return row


def require(ok, message):
    if not ok:
        raise ValueError(message)


def check_assets(rows, raw):
    assets, end = [], 0
    for row in rows:
        start, size = int(row['offset']), int(row['bytes'])
        require(row['stored'] == '1' and start == end and 8 <= size <= 2 << 20 and size <= len(raw) - end,
                'invalid or incomplete asset journal range')
        end += size
        payload = raw[start:end]
        require(sha256(payload).hexdigest() == row['sha256'], 'asset journal SHA-256 mismatch')
        fmt = row['format']
        require((fmt == 'TIM' and payload.startswith(b'\x10\0\0\0')) or
                (fmt == 'TIM2' and payload.startswith(b'TIM2')), 'asset journal format mismatch')
        metadata = inspect_tim2(payload) if fmt == 'TIM2' else {}
        assets.append({**row, **{k: int(row[k]) for k in ('offset', 'bytes', 'ee', 'id')},
                       'pictures': metadata.get('pictures', [])})
    require(end == len(raw), 'asset journal has unclaimed bytes')
    return assets


def summarize(text, raw, source, selected_cbps):
    rows, tails = defaultdict(list), []
    for line in text.splitlines():
        if line.startswith(PREFIX):
            row = fields(line[len(PREFIX):])
            require('gap' not in row, f'census gap: {row.get("gap")}')
            kind = row['kind']
            require(kind in ('asset', 'submit', 'command', 'clut', 'decode', 'reader'), 'unknown census row')
            rows[kind].append(row)
        elif line.startswith(TAIL):
            row = fields(line[len(TAIL):])
            if int(row['source']) == source:
                tails.append(row)
    assets = check_assets(rows['asset'], raw)
    submits = [row for row in rows['submit'] if int(row['source']) == source]
    require(len(submits) == 1, 'select a source described by one retained submit')
    serial = submits[0]['serial']
    tails = [row for row in tails if row['serial'] == serial]
    require(len(tails) == 1, 'no unique execution counter for source and serial')
    tail = tails[0]
    commands = {}
    for row in rows['command']:
        if row['serial'] == serial:
            cmd = int(row['command'])
            require(cmd not in commands and row['active'] in ('0', '1'), 'duplicate or invalid command')
            commands[cmd] = row
    require(sorted(commands) == list(range(int(submits[0]['commands']))) and len(commands) == int(tail['raw']),
            'incomplete submit command range')
    active = Counter(row['pipeline'] for row in commands.values() if row['active'] == '1')
    for pipe, field in (('load_clut', 'clut'), ('raster', 'raster'), ('decode', 'decode'), ('upload', 'upload')):
        require(active[pipe] == int(tail[field].split('/')[0]), f'{pipe}: execution count mismatch')

    by_cmd = defaultdict(list)
    for kind, pipe in (('clut', 'load_clut'), ('decode', 'decode'), ('reader', 'raster')):
        for row in rows[kind]:
            if row['serial'] != serial:
                continue
            cmd = int(row['command'])
            require(cmd in commands and commands[cmd]['pipeline'] == pipe, f'{kind}: invalid command association')
            if kind == 'clut':
                require(row['active'] == commands[cmd]['active'], 'CLUT row active flag mismatch')
            by_cmd[cmd].append(row)

    setups = {}
    for items in by_cmd.values():
        for row in items:
            if row['kind'] == 'reader':
                setup = int(row['setup'])
                require(setup not in setups, 'duplicate raster setup')
                setups[setup] = row
    slots, decode, loads = {}, [], []
    latest = {} # exact writer of the slot, separate from inherited per-entry writer
    pairs, classes = defaultdict(Counter), defaultdict(set)
    for cmd, command in sorted(commands.items()):
        if command['active'] != '1':
            continue
        pipe, items = command['pipeline'], by_cmd[cmd]
        if pipe in ('load_clut', 'decode'):
            items = sorted(items, key=lambda row: int(row['record']))
            require(items and [int(row['record']) for row in items] == list(range(len(items))),
                    f'{pipe}: incomplete command records')
        if pipe == 'load_clut':
            for row in items:
                src, dst, first, count = (int(row[k]) for k in ('from', 'to', 'first', 'entries'))
                require(0 <= src < SLOTS and 0 <= dst < SLOTS and 0 <= first < ENTRIES and count in (16, 256),
                        'CLUT slot/range out of bounds')
                writers = list(slots.get(src, (None,) * ENTRIES))
                ident = len(loads)
                loads.append(row)
                latest[dst] = ident
                for i in range(first, first + count):
                    writers[i % ENTRIES] = ident
                slots[dst] = writers
                classes[cmd].add(int(row['cbp'], 16) in selected_cbps)
        elif pipe in ('raster', 'decode'):
            for row in items:
                raster = pipe == 'raster'
                setup = row if raster else setups.get(int(row['setup']))
                if not raster and setup:
                    require(all(setup[k] == row[k] for k in ('slot', 'psm', 'tbp', 'cpsm', 'csa')) and
                            setup['new_decode'] == '1' and setup['decoded_offset'] == row['dst'] and
                            int(setup['command']) > cmd, 'decode consumer setup mismatch')
                psm, slot, csa = int(row['psm'], 16), int(row['slot']), int(row['csa'], 16)
                count = INDEXED.get(psm)
                if not count or (raster and row['textured'] != '1'):
                    if not raster:
                        decode.append({'setup': int(row['setup']), 'slot': slot, 'indexed': False})
                    continue
                require(0 <= slot < SLOTS and 0 <= csa < 32, 'indexed setup slot/CSA out of bounds')
                first = (csa & 15) * 16 if count == 16 else 0
                contributors = Counter(slots.get(slot, (None,) * ENTRIES)[first:first + count])
                fresh = latest.get(slot)
                key = (row['tbp'], psm, loads[fresh]['cbp'] if fresh is not None else None)
                if raster:
                    use = 'setup_with_decoded_color' if int(row['decoded_offset']) != NO_DECODE else 'setup_in_place'
                    pairs[key][use] += 1
                    if fresh is not None and contributors == {fresh: count}:
                        pairs[key]['setup_slot_range_entirely_fresh'] += 1
                else:
                    decode.append({'command': cmd, 'setup': int(row['setup']), 'slot': slot, 'psm': row['psm'],
                                   'tbp': row['tbp'], 'reader_proof': setup['proof'] if setup else None,
                                   'fresh_entries': contributors.get(fresh, 0) if fresh is not None else 0,
                                   'unknown_entries': contributors.get(None, 0),
                                   'writers': [{'entries': n, **{k: loads[j][k] for k in ('cbp', 'cpsm', 'csm', 'command', 'record')}}
                                               for j, n in contributors.items() if j is not None]})
    require(len(decode) == int(tail['decode_requests']), 'decode request count mismatch')
    return {'source': source, 'serial': int(serial), 'raw_commands': len(commands), 'active_dispatches': dict(active),
            'pc_scene': tail['pc_scene'] == '1', 'clut_records_by_cbp': dict(Counter(row['cbp'] for row in loads)),
            'selected_cbps': [f'{x:x}' for x in sorted(selected_cbps)],
            'selected_only_clut_dispatches': sum(tags == {True} for tags in classes.values()),
            'selected_mixed_clut_dispatches': [cmd for cmd, tags in classes.items() if tags == {False, True}],
            'indexed_raster_setups': [{'tbp': tbp, 'psm': f'{psm:x}', 'last_slot_writer_cbp': cbp, **counts}
                                      for (tbp, psm, cbp), counts in pairs.items()],
            'decode': decode, 'journal_sha256': sha256(raw).hexdigest(), 'assets': assets}


def main():
    arg = argparse.ArgumentParser(description=__doc__)
    arg.add_argument('probe', type=Path, help='public-probe.zip with native.log')
    arg.add_argument('journal', type=Path, help='material-origin.bin from the same run')
    arg.add_argument('--source', type=int, required=True)
    arg.add_argument('--cbp', action='append', default=[], type=lambda n: int(n, 16), help='observed palette base, hex')
    args = arg.parse_args()
    try:
        with ZipFile(args.probe) as z, args.journal.open('rb') as stream:
            log, = (i for i in z.infolist() if i.filename == 'native.log')
            require(log.file_size <= LOG_LIMIT, 'native.log exceeds census bound')
            raw = stream.read(JOURNAL_LIMIT + 1)
            require(len(raw) <= JOURNAL_LIMIT, 'journal exceeds census bound')
            result = summarize(z.read(log).decode('utf-8'), raw, args.source, set(args.cbp))
    except (ValueError, KeyError) as exc:
        arg.error(str(exc))
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
