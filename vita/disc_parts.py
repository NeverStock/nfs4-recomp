"""Split an original US BIN into lossless sector-aligned files for the Vita bridge."""
import argparse
from pathlib import Path

def split(image, out, limit=None):
    out.mkdir(parents=True,exist_ok=True)
    if image.stat().st_size%2352:
        raise ValueError('Expected a 2352-byte raw-sector BIN')
    with image.open('rb') as src:
        index=0
        while limit is None or index<limit:
            data=src.read(1024*2352)
            if not data:break
            path=out/f'disc.bin.{index:03d}'
            if path.exists():
                if path.read_bytes()!=data:raise ValueError(f'Different existing file at {path}')
            else:
                with path.open('xb') as dst: dst.write(data)
            index+=1
    return index

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('image',type=Path)
    p.add_argument('output',type=Path)
    p.add_argument('--limit',type=int,help='prepare only the first N parts for a boot probe')
    args=p.parse_args()
    print(split(args.image,args.output,args.limit),'disc parts verified')
