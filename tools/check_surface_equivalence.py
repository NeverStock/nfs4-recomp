"""Compare compiled PC graphics rules with the C++ headers used by both renderers."""
import argparse
from hashlib import sha256
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
# One list of inputs for both compilers. Use the actual managed assembly to
# catch stale generated sources as well as differences in numeric behaviour.
CASES = [
    ("HasOverlays", "uint,bool", "flags"),
    ("HasSkinShift", "uint,bool", "flags"),
    ("Variant", "uint,uint,uint,uint", "selection,flags,mask"),
    ("OverlayOffset", "uint,uint,uint", "selection&255u,1u+flags%3u"),
    ("UseSkin", "bool,uint,bool", "index%2!=0,mask"),
    ("UsePlate", "uint,bool,uint,bool", "selection&3u,index%2!=0,mask"),
    ("PlateOffset", "uint,uint", "selection"),
    ("ArchShade", "uint,uint,uint,bool", "flags%7u,selection%35u,mask"),
    ("PrimaryU", "int,int,int,int", "column+64,(column+64)&128,delta"),
    ("PrimaryV", "int,int,int", "row,delta"),
    ("SecondaryU", "int,int,int", "column,delta"),
    ("SecondaryV", "int,int,int,int", "row,index&255,delta"),
    ("ShadowScale", "bool,float", "index%2==0"),
    ("ShadowLayer", "int,bool,int", "index&65535,index%2==0"),
    ("GroundBias", "float,float", "(index&65535)*0.25f"),
    ("ContactBias", "float,float", "(index&65535)*0.25f"),
    ("LinerMaterial", "uint,bool", "flags&255u"),
    ("LinerX", "int,int", "(int)selection-32768"),
]
EFFECTS = [
    ("RainX", "int,int,int", "column-128,delta"),
    ("RainY", "int,int,int", "row-128,delta"),
    ("DrawRain", "float,float,bool", "delta*8.0f,(row-128)*5.0f"),
    ("RainColor", "uint", ""),
    ("SnowColor", "uint", ""),
    ("SplashSize", "int,int", "delta"),
    ("SplashSpread", "int,int", "delta"),
    ("Intensity", "uint,uint", "flags"),
    ("SplashColor", "uint,uint", "selection"),
    ("LampDepth", "double,float", "delta*67108864.5"),
    ("LampBias", "float,float", "mask*0.25f"),
    ("HaloPage", "bool,uint,int", "index%2!=0,flags"),
    ("AfterSky", "bool,bool", "delta>0"),
    ("FlareTextureAfterScene", "bool,uint,bool", "index%2!=0,selection>>1"),
    ("RingColor", "uint,int,uint", "flags,row&3"),
    ("ShadeSky", "bool,uint,bool", "index%2!=0,flags"),
    ("HorizonPoint", "int,bool,uint,uint,uint,uint", "row&3,delta>0,flags,mask,selection"),
    ("DomeNeighbour", "uint,bool,uint", "selection,index%2!=0"),
    ("DomeEdge", "uint,uint,uint,uint,uint,uint,uint",
     "flags&31u,mask,index%2==0?flags:selection&31u,index%3==0?mask:flags,(uint)column,(uint)row"),
    ("DomeRowOffset", "uint,bool,int", "selection%85u,delta>0"),
    ("DomeRowEdge", "uint,uint,uint,uint,uint", "flags,(uint)column,(uint)row,selection&255u"),
    ("HorizonNeighbour", "uint,bool,uint", "flags&15u,delta>0"),
    ("HorizonSide", "uint,bool,uint", "flags&15u,delta>0"),
    ("HorizonEdge", "uint,uint,uint", "flags,selection"),
    ("HorizonJoin", "float,float,uint,uint,bool", "row&192,column,(uint)(column&192),flags&255u"),
    ("HorizonCoordinate", "float,float,int,float", "row*1.125f,delta*0.25f,(int)selection"),
    ("HorizonDepth", "float,float,int,float", "column*137.0f,row*159.0f,(int)selection"),
    ("HorizonFraction", "float,float,float,float,float", "255.0f,(float)row,255.0f-column,(float)column"),
    ("HorizonProject", "float,float,float,float", "row/255.0f,1.0f/(column+1),1.0f/(mask+1u)"),
    ("HorizonMargin", "uint,float,float,float,float", "selection,(float)(row&127),delta*0.25f,0.0f"),
    ("InRange", "int,int,bool", "delta,column"),
    ("ParticleLayer", "int,int,int", "row,delta"),
    ("ParticleColor", "uint,bool,uint", "flags,delta>0"),
    ("ParticleBlend", "uint,int", "flags"),
    ("BlendPage", "int,int,int", "column,row&3"),
    ("SkidLayer", "int,int", "row"),
    ("Palette", "uint,int,int,int,uint", "flags,column,delta,row-128"),
]
UI = [
    ("PauseStep", "int,int", "(int)selection-32768"),
    ("Coordinate", "int,int", "index-131072"),
    ("MirrorShift", "int,int", "row%3"),
    ("MirrorU", "int,int,int", "column,row%3"),
    ("RadarShape", "uint,uint", "flags&1u"),
    ("MapShape", "uint", ""),
    ("Needle", "int,bool,int", "index-131072,row%2!=0"),
    ("NeedleBaseAngle", "int,bool,int", "index,delta>0"),
    ("NeedleHighlight", "uint,uint", "selection"),
    ("GlyphRow", "uint,int,bool,int", "flags<<16,delta,row%2==0"),
    ("GlyphReflection", "int,int,int", "column,row-128"),
    ("GlyphPage", "uint,uint,uint", "selection<<14,flags"),
    ("ScrollCover", "int,int,bool,bool", "column-128,row&31,index%2!=0"),
    ("ScrollOuter", "int,int,bool,int", "column,row,index%2!=0"),
    ("ScrollInset", "bool,int", "index%2!=0"),
    ("ScrollTint", "bool,uint", "index%2!=0"),
    ("VideoX", "int,int", "column%3"),
    ("VideoY", "bool,int", "delta>0"),
    ("VideoU", "int,bool,int", "row&1,delta>0"),
    ("VideoV", "int,bool,int", "column,delta>0"),
    ("VideoPage", "int,int", "row&1"),
    ("ReflectionTintOffset", "uint,uint", "flags"),
    ("PreviewUV", "int,int,int", "column,delta"),
    ("PreviewVariant", "uint,uint", "flags"),
]
SAMPLING = [("TileBias", "float,float,float", "(column-128)*1.0f,(row-128)*1.0f")]
COMMANDS = [
    ("Fits", "uint,uint,uint,bool", "flags,selection&1023u,(index&1)==0?32767u:262144u"),
    ("SameScope", "uint,uint,bool,bool,bool,bool,bool,bool",
     "flags,flags^(phase&1u),delta>0,(phase&2u)!=0,sliding,(phase&4u)!=0,(phase&8u)!=0"),
    ("SameClip", "int,int,int,int,int,int,int,int,bool",
     "column,row,delta,index,column^(index&1),row,delta,index"),
]
GROUPS = {"SurfaceRules": CASES, "EffectRules": EFFECTS, "UiRules": UI, "UiSampling": SAMPLING, "CommandRules": COMMANDS}
CASES = [case for cases in GROUPS.values() for case in cases]
COUNT = 262144
PAUSE_RESULTS = [("pause direction", "uint", ""), ("slider value", "uint", "")]

