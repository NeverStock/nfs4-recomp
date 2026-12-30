"""Compile and link the four Vita shader programs on a host ANGLE GLES2 context."""
import argparse
import ctypes as ct
import os
from pathlib import Path
from shaders import extract
from translate import ROOT


def check(angles):
    ptr, num, string = ct.c_void_p, ct.c_int, ct.c_char_p
    seq = lambda *v: (num * len(v))(*v)
    with os.add_dll_directory(str(angles)):
        egl = ct.WinDLL(str(angles/'libEGL.dll'))
        gl = ct.WinDLL(str(angles/'libGLESv2.dll'))
    def bind(lib, name, result, *params):
        fn = getattr(lib, name)
        fn.restype, fn.argtypes = result, params
        return fn
    def require(value, name):
        if not value:
            raise RuntimeError(f'{name} failed with EGL error {egl.eglGetError():#x}')
        return value
    display = require(bind(egl,'eglGetDisplay',ptr,ptr)(None),'eglGetDisplay')
    require(bind(egl,'eglInitialize',num,ptr,ptr,ptr)(display,None,None),'eglInitialize')
    cfg, count = ptr(), num()
    attrs = seq(0x3033,1,0x3040,4,0x3024,8,0x3023,8,0x3022,8,0x3038)
    require(bind(egl,'eglChooseConfig',num,ptr,ptr,ptr,num,ptr)(display,attrs,ct.byref(cfg),1,ct.byref(count)) and count.value,'eglChooseConfig')
    surf = require(bind(egl,'eglCreatePbufferSurface',ptr,ptr,ptr,ptr)(display,cfg,seq(0x3057,16,0x3056,16,0x3038)),'pbuffer')
    ctx = require(bind(egl,'eglCreateContext',ptr,ptr,ptr,ptr,ptr)(display,cfg,None,seq(0x3098,2,0x3038)),'context')
    require(bind(egl,'eglMakeCurrent',num,ptr,ptr,ptr,ptr)(display,surf,surf,ctx),'eglMakeCurrent')
    print(bind(gl,'glGetString',string,num)(0x1f01).decode(), flush=True)
    def verify(obj, kind, key, name):
        ok = num()
        bind(gl,f'glGet{kind}iv',None,num,num,ptr)(obj,key,ct.byref(ok))
        if not ok.value:
            log = ct.create_string_buffer(16384)
            bind(gl,f'glGet{kind}InfoLog',None,num,num,ptr,ptr)(obj,len(log),None,log)
            raise RuntimeError(name+': '+log.value.decode())
    ids = {}
    src = ROOT/'external/RecompOne/RecompOne.Runtime/Gpu/Backends/Common/GlShaders.cs'
    for name, code in extract(src.read_text(encoding='utf-8-sig')).items():
        ident = gl.glCreateShader(0x8b31 if 'Vs' in name else 0x8b30)
        chars = string(code.encode())
        bind(gl,'glShaderSource',None,num,num,ptr,ptr)(ident,1,ct.byref(chars),None)
        gl.glCompileShader(ident)
        verify(ident,'Shader',0x8b81,name)
        ids[name] = ident
    for v,f in [('FullscreenVs120','PresentFs120'),('FullscreenVs120','Present24Fs120'),
                ('BlitVs120','BlitFs120'),('PrimVs120','PrimFs120')]:
        ident = gl.glCreateProgram()
        for stage in (ids[v],ids[f]): gl.glAttachShader(ident,stage)
        gl.glLinkProgram(ident)
        verify(ident,'Program',0x8b82,f)
        print(v, '+', f, 'linked')
    bind(egl,'eglMakeCurrent',num,ptr,ptr,ptr,ptr)(display,None,None,None)
    bind(egl,'eglDestroySurface',num,ptr,ptr)(display,surf)
    bind(egl,'eglDestroyContext',num,ptr,ptr)(display,ctx)
    bind(egl,'eglTerminate',num,ptr)(display)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('angle',type=Path)
    check(parser.parse_args().angle.resolve())
