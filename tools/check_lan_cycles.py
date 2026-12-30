"""Validate four-player native menu, finish and restart logs without running the game."""
import argparse
import re
from dataclasses import dataclass
from pathlib import Path


@dataclass
class Race:
    setup: tuple
    seat: int
    grid: int
    car: int
    rival: int
    position: tuple
    received: int
    completed: bool
    local: int
    raw: list


def require(condition, message):
    if not condition:
        raise ValueError(message)


def parse_race(text, name, last):
    text = text.lstrip("\n")
    pos = 0

    def take(pattern):
        nonlocal pos
        match = re.compile("^" + pattern + "$", re.M).search(text, pos)
        require(match, f"{name} missing or out of order: {pattern}")
        pos = match.end()
        return tuple(map(int, match.groups()))

    take("menu start 4 drivers")
    take("status 4")
    take("status 5")
    track, flags, grid, car, rival = take(r"setup track (\d+) flags (\d+) grid (\d+) car (\d+) vs (\d+)")
    driver, mode, laps, cars = take(r"driver ([1-4]) of 4 mode ([0126]) laps ([1-4]) cars ([4-9])")
    take("status 6")
    position = take(r"tick 0 rx \d+ seq \d+ own (-?\d+) (-?\d+) .*")
    take(r"tick [1-9]\d* rx [1-9]\d* seq [1-9]\d* .*")
    received = max(map(int, re.findall(r"^tick \d+ rx (\d+) ", text, re.M)))
    timers = list(map(int, re.findall(r"^COP t\d+ .* stage\d+/10 .* timer(-?\d+) ", text, re.M)))
    mission = bool(timers or re.search(r"^RUN .* race=1 .* mission=[1-9]", text, re.M))
    setup = (track, flags, mode, laps, cars, mission)
    # A recording may end while driving the final race.
    completed = not last or bool(re.search(r"^(?:results |RESULTS|RAW |CLEANUP)", text, re.M))
    raw, local = [], 0
    if completed:
        if mission:
            # COP is sampled every 450 ticks. Some peers finish before
            # logging the first non-positive value.
            require(mode == 1 and timers and timers[0] > timers[-1] and timers[-1] <= 450,
                    f"{name} missing mission countdown to timeout")
            require("local result " not in text, f"{name} unexpected race finish in mission")
        else:
            local, = take(r"local result ([1-9]\d*) first \d+")
            sectors = re.findall(r"^RUN .* race=1 state=0 .* lap=(\d+) slice=(\d+)/(\d+)", text[:pos], re.M)
            middle = {int(lap) for lap, s, n in sectors if 0 < int(n) and int(n) <= 4*int(s) < 3*int(n)}
            require(set(range(laps)) <= middle, f"{name} missing mid-lap samples, saw {sorted(middle)}")
        take("results 4 drivers")
        take(r"RESULTS field=\d+")
        for _ in range(text.count("\nRAW ")):
            raw.append(take(r"RAW seat=(\d+) rank=(\d+) result=(\d+) total=(\d+)"))
        take(r"CLEANUP stats \d+ end 1 reason 0 replay 2 state \d+")
        take("status 3")
    return Race(setup, driver - 1, grid, car, rival, position, received, completed, local, sorted(raw))


def read_player(path, host):
    name = path.parent.name
    text = path.read_text(encoding="utf-8", errors="replace")
    error = re.search(r"^.*(?:\b(?:stopped|lost|error|failed|failure|fatal|assertion|unsupported|"
                      r"timeout|rejected|invalid|exception)\b|driver \d+ left|"
                      r"\[LAN\] status (?![1-6]$)\d+).*$", text, re.I | re.M)
    if error:
        raise ValueError(f"{name} {error.group()}")
    text = re.sub(r"^\[LAN\] ", "", text, flags=re.M)
    menu, *parts = re.split(r"^menu ready$", text, flags=re.M)
    opening = "host\nstatus 1" if host else "guest\nstatus 2"
    choice = "(?:race type|high stakes)" if host else "select car"
    require(re.search(r"^menu opened$.*^opening " + opening + r"$.*^status 3$.*^menu " + choice + "$",
                      menu, re.M | re.S), f"{name} incomplete initial menu sequence")
    paired = re.findall(r"^paired (\w+) with (\w+)$", menu, re.M)
    require(len(paired) == (3 if host else 1), f"{name} unexpected pairing count")
    require(len(parts) >= 2, f"{name} no second start")
    require(text.count("\nsetup track ") == len(parts), f"{name} unexpected setup count")
    races = [parse_race(part, f"{name} race {i}", i == len(parts))
             for i, part in enumerate(parts, 1)]
    require(len({r.seat for r in races}) == 1, f"{name} changed seats")
    return paired, races


def check_raw(players, label):
    if players[0].setup[-1]:
        return "mission timer"
    if not any(p.raw for p in players):
        return "RAW unavailable"
    raw = players[0].raw
    require(all(p.raw == raw for p in players), f"{label} inconsistent RAW rows: {[p.raw for p in players]}")
    require([row[0] for row in raw] == list(range(4)), f"{label} incomplete RAW seats")
    ranks = [row[1] for row in raw]
    require(len(set(ranks)) == 4 and 1 <= min(ranks) <= max(ranks) <= players[0].setup[4],
            f"{label} invalid RAW ranks {ranks}")
    for p in players:
        require(raw[p.seat][2:] == (2, p.local), f"{label} RAW mismatch for seat {p.seat}")
    order = sorted(range(4), key=lambda s: (raw[s][3], s))
    require(order == sorted(range(4), key=ranks.__getitem__), f"{label} RAW order disagrees with times")
    return "RAW matched"


def check_group(root, tag):
    pairs, races = zip(*(read_player(root / f"{tag}{i}" / "out.log", i == 0) for i in range(4)))
    guests = {(host, guest) for peer in pairs[1:] for guest, host in peer}
    require(len(guests) == 3 and guests == set(pairs[0]) and len({h for h, _ in guests}) == 1,
            f"{tag} mixed rooms or missing peers")
    require(len({len(r) for r in races}) == 1, f"{tag} different race counts")
    for index, players in enumerate(zip(*races), 1):
        label = f"{tag} race {index}"
        host = players[0]
        require(host.seat == 0 and {p.seat for p in players} == set(range(4)), f"{label} invalid seats")
        require(len({p.position for p in players}) == 4, f"{label} overlapping starts")
        require(len({p.grid for p in players}) == 4, f"{label} duplicate grid positions")
        require(len({p.setup for p in players}) == 1, f"{label} different setups {[p.setup for p in players]}")
        require(all(p.rival == host.car for p in players[1:]) and
                host.rival == next(p.car for p in players if p.seat == 1), f"{label} car mismatch")
        require(len({p.completed for p in players}) == 1, f"{label} incomplete results")
        state = check_raw(players, label) if host.completed else "running"
        print(f"{label} track {host.setup[0]} mode {host.setup[2]} laps {host.setup[3]} "
              f"min rx {min(p.received for p in players)} {state}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cycle_dir", type=Path)
    parser.add_argument("tags", nargs="+")
    args = parser.parse_args()
    failed = False
    for tag in args.tags:
        try:
            check_group(args.cycle_dir, tag)
        except (OSError, ValueError) as exc:
            print(f"FAIL {exc}")
            failed = True
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
