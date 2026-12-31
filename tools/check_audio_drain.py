"""Exercise the translated iSNDleaveaudio around a reentrant timer interrupt.

python tools/check_audio_drain.py [path/to/nfs4_051.cpp] [--compiler clang++]
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SWITCH = ROOT / "build/switch/work/gen/nfs4_051.cpp"
WORK = ROOT / "build/audio-drain-check"


def extract(path):
    source = path.read_text(encoding="utf-8")
    matches = re.findall(r"^void nfs4_iSNDleaveaudio\([^\n]+\) \{.*?^\}", source, re.M | re.S)
    if len(matches) != 1:
        raise ValueError(f"Expected one generated iSNDleaveaudio in {path}")
    body = matches[0]
    # The initial pre-loop check must stay in the negative control.
    head = re.search(r"L800EAF14:\s*;\s*simulation_poll\(c, m\);\s*"
                     r"c\.V0 = [^;\n]*\(c\.S0 \+ 0xB2u\)[^;\n]*;\s*", body)
    if not head:
        raise ValueError("Expected a poll followed by a fresh read of the pending count")
    guard = re.compile(r"if\s*\(c\.V0 == 0u\)\s*goto L800EAF3C;").match(body, head.end())
    if not guard:
        raise ValueError("Missing zero check after interruptible audio count reload")
    old = body[:guard.start()] + body[guard.end():]
    return body + "\n" + old.replace("nfs4_iSNDleaveaudio(", "unchecked_leave(")


HARNESS = r"""
#include "runtime.hpp"
#include <cstdio>
#include <cstdlib>

namespace nfs4vita {
constexpr u32 audio=0x80148b9c, depth=audio+0x3f, pending=audio+0xb2;
struct NoDevices final:Memory::Bus {
    u32 read(u32,unsigned) override{std::abort();}
    void write(u32,unsigned,u32) override{std::abort();}
} bus;
Memory memory(bus);
void select_overlay(Overlay){std::abort();}

struct Trial {
    const char* name;
    GameFunction leave;
    unsigned trigger,consume;
    bool nested;
    unsigned polls=0,calls=0,unlocks=0,wraps=0;
} run;

void check(bool ok,const char* detail){
    if(!ok){
        std::fprintf(stderr,"%s: %s (polls=%u callbacks=%u wraps=%u)\n",
                     run.name,detail,run.polls,run.calls,run.wraps);
        std::exit(1);
    }
}
namespace projected_cpu {
template<class T> T read_tagged(Memory& m,u32 a,int){
    return sizeof(T)==2?m.ReadU16(a):m.ReadU32(a);
}
void write_tagged(Memory& m,u32 a,int,u32 value){m.WriteU32(a,value);}
}
void PgxpCpu_Addi(int,int,int,u32,u32){}
void PgxpCpu_Invalidate(int){}
void PgxpCpu_InvalidateMem(u32,u32){}
void PgxpCpu_Sh(int,u32 a,u32 value){
    check(a==pending,"unexpected halfword store");
    if(u16(value)==65535)++run.wraps;
}
void nfs4_func_80100BB0(Cpu&,Memory&){++run.unlocks;}
void nfs4_iSNDserver(Cpu&,Memory&){++run.calls;}

void simulation_poll(Cpu& c,Memory& m){
    check(++run.polls<70000,"audio drain did not terminate");
    if(run.polls!=run.trigger)return;
    check(c.S0==audio&&m.ReadU8(depth)==0&&m.ReadU16(pending)>0,"wrong interrupt point");
    if(run.nested){
        // The interrupt uses its own stack. It enters and leaves audio,
        // consuming the pending ticks while the outer CPU is suspended.
        const Cpu saved=c;
        c.SP=0xe000;
        m.WriteU8(depth,1);
        run.leave(c,m);
        c=saved;
        check(!m.ReadU16(pending)&&!m.ReadU8(depth),"nested leave did not drain");
    }else{
        const unsigned left=m.ReadU16(pending);
        check(run.consume<=left,"invalid interrupt fixture");
        m.WriteU16(pending,u16(left-run.consume));
    }
}

@FUNCTIONS@

void test(Trial trial,u16 ticks,u8 locks,unsigned expectedCalls,unsigned expectedWraps=0){
    run=trial;
    memory.WriteU16(pending,ticks);
    memory.WriteU8(depth,locks);
    Cpu c{};
    c.SP=0x801ff000;c.RA=0x80012344;c.S0=0x12345678;
    run.leave(c,memory);
    check(c.SP==0x801ff000&&c.RA==0x80012344&&c.S0==0x12345678,"corrupt caller state");
    check(run.unlocks==1u+run.nested&&memory.ReadU8(depth)==locks-1,"unbalanced leave");
    check(memory.ReadU16(pending)==(locks>1?ticks:0),"wrong final pending count");
    check(run.polls>=run.trigger&&run.calls==expectedCalls,"wrong callback count");
    check(run.wraps==expectedWraps,"unexpected pending counter wrap");
    std::printf("%s: %u polls, %u callbacks, %u wraps\n",run.name,run.polls,run.calls,run.wraps);
}
}

int main(){
    using namespace nfs4vita;
    const auto leave=nfs4_iSNDleaveaudio;
    test({"empty",leave,0,0,false},0,1,0);
    test({"still locked",leave,0,0,false},4,2,0);
    test({"ordinary",leave,0,0,false},5,1,5);
    test({"interrupt clears last tick",leave,1,1,false},1,1,0);
    test({"partial drain on second poll",leave,2,3,false},6,1,3);
    test({"nested leave on second poll",leave,2,0,true},5,1,5);
    test({"negative control without post-poll guard",unchecked_leave,2,0,true},5,1,5+65536,1);
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, nargs="?", default=SWITCH)
    parser.add_argument("--compiler", default=os.environ.get("CXX"))
    parser.add_argument("--output", type=Path, default=WORK)
    args = parser.parse_args()
    compiler = args.compiler or shutil.which("clang++") or shutil.which("g++")
    if not args.source.is_file():
        parser.error("Build the direct renderer first or pass the generated nfs4_051.cpp")
    if not compiler or not (compiler := shutil.which(str(compiler))):
        parser.error("Specify a host C++17 compiler with --compiler")
    compiler = Path(compiler).resolve()
    code = HARNESS.replace("@FUNCTIONS@", extract(args.source))
    args.output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.output.resolve(), prefix="audio-drain-") as work:
        cpp = Path(work) / "drain.cpp"
        cpp.write_text(code, encoding="utf-8")
        exe = cpp.with_suffix(".exe" if os.name == "nt" else "")
        subprocess.run([compiler, "-std=c++17", "-O2", "-I", ROOT / "vita", cpp,
                        ROOT / "vita/memory.cpp", "-o", exe], check=True, cwd=work)
        env = os.environ.copy()
        if os.name == "nt":
            env["PATH"] = str(compiler.parent) + os.pathsep + env.get("PATH", "")
        subprocess.run([exe], check=True, cwd=work, timeout=10, env=env)


if __name__ == "__main__":
    main()
