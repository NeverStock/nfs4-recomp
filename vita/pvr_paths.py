"""Locate the app-local PowerVR GLES2 runtime and VitaSDK import stubs."""
from pathlib import Path
import os
from translate import ROOT

prefix=Path(os.environ.get('NFS4_PVR_ROOT',ROOT.parent/'redriver2_vita/.toolchain'))
headers=prefix/'PVR_PSP2/include'
stubs=prefix/'vitasdk/arm-vita-eabi/lib'
modules=prefix/'pvr_release'
drivers=('libgpu_es4_ext','libIMGEGL','libGLESv2','libpvr2d','libpvrPSP2_WSEGL')

sdl=Path(os.environ.get('NFS4_SDL_ROOT',prefix/'sdl2-gxm-reent'))

sdl_source=Path(os.environ.get('NFS4_SDL_SOURCE',prefix/'src/SDL-release-2.32.8'))
