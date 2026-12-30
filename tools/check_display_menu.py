"""Test Game Options > Display on a built nfs4-renderer library without launching the game."""
import argparse
import ctypes as ct
from pathlib import Path
import struct
import sys


SCREEN, KEY, STACK = 0x180000, 0x182000, 0x183000
BASE = 0x80000000
DISPLAY = 0x100
IDS = (480, 482, 483, 484, 485, 486, 487, 488)
OK, BACK, UP, DOWN, LEFT, RIGHT, START = 2, 0x10, 0x200, 0x400, 0x800, 0x1000, 0x2000
Provider = ct.CFUNCTYPE(ct.c_uint, ct.c_int, ct.c_int, ct.POINTER(ct.c_char * 32), ct.c_uint)


def check(library):
    lib = ct.CDLL(str(library))
    menu = lib.nfs4_lan_menu
    menu.argtypes = (ct.c_void_p, ct.c_uint, ct.c_uint, ct.c_uint, ct.c_uint)
    menu.restype = ct.c_uint
    register = lib.nfs4_set_graphics_provider
    register.argtypes = (ct.c_void_p,)
    register.restype = None

    # Alias the 2 MiB RAM as the stock game does. Guard unused memory,
    # including saved registers on both sides of the temporary draw frame.
    ram = bytearray([0xA5]) * 0x200000
    pointer = (ct.c_ubyte * len(ram)).from_buffer(ram)

    def put(address, value):
        struct.pack_into("<I", ram, address, value)

    items = [SCREEN + 0x100 + 0x50*i for i in range(8)]
    put(SCREEN + 4, 0x1DE)
    put(SCREEN + 8, 6)  # Original HUD selection must survive virtual navigation.
    put(SCREEN + 0x30, 0)
    for i, item in enumerate(items):
        put(SCREEN + 16 + 4*i, BASE + item)
        put(item + 4, IDS[i])
        put(item + 0x20, 0xFF000000 + 5*i)
    original = ram[SCREEN:SCREEN + 0x400]

    def page(expected, row=DISPLAY):
        before = ram.copy()
        assert menu(pointer, BASE + SCREEN, 0, 0, row) == expected
        assert ram == before, "page query wrote to guest RAM"

    def press(code, sound=0):
        put(KEY, code)
        expected = ram.copy()
        if sound:
            struct.pack_into("<I", expected, KEY, 1)
        assert menu(pointer, BASE + SCREEN, BASE + KEY, 0, DISPLAY) == sound, hex(code)
        assert ram == expected, f"unexpected input write on {code:#x}"

    def draw(i, label=None, value=None, active=False):
        ram[STACK:STACK + 0x70] = b"\xA5" * 0x70
        expected = ram.copy()
        result = menu(pointer, BASE + SCREEN, 0, BASE + STACK, DISPLAY + i)
        if label is None:
            assert result == 0
        else:
            assert result == IDS[i], (i, result)
            animation = struct.unpack_from("<I", ram, STACK + 0x48)[0]
            assert animation <= 60 if active else animation == 0
            for offset, word in ((0x24, BASE + STACK + 0x50), (0x28, 128 if active else 0),
                                 (0x40, 5*i), (0x48, animation)):
                struct.pack_into("<I", expected, STACK + offset, word)
            for offset, text in ((0x50, label), (0x60, value)):
                start = STACK + offset
                expected[start:start+len(text)+1] = text + b"\0"
        assert ram == expected, f"incorrect row or unexpected stack/RAM write on row {i}"

    capacity = 12
    metal = sys.platform == "darwin"
    scaler = b"METALFX" if metal else b"UPSCALER"
    spatial = b"SPATIAL" if metal else b"FSR 1"
    calls = []
    rows = [b"MODE|WINDOWED", b"VSYNC|ON"]

    @Provider
    def options(index, delta, output, capacity):
        calls.append((index, delta, capacity))
        if index == 0:
            rows[0] = b"MODE|FULLSCREEN" if delta > 0 else b"MODE|WINDOWED"
        elif index == 1:
            rows[1] = b"VSYNC|OFF" if rows[1] == b"VSYNC|ON" else b"VSYNC|ON"
        elif index >= 0 and rows[index].startswith(scaler + b"|"):
            rows[index] = scaler + b"|" + (b"TEMPORAL" if delta > 0 else spatial)
        for i, row in enumerate(rows[:capacity]):
            output[i].value = row
        return len(rows)

    def stock():
        page(0)
        press(RIGHT)
        draw(0)

    register(None)
    stock()
    register(options)
    try:
        # Reject other tOptionsMenu instances, even at a recycled address.
        for offset in [SCREEN + 4, SCREEN + 0x30, SCREEN + 16] + [p + 4 for p in items]:
            saved = ram[offset:offset+4]
            put(offset, 0 if offset == SCREEN + 16 else 1)
            stock()
            ram[offset:offset+4] = saved
        assert not calls
        page(3)
        draw(0, b"MODE", b"WINDOWED", True)
        draw(1, b"VSYNC", b"ON")
        draw(2, b"RACE HUD", b"OPTIONS")
        draw(3)
        draw(8)
        press(0)
        press(1)
        press(BACK)  # Game Options owns the actual return.
        assert calls == [(-1, 0, capacity)]
        press(RIGHT, 6)
        draw(0, b"MODE", b"FULLSCREEN", True)
        press(LEFT, 5)
        draw(0, b"MODE", b"WINDOWED", True)
        press(DOWN, 4)
        press(OK, 4)
        draw(1, b"VSYNC", b"OFF", True)
        press(UP, 3)
        press(UP, 3)
        draw(2, b"RACE HUD", b"OPTIONS", True)
        assert calls[1:] == [(0, 1, capacity), (0, -1, capacity), (1, 1, capacity)]

        press(START, 4)
        page(0)
        draw(0)
        for key in (OK, UP, DOWN, LEFT, RIGHT, START):
            press(key)  # Race HUD dispatches directly to the original game.
        assert len(calls) == 4
        press(BACK, 4)
        page(3)
        draw(2, b"RACE HUD", b"OPTIONS", True)
        assert calls[4:] == [(-1, 0, capacity)]
        press(DOWN, 4)
        draw(0, b"MODE", b"WINDOWED", True)
        press(BACK)

        # Re-enter from Game Options. Fill the complete 8-slot layout and
        # both 16-byte string buffers, including their trailing zero.
        page(0, row=0)
        rows[:] = [b"123456789ABCDEF|ABCDEFGHIJKLMNO"] * 7
        page(8)
        for i in range(7):
            draw(i, b"123456789ABCDEF", b"ABCDEFGHIJKLMNO", i == 0)
        draw(7, b"RACE HUD", b"OPTIONS")
        put(items[4] + 0x20, 128)
        draw(4)  # A fully faded item must not use any scratch space.
        put(items[4] + 0x20, 0xFF000014)
        page(0, row=0)
        rows.append(scaler + b"|" + spatial)
        rows.extend([b"ANTI-ALIASING|OFF", b"DRAW DISTANCE|100%", b"FOG DISTANCE|75%", b"RIVAL MODELS|MAX"])
        page(8)
        press(UP, 3)
        draw(7, b"RACE GRAPHICS", b"OPTIONS", True)
        press(OK, 4)
        hud = 5
        page(hud + 1)
        draw(0, scaler, spatial, True)
        press(RIGHT, 6)
        assert calls[-1] == (7, 1, capacity)
        draw(0, scaler, b"TEMPORAL", True)
        press(LEFT, 5)
        draw(0, scaler, spatial, True)
        press(DOWN, 4)
        draw(1, b"ANTI-ALIASING", b"OFF", True)
        press(LEFT, 5)
        assert calls[-1] == (capacity - 4, -1, capacity)
        press(UP, 3)
        press(UP, 3)
        draw(hud, b"RACE HUD", b"OPTIONS", True)
        press(OK, 4)
        page(0)
        press(BACK, 4)
        page(hud + 1)
        press(UP, 3)
        draw(hud - 1, b"RIVAL MODELS", b"MAX", True)
        press(RIGHT, 6)
        assert calls[-1] == (capacity - 1, 1, capacity)
        press(BACK, 4)
        page(8)
        draw(7, b"RACE GRAPHICS", b"OPTIONS", True)
        # Four shared race settings also fit behind seven display rows when
        # the provider has no upscaler. No display control may move to page 2.
        del rows[7]
        page(8, row=0x108)
        draw(6, b"123456789ABCDEF", b"ABCDEFGHIJKLMNO")
        press(OK, 4)
        page(5)
        draw(0, b"ANTI-ALIASING", b"OFF", True)
        draw(4, b"RACE HUD", b"OPTIONS")
        # A change to windowed mode can shrink the first page on the fly.
        del rows[:2]
        rows.insert(5, scaler + b"|" + spatial)
        page(6, row=0x108)
        draw(0, scaler, spatial, True)
        press(RIGHT, 6)
        assert calls[-1] == (5, 1, capacity)
        press(BACK, 4)
        page(6)
        draw(5, b"RACE GRAPHICS", b"OPTIONS", True)
        page(0, row=0)
        rows[:] = [b"INVALID"]
        page(2)
        draw(0, b"DISPLAY", b"UNAVAILABLE", True)
        draw(1, b"RACE HUD", b"OPTIONS")
    finally:
        register(None)
    stock()
    assert ram[SCREEN:SCREEN + 0x400] == original
    print("PASS Display controls, live updates, HUD handoff, screen checks and guest RAM guards.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path, help="path to nfs4-renderer.dll or equivalent desktop library")
    if not __debug__:
        parser.error("run without -O to enable assertions")
    check(parser.parse_args().library.resolve())
