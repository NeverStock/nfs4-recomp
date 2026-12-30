"""Summarize PS Vita output timing without making claims about audible content."""
import argparse
import json
import re
from pathlib import Path

PERIOD = re.compile(r'^Audio period (\d+) priority (-?\d+) blocks (\d+) us (\d+) '
                    r'maxGap (\d+) maxMix (\d+) late (\d+) overruns (\d+) '
                    r'empty (\d+) errors (\d+) rc (-?\d+)$')
MIX = re.compile(r'^Audio mix (\d+) silent (\d+) repeated (\d+) starts (\d+) '
                 r'stops (\d+) restarts (\d+) stopWhileStarting (\d+)$')
STREAM = re.compile(r'^SPU stream (\d+) uploads (\d+) early (\d+) queued (\d+) protected (\d+) '
                    r'reads (\d+) repeated (\d+) overruns (\d+) effects (\d+) invalid (\d+) clipped (\d+)$')
STREAM_KEYS = ['stream_' + key for key in
               'uploads early queued protected reads repeated overruns effects invalid clipped'.split()]
MIX_KEYS = 'silent repeated starts stops restarts stop_while_starting'.split()
KEYS = 'sequence priority blocks elapsed_us gap_us mix_us late over_budget empty errors rc'.split()


def summarize(rows):
    totals = {key: sum(row[key] for row in rows)
              for key in ('blocks', 'elapsed_us', 'late', 'over_budget', 'empty', 'errors')}
    totals.update(windows=len(rows), worst_gap_us=max(row['gap_us'] for row in rows),
                  worst_mix_us=max(row['mix_us'] for row in rows),
                  nominal_us=round(totals['blocks'] * 320 * 1_000_000 / 48000))
    totals['difference_us'] = totals['elapsed_us'] - totals['nominal_us']
    if 'silent' in rows[0]:
        totals.update((k, sum(row[k] for row in rows)) for k in MIX_KEYS)
    if 'stream_uploads' in rows[0]:
        totals.update((k, sum(row[k] for row in rows)) for k in STREAM_KEYS)
    return totals


def music_events(log, windows):
    """Keep the emulated SPU clock separate from the 48 kHz port clock."""
    queued = []
    active = []
    pending = None
    holds = {}
    rings = {}
    rejected = 0
    for line in log.splitlines():
        if line.startswith('Music hold '):
            match = re.fullmatch(r'Music hold (\d+) stalled frames (\d+) modal periods (\d+)', line)
            if not match or not 1 <= int(match[1]) <= windows or int(match[1]) in holds:
                raise ValueError(f'Invalid music wait counters: {line}')
            holds[int(match[1])] = (int(match[2]), int(match[3]))
        elif line.startswith('Music ring '):
            match = re.fullmatch(r'Music ring (\d+) starts (\d+) prefilled pairs (\d+) stalls (\d+) '
                                 r'slot \d+ loaded [a-fA-F0-9]+ saved [a-fA-F0-9]+', line)
            if not match or not 1 <= int(match[1]) <= windows or int(match[1]) in rings:
                raise ValueError(f'Invalid music ring counters: {line}')
            rings[int(match[1])] = tuple(map(int, match.groups()[1:]))
        elif line == 'Music queue declined':
            rejected += 1
        elif line.startswith('Music queue '):
            match = re.fullmatch(r'Music queue current (\d+) next (\d+) tail (\d+) ms', line)
            if not match or match[1] == match[2]:
                raise ValueError(f'Invalid playlist transition: {line}')
            pending = dict(current=int(match[1]), next=int(match[2]), tail_ms=int(match[3]), active_ms=None)
            queued.append(pending)
        elif line.startswith('Music active '):
            match = re.fullmatch(r'Music active (\d+) buffered (\d+) ms', line)
            if not match:
                raise ValueError(f'Invalid music request: {line}')
            request, buffered = map(int, match.groups())
            active.append(dict(request=request, buffered_ms=buffered))
            if pending is not None and pending['next'] == request:
                pending['active_ms'] = buffered
            pending = None
        elif line.startswith(('Full race begin ', 'Full race returned to menu ')):
            pending = None  # request numbers are local to each stream
    if not (holds or rings or active or queued or rejected):
        return None
    frames = sum(f for f, _ in holds.values())
    return dict(wait_frames=frames, wait_ms=round(1000 * frames / 44100, 3),
                modal_periods=sum(p for _, p in holds.values()),
                stalls=sum(s for _, _, s in rings.values()) if rings else None,
                prefilled_pairs=sum(p for _, p, _ in rings.values()) if rings else None,
                active=active, transitions=queued, declined=rejected)


