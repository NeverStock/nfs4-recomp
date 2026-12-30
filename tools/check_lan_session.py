"""Validate logs of one moving LAN 5 race started via the native game menu."""
import argparse
from pathlib import Path
import re


def check(logs, min_tick):
    count = len(logs)
    if not 2 <= count <= 4:
        raise ValueError('supply the host log followed by one to three guest logs')
    seats, grid, rules, ids = set(), set(), set(), set()
    for index, path in enumerate(logs):
        lines = path.read_text(encoding='utf8', errors='replace')
        def require(ok, issue):
            if not ok:
                raise ValueError(f'{path}: {issue}')

        def extract(pattern):
            rows = re.findall(r'\[LAN\] ' + pattern, lines)
            require(len(rows) == 1, 'expected one ' + pattern)
            return tuple(map(int, rows[0]))

        require('[LAN] menu opened' in lines and f'[LAN] menu start {count} drivers' in lines,
                'native lobby did not launch all drivers')
        states = re.findall(r'\[LAN\] status (\d+)', lines)
        require(states == [('2' if index else '1'), '3', '4', '5', '6'], f'status sequence {states}')
        require(not re.search(r'\[LAN\] (timeout|invalid|driver \d+ left|roster error)', lines),
                'failed session or malformed vehicle')
        peers = re.findall(r'\[LAN\] paired (\w+) with (\w+)', lines)
        if not index:
            require(len(peers) == count-1, 'pair count')
            host = peers[0][0]
            ids = {peer for owner, peer in peers if owner == host}
            require(len(ids) == count-1, 'duplicate endpoint')
        else:
            require(len(peers) == 1 and peers[0][1] == host and peers[0][0] in ids, 'wrong room')
            ids.remove(peers[0][0])
        seat, size, mode, laps, cars = extract(r'driver (\d+) of (\d+) mode (\d+) laps (\d+) cars (\d+)')
        track, flags, pos = extract(r'setup track (\d+) flags (\d+) grid (\d+)')
        require(size == count and 1 <= seat <= size and seat not in seats, 'invalid seat')
        require(1 <= pos <= cars and pos not in grid, 'invalid starting position')
        seats.add(seat)
        grid.add(pos)
        song = re.findall(r'\[LAN\] music position (\d+)', lines)
        require(song and int(song[0]), 'no music selection')
        rules.add((track, flags, mode, laps, cars, song[0]))
        ticks = [tuple(map(int, row)) for row in re.findall(
            r'\[LAN\] tick (\d+) rx (\d+) seq (\d+) own -?\d+ -?\d+ peer -?\d+ -?\d+ speed (-?\d+) (-?\d+)', lines)]
        require(ticks and min(ticks[-1][:3]) >= min_tick, 'not enough updates from both cars')
        require(any(abs(a) > 3 and abs(b) > 3 for _, _, _, a, b in ticks), 'no simultaneous motion')
        print(f'Driver {seat}, grid {pos}, last tick {ticks[-1][0]}, rx {ticks[-1][1]}')
    if len(rules) != 1:
        raise ValueError(f'Inconsistent settings: {rules}')
    track, _, mode, laps, cars, song = rules.pop()
    print(f'PASS native LAN, {count} players, track {track}, mode {mode}, {laps} laps, {cars} cars, playlist position {song}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', type=Path, nargs='+', help='host log followed by guest logs')
    parser.add_argument('--min-tick', type=int, default=450)
    args = parser.parse_args()
    check(args.logs, args.min_tick)
