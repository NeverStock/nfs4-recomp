# This script can also rebuild only the native renderer and LAN library.
param(
    [Parameter(Mandatory)][string]$Runtime,
    [Parameter(Mandatory)][string]$OutputDir,
    [string]$NativeCompiler = $env:NFS4_CXX,
    [switch]$CheckRules
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$out = (Resolve-Path -LiteralPath $OutputDir).Path
$nativeWindows = $Runtime -eq 'win-x64' -and $env:OS -eq 'Windows_NT'
$nativeLinux = $Runtime -eq 'linux-x64' -and $IsLinux
$crossLinux = $Runtime -eq 'linux-x64' -and -not $nativeLinux
if ($nativeWindows -or $nativeLinux -or $crossLinux) {
    $driver = @()
    if ($crossLinux) {
        if (-not $NativeCompiler) {
            $NativeCompiler = (Get-Command zig -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1).Source
        }
        if (-not $NativeCompiler -or [IO.Path]::GetFileNameWithoutExtension($NativeCompiler) -ne 'zig') {
            throw 'For linux-x64 cross-compilation, install Zig and pass -NativeCompiler with the path to zig. The Linux LAN library is required.'
        }
        $driver = @('c++', '-target', 'x86_64-linux-gnu.2.28')
    }
    if (-not $NativeCompiler -and $nativeWindows) {
        $NativeCompiler = & (Join-Path $PSScriptRoot 'windows_compiler.ps1')
    }
    if (-not $NativeCompiler) {
        $NativeCompiler = Get-Command clang++,g++ -CommandType Application -ErrorAction SilentlyContinue |
            Select-Object -First 1 -ExpandProperty Source
    }
    if (-not $NativeCompiler) { throw 'Building the native renderer requires a C++ compiler. Set NFS4_CXX to llvm-mingw clang++ on Windows or clang++/g++ on Linux.' }
    $nativeFlags = @('-std=c++17', '-O2', '-shared', '-fno-exceptions', '-fno-rtti', '-DNFS4_DESKTOP_MESH', "-I$root/vita")
    if ($nativeWindows) {
        $nativeFlags += '-static'
        $nativeLibrary = Join-Path $out 'nfs4-renderer.dll'
    } else {
        $nativeFlags += '-fPIC', '-fvisibility=hidden'
        $nativeLibrary = Join-Path $out 'libnfs4-renderer.so'
    }
    $lanLibraries = @()
    if ($nativeWindows) { $lanLibraries = @('-lws2_32') }
    & $NativeCompiler @driver @nativeFlags (Join-Path $root 'pc/race_renderer.cpp') `
        (Join-Path $root 'vita/scene_geometry.cpp') (Join-Path $root 'vita/scene_meshes.cpp') (Join-Path $root 'vita/lan.cpp') @lanLibraries -o $nativeLibrary
    if ($LASTEXITCODE -ne 0) { throw 'building the native renderer failed' }
} else {
    throw "Unsupported native renderer target $Runtime on this host. For Apple Silicon use macos/build.sh."
}
# The compiled rule tests execute a host binary. A Linux cross-compiler
# alone cannot run those tests on Windows. build.ps1 always checks adapters.
if ($CheckRules -and -not $crossLinux) {
    $python = if (Get-Command python -ErrorAction SilentlyContinue) { 'python' } else { 'python3' }
    $assembly = Join-Path $root "bin/Release/net10.0/$Runtime/nfs4.dll"
    & $python -I (Join-Path $root 'tools/check_surface_equivalence.py') $assembly --cxx $NativeCompiler
    if ($LASTEXITCODE -ne 0) { throw 'The compiled PC and Vita rules diverged.' }
}