def check_music(result):
    music = result.get('music')
    if not music or not music['transitions']:
        raise ValueError('No automatic music transition observed')
    if any(not t['active_ms'] for t in music['transitions']):
        raise ValueError('A queued song did not become active in this capture')
    if music['declined'] or music['wait_frames'] or music['stalls']:
        raise ValueError('The mixer waited for music or a queue request failed')
    stats = result['all']
    if not stats.get('stream_reads') or any(stats.get(k) for k in
            ('stream_repeated', 'stream_overruns', 'repeated', 'errors')):
        raise ValueError('Missing music reads, repeated audio, stream overrun or output error')


def analyze(log, compare=False):
    rows = []
    events = []
    streams = []
    for line in log.splitlines():
        if line.startswith('SPU stream '):
            match = STREAM.fullmatch(line)
            if not match or int(match[1]) != len(streams) + 1:
                raise ValueError(f'Invalid SPU counters or sequence: {line}')
            streams.append(dict(zip(STREAM_KEYS, map(int, match.groups()[1:]))))
            continue
        if line.startswith('Audio mix '):
            match = MIX.fullmatch(line)
            if not match or int(match[1]) != len(events) + 1:
                raise ValueError(f'Invalid mix counters or sequence: {line}')
            events.append(dict(zip(MIX_KEYS, map(int, match.groups()[1:]))))
            continue
        if not line.startswith('Audio period '):
            continue
        match = PERIOD.fullmatch(line)
        if not match:
            raise ValueError(f'Malformed audio counters: {line}')
        row = dict(zip(KEYS, map(int, match.groups())))
        if row['rc'] < 0 or row['errors']:
            raise ValueError(f"Audio port error in window {row['sequence']}: {row}")
        if row['sequence'] != len(rows) + 1 or row['blocks'] != 750:
            raise ValueError(f"Incomplete window sequence at {row['sequence']}")
        if row['elapsed_us'] <= 0 or any(row[k] > row['blocks'] for k in ('late', 'over_budget', 'empty')):
            raise ValueError(f"Invalid counters at {row['sequence']}")
        rows.append(row)
    if not rows:
        raise ValueError('No complete output windows found')
    if streams:
        if len(streams) != len(rows):
            raise ValueError('Missing SPU or timing window')
        for row, stream in zip(rows, streams):
            if (stream['stream_early'] > stream['stream_uploads'] or
                    stream['stream_queued'] + stream['stream_overruns'] > stream['stream_uploads'] or
                    stream['stream_protected'] + stream['stream_repeated'] > stream['stream_reads'] or
                    stream['stream_invalid'] > stream['stream_effects']):
                raise ValueError(f"Invalid SPU counters in window {row['sequence']}")
            row.update(stream)
    if events:
        if len(events) != len(rows):
            raise ValueError('Missing mix or timing window')
        for row, event in zip(rows, events):
            if (event['silent'] + event['repeated'] > row['blocks'] or
                    event['restarts'] > event['starts'] or event['stop_while_starting'] > event['stops']):
                raise ValueError(f"Invalid mix counters in window {row['sequence']}")
            row.update(event)
    result = {'all': summarize(rows), 'windows': rows}
    music = music_events(log, len(rows))
    if music is not None:
        result['music'] = music
    if compare:
        base = rows[0]['priority']
        if len(rows) < 24 or base <= 1:
            raise ValueError('Comparison needs 120 seconds and valid thread priorities')
        for i, row in enumerate(rows):
            if row['priority'] != base - int(6 <= i < 12 or i >= 18):
                raise ValueError(f"Priority did not follow the comparison schedule at window {i+1}")
        result.update(normal=summarize(rows[:6] + rows[12:18]),
                      raised=summarize(rows[6:12] + rows[18:24]))
        if len(rows) > 24:
            result['after_comparison'] = summarize(rows[24:])
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('journal', type=Path)
    parser.add_argument('--compare', action='store_true')
    parser.add_argument('--check-music', action='store_true',
                        help='require a completed automatic transition and uninterrupted music reads')
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    report = analyze(args.journal.read_text(encoding='utf-8', errors='replace'), args.compare)
    if args.check_music:
        check_music(report)
    if args.output:
        args.output.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    for name, stats in report.items():
        if name != 'windows':
            print(name, json.dumps(stats))
