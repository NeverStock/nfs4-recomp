"""Exercise GAME SETUP > UPDATES in a compiled desktop renderer without network access."""
import argparse
import ctypes as ct
from pathlib import Path
import struct

SCREEN, KEY, STACK = 0x180000, 0x182000, 0x183000
BASE = 0x80000000
OK, BACK, UP, DOWN, LEFT, RIGHT, START = 2, 0x10, 0x200, 0x400, 0x800, 0x1000, 0x2000
POLL, TOGGLE, CHECK, INSTALL, CANCEL, AUTO = range(6)
IDLE, CHECKING, CURRENT, AVAILABLE, DOWNLOADING, INSTALLED, FAILED, UNPUBLISHED, STORAGE = range(9)
STOCK, FOCUS, PAGE4, PAGE5 = 0x604, 0x10600, 0x30400, 0x30500
Provider = ct.CFUNCTYPE(ct.c_uint, ct.c_int, ct.POINTER(ct.c_char * 32))


class Feed:
    """Fake the asynchronous platform callback, including immediate completion."""

    def __init__(self, enabled):
        self.enabled = enabled
        self.state = IDLE
        self.progress = 0
        self.offer = b"0.2.1"
        self.instant = False
        self.calls = []
        self.transfers = []
        self.bad_buffer = []

    def __call__(self, action, version):
        # Never raise inside a ctypes callback. Check the observations in Python.
        self.calls.append(action)
        if version.contents.raw != bytes(32):
            self.bad_buffer.append(action)
        if action == TOGGLE:
            self.enabled = not self.enabled
        elif action == CHECK or (action == AUTO and self.enabled):
            self.transfers.append(action)
            self.state = AVAILABLE if self.instant else CHECKING
        elif action == INSTALL:
            self.transfers.append(action)
            self.state = DOWNLOADING
            self.progress = 0
        elif action == CANCEL:
            # Switch returns to the still-valid offer immediately on cancellation.
            self.state = AVAILABLE if self.state == DOWNLOADING else IDLE
        version.contents.value = self.offer if self.state in (AVAILABLE, DOWNLOADING) else b"0.2.0"
        return self.state | (self.enabled << 8) | (self.progress << 16)