# Explicit exceptions are per operation, not per file. Remove an exception
# when the other backend starts using the operation.
DESKTOP_ONLY = {"EffectRules.DomeRowOffset", "EffectRules.DomeRowEdge"}  # extra vertical joins on PC
VITA_ONLY = {"EffectRules.DomeEdgeTag"}  # GXM cache key, implicit in DomeEdge on PC


def check_adapters(root):
    """Catch disconnected consumers even when both copies of a rule still compile."""
    def read(path):
        return re.sub(r"//[^\n]*|/\*.*?\*/", "", path.read_text(encoding="utf-8"), flags=re.S)

    backend = root / "external/RecompOne/RecompOne.Runtime/Gpu/Backends/Common"
    desktop = "\n".join(read(path) for folder in (root / "patches", backend) for path in folder.glob("*.cs"))
    # Both the race module and the front end have injected entry points.
    for module in ("nfs4", "front"):
        with (root / "generated" / (module + ".cs")).open(encoding="utf-8") as game:
            desktop += "\n" + "\n".join(line for line in game if "Nfs4Port." in line)
    vita = "\n".join(read(path) for path in (root / "vita").iterdir() if path.suffix in (".cpp", ".hpp"))
    errors = []
    def calls(text, separator):
        pattern = r"\b(" + "|".join(GROUPS) + r")" + separator + r"(\w+)\s*\("
        return {owner + "." + name for owner, name in re.findall(pattern, text)}

    pc, handheld = calls(desktop, r"\."), calls(vita, "::")
    tested = {owner + "." + method for owner, cases in GROUPS.items() for method, _, _ in cases}
    for actual, expected, label in ((pc - handheld, DESKTOP_ONLY, "PC only"),
                                    (handheld - pc, VITA_ONLY, "Vita only")):
        for rule in sorted(actual ^ expected):
            errors.append(f"{rule}: {label}" if rule in actual else f"{rule}: stale {label} exception")
    for rule in sorted((pc | handheld) - tested - VITA_ONLY):
        errors.append(f"{rule}: missing comparison vector")
    for rule in sorted(tested - pc - handheld):
        errors.append(f"{rule}: neither adapter calls this rule")

    # The atlas and the sampling hooks select features outside the scalar rule set.
    # Both desktop backends replay the same menu graph. VideoV alone cannot
    # catch a platform branch that feeds it the decoder's next write page.
    builders = read(root / "patches/NativeDrawBuilders.cs")
    video = re.search(r"\bvoid\s+TrackVideo\s*\([^)]*\)\s*\{(.*?)\n    \}", builders, re.S)
    if not video or "UiRules.VideoV(" not in video[1]:
        errors.append("missing desktop Track Select preview sampling")
    elif re.search(r"\bOperatingSystem\.Is|\bRuntimeInformation\.IsOSPlatform|#if\b", video[1]):
        errors.append("Track Select must sample the same completed video page on all desktop backends")
    scene = read(root / "vita/race_scene_render.hpp")
    for scrolling in ("true", "false"):
        if not re.search(r"using\s+Layout\s*=\s*[^;]*TrackLayout<\s*" + scrolling + r"\s*,\s*true\s*>", scene):
            errors.append(f"train panel expansion disabled for shader scrolling={scrolling}")
    for call in ("DesktopPause.Dispatch", "DesktopPause.Sample", "NativePreview.RecessLiner",
                 "NativeDrawBuilders.MenuRectEdges", "NativeDrawBuilders.TrackVideo",
                 "DesktopRace.BuildHorizon", "NativeDrawBuilders.FlareQuad",
                 "Enhancements.InterpolateHorizon", "NativeSky.DrawDomePanel", "NativeSky.DrawHorizonPanel",
                 "NativeSky.DrawStar", "NativeEffects.TrackLight", "NativeEffects.CarLight"):
        if "Nfs4Port." + call not in desktop:
            errors.append(f"missing generated PC hook: {call}")
    if errors:
        raise SystemExit("Renderer adapter mismatch:\n" + "\n".join(errors))
    print(f"{len(pc & handheld)} rules called on both platforms, {len(DESKTOP_ONLY | VITA_ONLY)} documented exceptions")


