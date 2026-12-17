#!/usr/bin/env python3
"""Read-only review of a local same-disc cold restart QA experiment."""
import argparse
import hashlib
from pathlib import Path
import re

RETAIL_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
PLAYER_QA_SHA256 = '1410cc5c50589b64846a455a284395824e6013d2b4d94dd0305a2fbd20b731ed'
PATH_NAME = b'cdrom0:\\SLPS_256.04;1\0'
SYSCALL = re.compile(r'^\[sys\] f(\d+) (\w+)\(0x([0-9A-Fa-f]+)\) ((?:[0-9A-Fa-f]{8} ){4})'
                     r'from 0x([0-9A-Fa-f]{8}) ra 0x([0-9A-Fa-f]{8}) thread (\d+)$')
PEEK = re.compile(r'^\[peek\] (000000[45]0):((?: [0-9A-Fa-f]{8}){4})$')
HALT = '[ee] halted: program asked to run another executable'
STOP = re.compile(r'^\[ee\] stopped after (\d+) frames, \d+ cycles: program asked to run another executable$')

def has_exact_restart(log: str, status: int) -> bool:
    if status != 0:
        return False
    match = None
    halt_at = None
    stopped = None
    peek = {}
    for index, line in enumerate(log.splitlines()):
        if line.startswith(('[crash]', '[ee] session aborted', '[state] cannot', '[qa-step] halted')):
            return False
        syscall = SYSCALL.fullmatch(line)
        if syscall:
            if match is not None or syscall[2] != 'LoadExecPS2':
                return False
            match = (index, syscall)
        elif line == HALT:
            if halt_at is not None:
                return False
            halt_at = index
        elif row := PEEK.fullmatch(line):
            if row[1] in peek:
                return False
            peek[row[1]] = (index, b''.join(int(word,16).to_bytes(4,'little') for word in row[2].split()))
        elif end := STOP.fullmatch(line):
            if stopped is not None:
                return False
            stopped = (index, int(end[1]))
    if match is None or halt_at is None or stopped is None:
        return False
    index, m = match
    if int(m[3], 16) != 6 or m[4].lower().split()[:3] != ['00000040', '00000000', '00000004']:
        return False
    if (int(m[5], 16), int(m[6], 16), int(m[7])) != (0x00342d24, 0x00108e48, 1):
        return False
    if int(m[1]) != stopped[1] or set(peek) != {'00000040', '00000050'}:
        return False
    (i40, p40), (i50, p50) = (peek[key] for key in ('00000040', '00000050'))
    return index < halt_at < i40 < i50 < stopped[0] and (p40 + p50).startswith(PATH_NAME)

def selftest() -> None:
    event = '[sys] f11846 LoadExecPS2(0x06) 00000040 00000000 00000004 00000000 from 0x00342D24 ra 0x00108E48 thread 1'
    blocks = PATH_NAME.ljust(32, b'\0')
    peek = '\n'.join(f'[peek] {addr:08X}: ' + ' '.join(f'{int.from_bytes(chunk[i:i+4], "little"):08X}' for i in range(0,16,4))
                     for addr, chunk in zip((0x40, 0x50), (blocks[:16], blocks[16:])))
    success = '\n'.join([event, HALT, peek, '[ee] stopped after 11846 frames, 58230495888 cycles: program asked to run another executable'])
    assert has_exact_restart(success, 0)
    tests = [
        (success, 137), (success, 2), (success.replace('0x00108E48', '0x00108E44'), 0),
        (success.replace('0x00342D24', '0x00342D20'), 0), (success.replace('thread 1','thread 2'), 0),
        (success.replace('0x06','0x07'), 0), (success.replace('00000040 00000000','00000040 00000001'), 0),
        (success.replace('00000040 00000000','00000041 00000000'), 0),
        (success.replace(' 6F726463', ' 6F726465'), 0),
        (success.replace(HALT, '[ee] halted: Exit'), 0), (success.replace(HALT, '[ee] halted: window closed'), 0),
        (event+'\n'+success, 0), (success+'\n[crash] mock crash', 0),
        (event + '\n' + HALT, 0), (success.replace('after 11846', 'after 11847'), 0),
    ]
    for index, (log, code) in enumerate(tests, 1):
        assert not has_exact_restart(log, code), f'negative accepted: {index}'
    print(f'Guard: exact positive and {len(tests)} negatives passed.')

def digest(path: Path) -> str:
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def check(args):
    if digest(args.install / 'boot.elf') != RETAIL_SHA256:
        raise ValueError('unrecognized retail boot image')
    if digest(args.player) != args.player_sha256:
        raise ValueError('PLAYER differs from the expected diagnostic binary')
    with args.log.open('rb') as log:
        body = log.read((4 << 20) + 1)
    if len(body) > 4 << 20:
        raise ValueError('receipt too large; use the scoped syscall diagnostic')
    if not has_exact_restart(body.decode('utf-8', 'replace'), args.status):
        raise ValueError('no admitted same-disc restart receipt')
    print('Expected same-disc request and clean termination observed. Nothing launched.')


def compare(args):
    if len(set(args.frames)) != len(args.frames) or any(not 0 < n <= 540000 for n in args.frames):
        raise ValueError('capture markers must be distinct supported frame numbers')
    mismatches = []
    for frame in args.frames:
        name = f'frame_{frame:05d}.ppm'
        if digest(args.post / name) != digest(args.cold / name):
            mismatches.append(frame)
    if mismatches:
        raise ValueError('different captured pixels at markers: ' + ', '.join(map(str, mismatches)))
    if args.cards and len({digest(card) for card in args.cards}) != 1:
        raise ValueError('card bytes differ')
    print(f'{len(args.frames)} paired frame(s) byte-identical.')
    if args.cards:
        print('The supplied card copies are byte-identical.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(required=True)
    guard = modes.add_parser('check', help='check one locally recorded defeat receipt')
    guard.add_argument('--log', type=Path, required=True)
    guard.add_argument('--status', type=int, required=True, help='exit status recorded by the parent runner')
    guard.add_argument('--install', type=Path, required=True)
    guard.add_argument('--player', type=Path, required=True)
    guard.add_argument('--player-sha256', default=PLAYER_QA_SHA256,
                       help='exact pinned SHA-256 for an independently reviewed diagnostic build')
    guard.set_defaults(entry=check)
    paired = modes.add_parser('compare', help='compare explicit markers and optional card copies from completed runs')
    paired.add_argument('--post', type=Path, required=True)
    paired.add_argument('--cold', type=Path, required=True)
    paired.add_argument('--frames', type=int, nargs='+', required=True)
    paired.add_argument('--cards', type=Path, nargs='+', help='at least two authorized QA card copies')
    paired.set_defaults(entry=compare)
    tests = modes.add_parser('selftest', help='exercise the parser with synthetic receipts, without PLAYER')
    tests.set_defaults(entry=lambda _: selftest())
    args = parser.parse_args()
    if getattr(args, 'cards', None) and len(args.cards) < 2:
        parser.error('--cards requires at least two copies')
    try:
        args.entry(args)
    except (OSError, ValueError) as error:
        parser.exit(1, f'refused: {error}\n')


if __name__ == '__main__':
    main()
