"""Check civilian movement through actual 2- and 4-player UDP sessions (ports 7614-7617)."""
import ctypes as ct
import shutil
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from check_lan_traffic import Peer, place, ONE, MENU, SETUP_HOOK, TICK, CLEANUP

AXES = (0xa0, 0xa4, 0xa8)
TRAFFIC_HALF = 12


def position(peer, car):
    return tuple(ct.c_int32(peer.get(car + axis)).value for axis in AXES)


def velocity(index):
    # Exactly representable at 64 Hz, with both signs on every axis.
    return tuple(v * ONE * (-1 if index % 2 else 1) for v in (24, -4, -16))


def move(host, frame):
    for i, car in enumerate(host.traffic):
        for k, v in enumerate(velocity(i)):
            host.put(car + AXES[k], (30*i + 10*k)*ONE + frame*(v//32))
            host.put(car + AXES[k] + 12, v)
        # Lighting changes do not start a new lifetime for this car.
        host.put(car + 0x570, 16 if (frame//5 + i) % 2 else 0)


def start(peers):
    host = peers[0]
    for i, peer in enumerate(peers):
        peer.offer(i)
        if i:
            for _ in range(450):
                for p in peers[:i+1]:
                    p.call(MENU)
                if peer.state() == host.state() == 3:
                    break
                time.sleep(.005)
            assert peer.state() == host.state() == 3
    with ThreadPoolExecutor(len(peers)) as pool:
        list(pool.map(lambda p: p.call(SETUP_HOOK), peers))
        for peer in peers:
            peer.load(len(peers))
        place(host, 0)
        move(host, 0)
        list(pool.map(lambda p: p.call(TICK), peers))


def advance(peer, tick, previous, lights):
    peer.call(TICK, tick)
    assert peer.state() == 6
    starts = []
    for i, car in enumerate(peer.traffic):
        assert peer.ram[car+0x91], (tick, peer.index, i, "hidden")
        start = position(peer, car)
        starts.append(start)
        for k, v in enumerate(velocity(i)):
            # Simulate the first of two 64 Hz Newton steps in game memory.
            actual = ct.c_int32(peer.get(car + AXES[k] + 12)).value
            peer.put(car + AXES[k], start[k] + actual//64)

        # A guest's road resolver can independently move Y by over a metre.
        peer.put(car+0xa4, peer.get(car+0xa4)+ONE)
    peer.call(TRAFFIC_HALF, 2*tick)
    midpoints = [position(peer, car) for car in peer.traffic]
    peer.present()
    ends = [position(peer, car) for car in peer.traffic]
    peer.call(TRAFFIC_HALF, 2*tick+1)
    assert ends == [position(peer, car) for car in peer.traffic]
    peer.present()
    for i, car in enumerate(peer.traffic):
        label = (tick, peer.index, i)
        assert position(peer, car) == ends[i], (label, "double advance")
        lights.setdefault((peer.index, i), set()).add(peer.get(car + 0x570) & 16)
        for k, v in enumerate(velocity(i)):
            step = v//32
            # Allow 8% of a step for clock drift in this burst pattern
            # plus one fixed-point unit per rounded endpoint.
            tolerance = abs(step)*8//100 + 2
            begin, end = starts[i][k], ends[i][k]
            # The first half-step must bisect the two displayed positions.
            middle = midpoints[i][k]
            assert abs(2*middle-begin-end) <= 2, (label, k, "midpoint", begin, middle, end)
            actual = ct.c_int32(peer.get(car + AXES[k] + 12)).value
            assert actual == v, (label, k, "host velocity", actual)
            assert abs(end - begin - step) <= tolerance, (label, k, "present", begin, end, step)
            if previous:
                last = previous[i][k]
                assert abs(begin - last) <= tolerance, (label, k, "next tick", last, begin)
                assert abs(end - last - step) <= tolerance, (label, k, "cadence", last, end)
            # Two buffered ticks and at most one extra scheduling tick.
            expected = (30*i + 10*k)*ONE + tick*step
            assert abs(begin - expected) <= 3*abs(step) + 2, (label, k, "lag", begin, expected)
    return ends


def run(peers):
    start(peers)
    host, guests = peers[0], peers[1:]
    last, lights = {}, {}
    tick = 0
    # Let the two-sample queue fill after the concurrent Ready handshake.
    for tick in range(1, 5):
        move(host, tick)
        for p in peers:
            p.call(TICK, tick)
            p.present()

    # Hold the host clock, then send every withheld frame before the
    # next guest poll. The guest continues ticking throughout each burst.
    for gap in [0]*10 + [1, 4, 2, 3, 4] + [0]*6:
        for current in range(tick+1, tick+gap+2):
            if current == tick+gap+1:
                for frame in range(tick+1, current+1):
                    move(host, frame)
                    host.call(TICK, frame)
            for p in guests:
                last[p] = advance(p, current, last.get(p), lights)
        tick += gap+1
    assert all(seen == {0, 16} for seen in lights.values()), lights

    # Outlast the extrapolation horizon, without a wall-clock timeout.
    # A bounded hold is acceptable. Replaying the last packet is not.
    gap_start = last.copy()
    for missed in range(1, 11):
        tick += 1
        for p in guests:
            p.call(TICK, tick)
            p.present()
            poses = [position(p, car) for car in p.traffic]
            for i, pose in enumerate(poses):
                for k, v in enumerate(velocity(i)):
                    delta = pose[k] - last[p][i][k]
                    assert (delta if v > 0 else -delta) >= -2, (tick, p.index, i, k, "rollback", delta)
                    if missed <= 8:
                        assert delta != 0, (tick, p.index, i, k, "abrupt stop")
                    assert abs(pose[k]-gap_start[p][i][k]) <= 8*abs(v//32), "unbounded drift"
            last[p] = poses

    # A hidden car must reappear immediately at its new section. Set
    # zero velocity so Tick and Present have the same exact target.
    for phase in (1, 2):
        tick += 1
        place(host, phase)
        for car in host.traffic:
            for axis in AXES:
                host.put(car + axis + 12, 0)
        host.call(TICK, tick)
        for p in guests:
            p.call(TICK, tick)
            p.present()
            for i in range(1, len(p.traffic), 2):
                car = p.traffic[i]
                assert p.ram[car+0x91] == phase-1, (p.index, i, "visibility")
                if phase == 2:
                    assert position(p, car) == position(host, host.traffic[i]), (p.index, i, "respawn")
                    assert p.get(car+8) & 65535 == host.get(host.traffic[i]+8)
    for p in peers:
        p.offline()
    print(f"PASS {len(peers)} drivers, 64 Hz traffic, lighting, packet bursts, long gap and respawn")


if __name__ == "__main__":
    source = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as tmp:
        drivers = []
        try:
            for i in range(4):
                copy = Path(tmp) / f"{i}{source.suffix}"
                shutil.copyfile(source, copy)
                drivers.append(Peer(copy))
            run(drivers[:2])
            run(drivers)
        finally:
            for p in drivers:
                p.call(CLEANUP)
                p.start(0)
                if sys.platform == "win32":
                    import _ctypes
                    _ctypes.FreeLibrary(p.lib._handle)