LOOP = """
for (int index=0; index<%d; ++index) {
    uint selection=(uint)(index&65535);
    uint flags=((uint)index*17133u)&65535u;
    uint mask=flags&0xfffu;
    int column=(index>>1)&255, row=(index>>8)&255, delta=index%%513-256;
    uint now=(uint)(index-64);
    uint phase=(uint)(index&127);
    uint dpad=phase<45?128u:phase==45?160u:phase<92?32u:phase==97?16u:phase==104?64u:0u;
    uint key=phase==105?1024u:phase==46?2048u:0u;
    bool sliding=phase<95;
    uint maximum=(index&256)==0?127u:255u;
""" % COUNT


def sources(directory):
    managed = """using System;
using System.IO;
using System.Reflection;
var assembly=Assembly.LoadFrom(args[0]);
var runtime=Assembly.LoadFrom(Path.Combine(Path.GetDirectoryName(args[0]), "RecompOne.Runtime.dll"));
using var output=new BinaryWriter(File.Create("managed.raw"));
var pause=Activator.CreateInstance(assembly.GetType("Nfs4Port.PauseInput",true));
T Bind<T>(string method) where T:Delegate =>
    pause.GetType().GetMethod(method,BindingFlags.NonPublic|BindingFlags.Instance).CreateDelegate<T>(pause);
var sample=Bind<Action<uint,uint>>("sample");
var direction=Bind<Func<uint,bool,uint,uint>>("direction");
var target=Bind<Func<uint,uint,bool,uint>>("target");
"""
    native = """#include "surface_rules.hpp"
#include "effect_rules.hpp"
#include "ui_rules.hpp"
#include "ui_sampling.hpp"
#include "command_rules.hpp"
#include "pause_input.hpp"
#include <fstream>
using uint=std::uint32_t;
int main(){
    std::ofstream output("native.raw",std::ios::binary);
    auto emit=[&](auto v){output.write(reinterpret_cast<const char*>(&v),sizeof(v));};
    nfs4::graphics::PauseInput pause{};
"""
    owners = {method: group for group, cases in GROUPS.items() for method, _, _ in cases}
    for method, signature, _ in CASES:
        source, prefix = ("runtime", "RecompOne.Runtime.Hle") if owners[method] in ("UiSampling","CommandRules") else ("assembly", "Nfs4Port")
        managed += f'var type{method}={source}.GetType("{prefix}.{owners[method]}",true);\n'
        managed += (f'var {method}=type{method}.GetMethod("{method}",BindingFlags.NonPublic|'
                    f'BindingFlags.Static).CreateDelegate<Func<{signature}>>();\n')
    managed += """
// Exercise the actual desktop adapter at both sides of the ground bias cap.
// Use a zero screen coordinate to match the freshly reset GTE registers.
var effects = assembly.GetType("Nfs4Port.NativeEffects", true);
var pushVertex = runtime.GetType("RecompOne.Runtime.Pgxp.PgxpGte", true)
    .GetMethod("PushVertex").CreateDelegate<Action<float, float, float, uint, int, float>>();
foreach (float roadZ in new[] { 64f, 320f, 400f, 800f }) {
    float z = roadZ * 16f;
    pushVertex(0, 0, z, 0, 0, 1f / 16f);
    var v = effects.GetMethod("CaptureSkidStart").Invoke(null, null);
    float Field(string name) => (float)v.GetType().GetField(name).GetValue(v);
    if (Field("Depth") != z || Field("WorldDepthScale") * z != roadZ ||
        Field("WorldDepthBias") != GroundBias(roadZ) ||
        !(bool)v.GetType().GetField("SurfaceDecal").GetValue(v))
        throw new Exception($"Skid depth does not match the road at {roadZ}");
}
Console.WriteLine("Skid projection preserves texture depth and matches road depth and bias.");
"""
    managed += LOOP
    native += LOOP
    for method, _, inputs in CASES:
        managed += f"    output.Write({method}({inputs}));\n"
        native += f"    emit(nfs4::graphics::{owners[method]}::{method}({inputs}));\n"
    # Replay holds, change of direction, missed polls, navigation and clock wrap
    # on a single live instance per backend, in addition to pure scalar tests.
    for receiver, write in (("", "output.Write"), ("pause.", "emit")):
        body = f"""    {receiver}sample(dpad,now);
    uint command=(index%5==0)?0u:{receiver}direction(key,sliding,now);
    {write}(command);
    {write}({receiver}target(selection%(maximum+1u),maximum,delta>0));
"""
        if receiver:
            native += body
        else:
            managed += body
    (directory / "Program.cs").write_text(managed + "}\n", encoding="utf-8")
    (directory / "check.cpp").write_text(native + "}\nreturn output.flush()?0:1;\n}\n", encoding="utf-8")
    (directory / "Check.csproj").write_text("""<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <TargetFramework>net10.0</TargetFramework>
    <OutputType>Exe</OutputType>
    <NuGetAudit>false</NuGetAudit>
  </PropertyGroup>
</Project>
""", encoding="utf-8")


