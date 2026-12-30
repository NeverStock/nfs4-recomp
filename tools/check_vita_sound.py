"""Compare generated SPU output and memory against the unoptimized translation."""
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'vita'))
import sound


def main(compiler):
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        for name, optimized in [('Reference',False), ('Candidate',True)]:
            code = sound.generate(directory, optimize=optimized).read_text()
            start = code.index('struct Sound {')
            end = code.index('static Sound synth{};')
            body = code[start:end].replace('struct Sound {','struct '+name+' {')
            (directory/(name+'.inc')).write_text(body)
        exe = directory/'compare.exe'
        subprocess.run([compiler,'-std=c++17','-O2','-fwrapv','-fno-strict-aliasing',
                        '-I'+str(ROOT/'vita'),'-I'+tmp,ROOT/'tools/check_vita_sound.cpp',
                        ROOT/'vita/memory.cpp','-o',exe],check=True)
        subprocess.run([exe],check=True)


if __name__ == '__main__':
    main(sys.argv[1] if len(sys.argv)>1 else 'clang++')