def check(library):
    lib = ct.CDLL(str(library))
    menu = lib.nfs4_lan_menu
    menu.argtypes = (ct.c_void_p, ct.c_uint, ct.c_uint, ct.c_uint, ct.c_uint)
    menu.restype = ct.c_uint
    register = lib.nfs4_set_update_provider
    register.argtypes = (ct.c_void_p,)
    register.restype = None

    ram = bytearray([0xa5]) * 0x200000
    pointer = (ct.c_ubyte * len(ram)).from_buffer(ram)

    def put(offset, value):
        struct.pack_into("<I", ram, offset, value)

    def page(expected, action=POLL):
        before = ram.copy()
        count = len(feed.calls)
        actual = menu(pointer, BASE + SCREEN, 0, 0, 0)
        assert actual == expected, (hex(actual), hex(expected))
        assert ram == before, "Page query changed guest RAM"
        assert feed.calls[count:] == ([] if action is None else [action]), feed.calls[count:]

    def press(code, sound=4, action=None, selection=None):
        put(KEY, code)
        expected = ram.copy()
        if sound:
            struct.pack_into("<I", expected, KEY, 1)
        if selection is not None:
            struct.pack_into("<I", expected, SCREEN + 8, selection)
        count = len(feed.calls)
        actual = menu(pointer, BASE + SCREEN, BASE + KEY, 0, 0)
        assert actual == sound, (hex(code), actual, sound)
        assert ram == expected, f"Unexpected input write for {code:#x}"
        assert feed.calls[count:] == ([] if action is None else [action]), feed.calls[count:]

    def draw(i, label, active=False):
        # Labels have exactly 16 bytes before saved registers begin at +0x38.
        ram[STACK:STACK + 0x60] = b"\xa5" * 0x60
        expected = ram.copy()
        count = len(feed.calls)
        word = menu(pointer, BASE + SCREEN, 0, BASE + STACK, i)
        assert len(feed.calls) == count, "Drawing individual rows must not poll the provider"
        if isinstance(label, int):
            assert word == label
        else:
            assert word == 0x4c414e and len(label) <= 15
            expected[STACK + 0x28:STACK + 0x29 + len(label)] = label.encode("ascii") + b"\0"
        offset = struct.unpack_from("<I", ram, STACK + 0x1c)[0]
        assert offset < 165
        struct.pack_into("<6I", expected, STACK + 0x10, 128 if active else 0, 0, 0, offset,
                         10 | ((43 + 18*i) << 16), 115 | (11 << 16))
        assert ram == expected, (i, label, active, ram[STACK + 0x10:STACK + 0x40].hex())
        return offset

    def reset():
        put(SCREEN + 4, 182)
        page(0, None)
        put(SCREEN + 4, 181)
        put(SCREEN + 8, 0)

    def offer():
        page(PAGE5)
        draw(0, "UPDATE NOW")
        draw(1, "AUTO ON" if feed.enabled else "AUTO OFF")
        draw(2, "LATER", True)
        draw(3, "NEW " + feed.offer[:9].decode("ascii"))
        draw(4, "NEW UPDATE")

    put(SCREEN + 4, 181)
    put(SCREEN + 8, 0)
    put(SCREEN + 0x20, 0)
    items = [SCREEN + 0x100 + i * 0x30 for i in range(4)]
    for i, item in enumerate(items):
        put(SCREEN + 16 + 4*i, BASE + item)
        put(item, 0)
        put(item + 4, 92+i)
    original = ram[SCREEN:SCREEN + 0x200]

    register(None)
    feed = Feed(False)
    page(0x504, None)
    callback = Provider(feed)
    register(callback)
    try:
        for address in [SCREEN + 4, SCREEN + 0x20, SCREEN + 16] + [item + 4 for item in items]:
            saved = ram[address:address+4]
            put(address, 0 if address == SCREEN + 16 else 1)
            page(0, None)
            press(UP, 0)
            ram[address:address+4] = saved
        page(STOCK, AUTO)
        page(STOCK)
        assert feed.transfers == [], "Disabled automatic check started a transfer"
        press(DOWN, 0)
        put(SCREEN + 8, 3)
        press(DOWN)
        page(FOCUS)
        for i in range(4):
            draw(i, 92+i)
        draw(4, "LAN GAME", True)
        draw(5, "UPDATES")
        press(DOWN)
        page(FOCUS)
        assert draw(5, "UPDATES", True) == 12
        page(FOCUS)
        assert draw(5, "UPDATES", True) == 10
        press(DOWN, selection=0)
        page(STOCK)
        press(UP, 3)
        press(START)
        page(PAGE4)
        draw(0, "CHECK NOW", True)
        draw(1, "AUTO OFF")
        draw(2, "BACK")
        draw(3, "VER 0.2.0")
        press(OK, action=CHECK)
        page(PAGE5)
        draw(0, "CANCEL", True)
        draw(4, "CHECKING")
        press(DOWN)
        press(LEFT, 1)
        press(BACK, action=CANCEL)
        page(PAGE4)
        draw(1, "AUTO OFF", True)
        press(RIGHT, action=TOGGLE)
        draw(1, "AUTO ON", True)
        press(OK, action=TOGGLE)
        draw(1, "AUTO OFF", True)
        press(UP, 3)
        press(START, action=CHECK)
        assert feed.transfers == [CHECK, CHECK]
        for state, text in ((CURRENT, "UP TO DATE"), (UNPUBLISHED, "NO RELEASE"),
                            (FAILED, "FAILED"), (STORAGE, "DISK ERROR")):
            feed.state = state
            page(PAGE5)
            draw(0, "CHECK NOW", True)
            draw(4, text)
        press(OK, action=CHECK)
        feed.state = AVAILABLE
        offer()
        press(OK)  # A held confirm after checking can only choose LATER.
        page(FOCUS)
        draw(5, "NEW UPDATE", True)
        press(BACK, selection=0)
        page(STOCK)
        reset()
        page(STOCK)
        assert feed.calls.count(AUTO) == 1 and INSTALL not in feed.calls
        assert not feed.bad_buffer, "Version callback received stale output bytes"
        print("PASS stock navigation, disabled checks, manual checks, settings, failure labels and Later")

        reset()
        feed = Feed(True)
        callback = Provider(feed)
        register(callback)
        page(STOCK, AUTO)
        assert feed.transfers == [AUTO]
        feed.state = AVAILABLE
        offer()
        press(BACK)
        page(FOCUS)
        press(OK)
        offer()
        press(DOWN)
        draw(0, "UPDATE NOW", True)
        press(OK, action=INSTALL)
        assert feed.transfers == [AUTO, INSTALL]
        for percent in (0, 7, 99, 100, 255):
            feed.progress = percent
            page(PAGE5)
            draw(0, "CANCEL", True)
            draw(3, "NEW 0.2.1")
            draw(4, f"{min(percent, 100)}% DONE")
        press(OK, action=CANCEL)
        offer()  # Cancellation must not leave UPDATE NOW selected.
        press(START)
        assert feed.transfers == [AUTO, INSTALL]
        press(OK)
        press(DOWN)
        press(START, action=INSTALL)
        feed.state = INSTALLED
        page(PAGE5)
        draw(0, "BACK", True)
        draw(4, "RESTART")
        press(OK)
        page(FOCUS)
        assert feed.calls.count(AUTO) == 1 and not feed.bad_buffer
        print("PASS automatic offer, explicit installation, progress, cancellation and restart")

        reset()
        feed = Feed(False)
        feed.instant = True
        feed.offer = b"12345.12345.12345"
        callback = Provider(feed)
        register(callback)
        page(STOCK, AUTO)
        press(UP, 3)
        press(OK)
        press(OK, action=CHECK)
        offer()
        press(OK)
        assert feed.transfers == [CHECK]

        reset()
        feed = Feed(True)
        callback = Provider(feed)
        register(callback)
        page(STOCK, AUTO)
        press(UP, 3)
        press(UP, 3)
        press(OK)
        feed.state = AVAILABLE
        page(0x10200)
        draw(0, "HOST LAN", True)
        draw(1, "JOIN LAN", False)
        press(BACK)
        page(FOCUS)
        draw(4, "LAN GAME", True)
        press(UP, 3, selection=3)
        offer()
        assert feed.transfers == [AUTO] and not feed.bad_buffer
        print("PASS synchronous offers, LAN focus preservation, ticker and stack/RAM guards")
    finally:
        register(None)
    reset()
    page(0x504, None)
    assert ram[SCREEN:SCREEN+0x200] == original


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path, help="Path to the built desktop renderer")
    if not __debug__:
        parser.error("Run without -O to enable assertions")
    check(parser.parse_args().library.resolve())
