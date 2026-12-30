"""Exercise the native memory card menu with disposable host saves."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile


def run(host, disc, work, case, expected):
    env = {k: v for k, v in os.environ.items() if not k.startswith("NFS4_TRACE_")}
    env.update(NFS4_TRACE_START="1", NFS4_TRACE_TRACK="3", NFS4_TRACE_SAVE_TEST="1",
               NFS4_TRACE_MENU_FRAME="1", NFS4_TRACE_FRAME="scene", NFS4_TRACE_SCENE="1050",
               NFS4_TRACE_STOP_AFTER_CAPTURE="1", NFS4_BOOT_TRACE_SECONDS="120")
    process = subprocess.run([host, disc], cwd=work, env=env, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, timeout=150, text=True, errors="replace")
    log = process.stdout
    counters = re.findall(r"packets=(\d+) OT=(\d+) .*arenaWrites=(\d+) orderWrites=(\d+)", log)
    if (process.returncode or "Host capture complete" not in log or
            log.count("Save menu opened mode 0") != 1 or
            log.count("Card 0 overwrite prompt") != int(case != "create") or
            log.count("Save test result ") != 1 or expected not in log or
            not counters or any(int(n) for row in counters for n in row)):
        raise RuntimeError(f"{case} failed\n{log[-1800:]}")
    print(f"{case} passed", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", type=Path)
    parser.add_argument("disc", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="nfs4-cards-") as temp:
        work = Path(temp)
        folder = work / "build/vita/host"
        folder.mkdir(parents=True)
        card = folder / "test-carda.sav"
        params = (args.host.resolve(), args.disc.resolve(), work)
        for case in ("create", "overwrite"):
            run(*params, case, "Save test result 1 payload 5376 readback 1")
            data = card.read_bytes()
            if len(data) != 131072 or data[:2] != b"MC" or data[8192:8194] != b"SC":
                raise RuntimeError(f"Invalid card image after {case}")
        # A directory at the staging path reliably refuses writes even as admin.
        (folder / "test-carda.sav.tmp").mkdir()
        run(*params, "write failure", "Save test result 0 payload 0 readback 0")
        if card.read_bytes() != data or any(folder.glob("card?.sav*")):
            raise RuntimeError("Rollback or card isolation failed")


if __name__ == "__main__":
    main()
