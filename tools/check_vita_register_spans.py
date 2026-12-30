"""Check every emitted register span against its individual memory operations."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SPAN = re.compile(
    r'        if\(!projected_cpu::register_span<(true|false),([\d,]+)>'
    r'\(c,mem,c\.(\w+)\+(0x[\da-f]+u)\)\)\{\n(.*?)^        \}\n', re.M | re.S)

PRELUDE = r'''
#include "register_span.hpp"
#include "projected_cpu.hpp"
#undef PgxpCpu_Lw
#undef PgxpCpu_Sw
#include <cassert>
#include <cstdlib>
#include <cstdio>

namespace nfs4vita {
namespace direct {
u32 watch_first=~0u,watch_limit=0;
void check_write(u32,unsigned){std::abort();}
}
void PgxpCpu_Lw(int,u32,u32){std::abort();}
void PgxpCpu_Sw(int,u32,u32){std::abort();}
template<class T> T Memory::read(u32){std::abort();}
template<class T> void Memory::write(u32,T){std::abort();}
struct Devices final: Memory::Bus {
    u32 read(u32,unsigned) override{std::abort();}
    void write(u32,unsigned,u32) override{std::abort();}
} devices;
Memory memory(devices);
u32 seed=42;
u32 next(){seed=seed*1664525u+1013904223u;return seed;}
using Original=void(*)(Cpu&,Memory&);
using Fast=bool(*)(Cpu&,Memory&,u32);
unsigned checks=0;
void compare(Original original, Fast fast, u32 Cpu::*base, u32 offset,
             bool store, unsigned n, u32 mask){
    auto& tags=projection_tags::regs.general;
    for(u32 address:{0x80100100u,0xa0122000u,0x1f800028u,0x00680000u}){
        auto* words=memory.mapped_span(address-4,4*(n+2),true);
        auto* marks=&projection_tags::word(address-4);
        assert(words);
        for(unsigned rep=0;rep<24;++rep){
            u32 initial[12],expected[12];
            u8 initial_tags[12],expected_tags[12];
            Cpu c{};
            for(auto& v:initial)v=next();
            for(auto& v:initial_tags)v=store?(next()&1):0;
            initial_tags[0]=initial_tags[n+1]=1;
            for(unsigned i=1;i<32;++i)c.*projected_cpu::span_detail::field[i]=next();
            c.*base=address-offset;
            const Cpu start=c;
            const u32 flags=next() & ~(store?mask:0u);
            auto reset=[&](){
                tags=flags;c=start;
                std::memcpy(words,initial,4*(n+2));
                std::memcpy(marks,initial_tags,n+2);
            };
            reset();
            original(c,memory);
            const Cpu result=c;
            const u32 result_tags=tags;
            std::memcpy(expected,words,4*(n+2));
            std::memcpy(expected_tags,marks,n+2);
            reset();
            assert(fast(c,memory,address));
            assert(!std::memcmp(&result,&c,sizeof(c)) && tags==result_tags);
            assert(!std::memcmp(words,expected,4*(n+2)));
            assert(!std::memcmp(marks,expected_tags,n+2));
            reset();
            if(store)tags|=mask;else marks[1+rep%n]=1;
            auto old=tags;
            assert(!fast(c,memory,address));
            assert(tags==old && !std::memcmp(&start,&c,sizeof(c)));
            assert(!std::memcmp(words,initial,4*(n+2)));
            reset();
            for(u32 bad:{address+1,0x801ffffcu,0x1f800ffcu,0x1f801080u}){
                assert(!fast(c,memory,bad));
                assert(tags==flags && !std::memcmp(&start,&c,sizeof(c)));
            }
            ++checks;
        }
    }
}
void run(){
'''
END = r'''
    std::printf("%u comparisons passed\n",checks);
}
}
int main(){nfs4vita::run();}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('--compiler', default='clang++')
    args = parser.parse_args()
    generated = args.build.resolve()/'generated'
    tests = []
    for source in sorted(generated.glob('nfs4_*.cpp')):
        text = source.read_text()
        spans = SPAN.findall(text)
        if len(spans) != text.count('projected_cpu::register_span<'):
            raise ValueError(f'Unrecognised transfer in {source}')
        for store, registers, base, offset, original in spans:
            indices = list(map(int, registers.split(',')))
            mask = sum(1 << i for i in set(indices))
            tests.append('compare([](Cpu& c,Memory& mem){\n'+original+
                         f'}}, projected_cpu::register_span<{store},{registers}>, '
                         f'&Cpu::{base},{offset},{store},{len(indices)},0x{mask:x}u);\n')
    if not tests:
        raise ValueError('No generated spans to test')
    print(len(tests), 'generated spans', flush=True)
    with tempfile.TemporaryDirectory(prefix='nfs4-spans-') as folder:
        src = Path(folder)/'check.cpp'
        src.write_text(PRELUDE+''.join(tests)+END)
        exe = src.with_suffix('.exe')
        subprocess.run([args.compiler,'-std=gnu++17','-O2','-fwrapv','-fno-strict-aliasing',
                        '-DNFS4_DIRECT_DRAWS','-DNFS4_PROJECTED_PRECISION',
                        '-I'+str(ROOT/'vita'),'-I'+str(generated),src,'-o',exe],check=True)
        subprocess.run([exe],check=True)


if __name__ == '__main__':
    main()
