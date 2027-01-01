"""Keep the Vita shaders in sync with the PC port's GL 2.1 backend."""
from pathlib import Path
import re
from textwrap import dedent

NAMES=('FullscreenVs120','PresentFs120','Present24Fs120','BlitVs120','BlitFs120','PrimVs120','PrimFs120')

def extract(source):
    strings={}
    for m in re.finditer(r'(?:private|public|internal) const string (\w+) = (.*?""");',source,re.S):
        name,expr=m.groups()
        pieces=re.split(r'""" \+ "\\n" \+ (\w+) \+ "\\n" \+ """',expr[3:-3])
        text='\n'.join(strings[p] if i%2 else dedent(p).strip() for i,p in enumerate(pieces))
        strings[name]=text
    result={}
    for name in NAMES:
        src=strings[name]
        if not src.startswith('#version 120'):raise ValueError(f'Unexpected shader version: {name}')
        prefix='#version 100\n'
        if name=='PrimFs120':
            prefix+='#extension GL_OES_standard_derivatives : require\n'
        prefix+='precision highp float;\nprecision highp int;'
        result[name]=src.replace('#version 120',prefix,1)
    # The Switch resolves the scene before painting the HD interface.
    # Carry the guest mask bit through that pass, including transparent pixels.
    result['SwitchSceneAA']='''#version 100
precision highp float;
precision highp int;
varying vec2 vUv;
uniform sampler2D uVram;
vec3 sampleRGB(vec2 p) { return texture2D(uVram, p).rgb; }
''' + strings['RaceAA'] + '''
void main() {
    gl_FragColor = vec4(resolveColor(vUv), texture2D(uVram, vUv).a);
}
'''
    return result

def generate(root,output):
    path=root/'external/RecompOne/RecompOne.Runtime/Gpu/Backends/Common/GlShaders.cs'
    shaders=extract(path.read_text(encoding='utf-8-sig'))
    text='#pragma once\nnamespace nfs4vita::shader {\n'
    for name,src in shaders.items():
        text+=f'inline constexpr char {name}[] = R"GLSL({src})GLSL";\n'
    text+='}\n'
    dest=output/'shaders.hpp'
    if not dest.exists() or dest.read_text(encoding='utf-8')!=text:
        dest.write_text(text,encoding='utf-8')
