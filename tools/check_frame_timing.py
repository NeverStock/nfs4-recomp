"""Replay identical timing events in the built desktop runtime and native headers."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]
# Both probes write one fixed-size record per event, including unused poses.
# Use powers of two for the synthetic delays. Check the actual 59.94/60 Hz
# sampling path separately in check_presentation_motion.cpp.
COUNT = 65536
RECORD_BYTES = 4 + 8 * 4 + 2 * 4 + 2 * 8 + 4
PROBE = """
for (int index=0; index<%d; ++index) {
    int i=index%%1024;
    int block=(index/1024)%%8;
    int rate=block==0?50:block==1?60:block==2?64:block==3?120:
             block==4?144:block==5?165:block==6?240:320;
    if(i==0 || i==703) {
        clear();
        debt=0;
        deadline=0;
    }
    int count=advance(i==702?0:64, rate);
    if(count==0 && i>128 && recover(i%%23<17?14.0:22.0)) count=1;
    emit(count);
    for(int j=0;j<8;++j) emit(j<count?weights[j]:0.0f);

    if(i%%173==0) cut();
    follow(i>512 && i<700?2.0f:i%%15==0?2.0f:1.0f, 1.0625f);
    emit(lag());
    emit(pressure());

    double period=1000.0/rate;
    double elapsed=i%%197==0?55.0:i%%17==0?1.25:i%%9==0?period*1.125:0.0;
    if(count>1) deadline=align(deadline,period,debt,6.0,weights[0]);
    deadline=next(deadline,deadline+elapsed,period,ref debt);
    emit(deadline);
    emit(debt);
    int pose=i%%2;
    emit(due(pose,count,pose*period+elapsed,period));
}
""" % COUNT

NATIVE = """
#include "frame_timing.hpp"
#include <fstream>
using namespace nfs4::graphics;
int main(){
    std::ofstream file("native.raw",std::ios::binary);
    auto emit=[&](auto x){file.write(reinterpret_cast<const char*>(&x),sizeof(x));};
    FrameSchedule schedule;
    FramePhase phase;
    float weights[FrameTiming::MaxDisplayFrames]{};
    auto clear=[&](){schedule.Reset();};
    auto advance=[&](int s,int t){return schedule.Advance(s,t,weights);};
    auto recover=[&](double lead){return schedule.RecoverLateSkip(lead,weights);};
    auto cut=[&](){phase.Cut();};
    auto follow=[&](float e,float step){phase.Follow(e,step);};
    auto lag=[&](){return phase.lag;};
    auto pressure=[&](){return phase.catchup;};
    auto align=FrameTiming::AlignFirstPose;
    auto next=FrameTiming::NextDeadline;
    auto due=FrameTiming::DuePose;
    double deadline=0,debt=0;
""" + PROBE.replace("ref debt", "debt") + """
    return file.flush()?0:1;
}
"""

MANAGED = """
using System;
using System.IO;
using System.Reflection;
var runtime=Assembly.LoadFrom(args[0]);
var clock=Activator.CreateInstance(runtime.GetType("RecompOne.Runtime.Interp.InterpClock",true));
var phase=Activator.CreateInstance(runtime.GetType("RecompOne.Runtime.Hle.FramePhase",true));
const BindingFlags instance=BindingFlags.Instance|BindingFlags.Public|BindingFlags.NonPublic;
T bind<T>(object obj,string name) where T:Delegate =>
    obj.GetType().GetMethod(name,instance).CreateDelegate<T>(obj);
T timing<T>(string name) where T:Delegate =>
    clock.GetType().GetMethod(name,BindingFlags.Static|BindingFlags.NonPublic).CreateDelegate<T>();
var clear=bind<Action>(clock,"Reset");
var advance=bind<Func<int,int,int>>(clock,"Advance");
var recover=bind<Func<double,bool>>(clock,"RecoverLateSkip");
var weights=(float[])clock.GetType().GetField("_weights",instance).GetValue(clock);
var cut=bind<Action>(phase,"Cut");
var follow=bind<Action<float,float>>(phase,"Follow");
var currentLag=phase.GetType().GetField("lag",instance);
var catchup=phase.GetType().GetField("catchup",instance);
float lag() => (float)currentLag.GetValue(phase);
float pressure() => (float)catchup.GetValue(phase);
var align=timing<Func<double,double,double,double,double,double>>("AlignFirstPose");
var next=timing<NextDeadline>("NextDeadline");
var due=timing<Func<int,int,double,double,int>>("DuePose");
double deadline=0,debt=0;
using var file=new BinaryWriter(File.Create("managed.raw"));
""" + PROBE.replace("emit(", "file.Write(") + """
delegate double NextDeadline(double deadline,double actual,double period,ref double debt);
"""


def check(args, folder):
    def run(*command):
        subprocess.run(command, cwd=folder, check=True)

    compiler = [args.cxx, "-std=c++17", "-O2", "-ffp-contract=off"]
    if sys.platform == "win32":
        compiler.append("-static")
    run(*compiler, ROOT / "tools/check_presentation_motion.cpp", "-o", "motion.exe")
    run(folder / "motion.exe")
    (folder / "sample.cpp").write_text(NATIVE, encoding="utf-8")
    run(*compiler, "-I", ROOT / "shared/graphics", "sample.cpp", "-o", "sample.exe")
    run(folder / "sample.exe")
    (folder / "Program.cs").write_text(MANAGED, encoding="utf-8")
    (folder / "NuGet.Config").write_text(
        "<configuration><packageSources><clear/></packageSources></configuration>", encoding="utf-8")
    (folder / "Timing.csproj").write_text("""<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <TargetFramework>net10.0</TargetFramework>
    <OutputType>Exe</OutputType>
    <NuGetAudit>false</NuGetAudit>
  </PropertyGroup>
</Project>
""", encoding="utf-8")
    run(args.dotnet, "run", "-c", "Release", "--", args.runtime.resolve())
    native = (folder / "native.raw").read_bytes()
    managed = (folder / "managed.raw").read_bytes()
    if len(native) != COUNT * RECORD_BYTES or len(managed) != len(native):
        raise SystemExit(f"Unexpected trace sizes {len(native)} and {len(managed)}")
    if native != managed:
        pos = next(i for i, (a, b) in enumerate(zip(native, managed)) if a != b)
        event, offset = divmod(pos, RECORD_BYTES)
        raise SystemExit(f"Timing mismatch at event {event}, byte {offset} of {RECORD_BYTES}")
    print(f"Matched {COUNT} timing events including all pose weights, phase and deadlines")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runtime", type=Path, help="Built RecompOne.Runtime.dll")
    parser.add_argument("--cxx", default="c++", help="Host GCC or Clang C++ driver")
    parser.add_argument("--dotnet", default="dotnet")
    options = parser.parse_args()
    if not options.runtime.is_file():
        parser.error("Please provide a built runtime assembly")
    with tempfile.TemporaryDirectory(prefix="nfs4-timing-") as temp:
        check(options, Path(temp))