def check(directory, args):
    compiler = [args.cxx, "-std=c++17", "-O2"]
    if sys.platform == "win32":
        # build.ps1 can use a sibling llvm-mingw that is not on PATH.
        compiler.append("-static")
    elif sys.platform == "darwin":
        # Match macos/build.sh and C# rounding in HorizonProject on Apple Silicon.
        compiler.append("-ffp-contract=off")
    # Also test the expected behaviour. Shared regressions would otherwise
    # produce two identical output streams and pass the comparison.
    for name in ("test_vita_pause_slider", "check_scene_atlas", "check_shared_graphics", "check_metal_ranges"):
        test = directory / (name + ".exe")
        subprocess.run([*compiler, ROOT / "tools" / (name + ".cpp"),
                        "-o", test], check=True, cwd=directory)
        subprocess.run([test], check=True, cwd=directory)
    # Clang supports the same short vector arithmetic as the Metal shader.
    # Exercise the actual fragment code, including destination blending.
    if sys.platform == "darwin" or "clang" in Path(args.cxx).name:
        shader = (ROOT / "macos/Nfs4.metal").read_text(encoding="utf-8")
        shade = shader.index("inline float4 shadePrim(")
        compose = shader[shader.index("inline float4 compose("):shade].replace("thread float4 &", "float4 &")
        (directory / "metal_compose.inc").write_text(compose, encoding="utf-8")
        begin = shader.index("float2 k = u.blend", shade)
        end = shader.index("if (f.page & 0xe000)", begin)
        (directory / "metal_lights.inc").write_text(shader[begin:end], encoding="utf-8")
        lights = directory / "check_metal_lights.exe"
        subprocess.run([*compiler, "-I", directory, ROOT / "tools/check_metal_lights.cpp",
                        "-o", lights], check=True, cwd=directory)
        subprocess.run([lights], check=True, cwd=directory)
    sources(directory)
    exe = directory / "check.exe"
    subprocess.run([*compiler, "-I", ROOT / "shared/graphics",
                    "check.cpp", "-o", exe], check=True, cwd=directory)
    subprocess.run([exe], check=True, cwd=directory)
    subprocess.run([args.dotnet, "run", "-c", "Release", "--", args.assembly.resolve()],
                   cwd=directory, check=True)
    native = (directory / "native.raw").read_bytes()
    managed = (directory / "managed.raw").read_bytes()
    results = CASES + PAUSE_RESULTS
    widths = [1 if sig.endswith(",bool") else 4 for _, sig, _ in results]
    stride = sum(widths)
    if len(native) != COUNT * stride or len(managed) != COUNT * stride:
        raise SystemExit("Unexpected result length or unsupported scalar layout")
    if managed != native:
        first = next(i for i, (a, b) in enumerate(zip(native, managed)) if a != b)
        index, offset = divmod(first, stride)
        for width, (method, _, _) in zip(widths, results):
            if offset < width:
                raise SystemExit(f"{method} differs at input {index}")
            offset -= width
    print(f"{len(results) * COUNT} equal results, SHA-256 {sha256(native).hexdigest()}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("assembly", type=Path, nargs="?", help="Published nfs4.dll from the intermediate build directory")
    parser.add_argument("--adapters-only", action="store_true", help="Check shared call sites without compiling test programs")
    parser.add_argument("--cxx", default="c++", help="Host GCC or Clang C++ driver")
    parser.add_argument("--dotnet", default="dotnet")
    options = parser.parse_args()
    check_adapters(ROOT)
    if options.adapters_only:
        raise SystemExit(0)
    if not options.assembly:
        parser.error("assembly is required unless --adapters-only is used")
    with tempfile.TemporaryDirectory(prefix="nfs4-surfaces-") as temp:
        check(Path(temp), options)
