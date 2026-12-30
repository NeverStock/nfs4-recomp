"""Run from a Linux build after moving the game to its final location."""
from pathlib import Path
import argparse
import os


def desktop_entry(folder):
    path = str(folder)
    if any(c in path for c in '\r\n\t'):
        raise ValueError('Choose a game directory without tabs or line breaks')
    # Desktop Entry strings are unescaped once before Exec argument quoting.
    literal = path.replace('\\', '\\\\')
    executable = literal.replace('\\', '\\\\').replace('%', '%%')
    for ch in '"$`':
        executable = executable.replace(ch, '\\\\' + ch)
    return f"""[Desktop Entry]
Type=Application
Name=Need for Speed 4: High Stakes
Exec="{executable}/nfs4"
Path={literal}
Icon={literal}/Artwork/icon.png
Terminal=false
Categories=Game;SportsGame;
"""


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--local', action='store_true', help='Create the shortcut beside the game')
    args = parser.parse_args()
    root = Path(__file__).resolve().parent
    if not (root/'nfs4').is_file() or not (root/'Artwork/icon.png').is_file():
        parser.error('Run the copy beside nfs4 and the Artwork folder')
    data = Path(os.environ.get('XDG_DATA_HOME') or Path.home()/'.local/share')
    directory = root if args.local else data/'applications'
    directory.mkdir(parents=True, exist_ok=True)
    target = directory/'nfs4-high-stakes.desktop'
    target.write_bytes(desktop_entry(root).encode('utf-8'))
    target.chmod(0o755)
    print(target)
