# Build only the optional OpenGL / D3D12 bridge and deploy its redistributables.
param(
    [string]$Runtime = 'win-x64',
    [Parameter(Mandatory)][string]$OutputDir,
    [string]$NativeCompiler = $env:NFS4_CXX
)
$ErrorActionPreference = 'Stop'
if ($Runtime -ne 'win-x64' -or $env:OS -ne 'Windows_NT') {
    throw 'The D3D12 upscalers require a Windows x64 build host and target.'
}
if (-not $NativeCompiler) {
    $NativeCompiler = & (Join-Path $PSScriptRoot 'windows_compiler.ps1')
}
if (-not $NativeCompiler) { throw 'Set NFS4_CXX to llvm-mingw clang++ to build the Windows upscalers.' }

$root = Split-Path $PSScriptRoot
$sdk = Join-Path $root 'build/pc-upscalers'
$python = Join-Path $root 'build/.tools/python/python.exe'
if (-not (Test-Path -LiteralPath $python)) {
    $python = if (Get-Command python -ErrorAction SilentlyContinue) { 'python' } else { 'python3' }
}
foreach ($vendor in 'amd', 'nvidia') {
    & $python -IB (Join-Path $PSScriptRoot "fetch_$vendor.py")
    if ($LASTEXITCODE -ne 0) { throw "Failed to prepare the $vendor SDK. Use build.ps1 -SkipVendorUpscalers for an offline build." }
}

$library = Join-Path $sdk 'nfs4-upscale.dll'
& $NativeCompiler -std=c++17 -O2 -shared -static "-I$sdk/amd" "-I$sdk/nvidia/include" `
    (Join-Path $PSScriptRoot 'vendor_bridge.cpp') (Join-Path $PSScriptRoot 'vendor_amd.cpp') `
    (Join-Path $PSScriptRoot 'vendor_nvidia.cpp') -ld3d12 -ldxgi -ldxguid -lopengl32 -o $library
if ($LASTEXITCODE -ne 0) { throw 'Building nfs4-upscale.dll failed.' }

$out = (New-Item -ItemType Directory -Force -Path $OutputDir).FullName
Copy-Item -LiteralPath "$sdk/amd/docs/license.md" -Destination (Join-Path $out 'amd-fsr-license.md') -Force
Copy-Item -LiteralPath "$sdk/amd/3rdpartynotice.md" -Destination (Join-Path $out 'amd-fsr-3rdpartynotice.md') -Force
foreach ($name in 'amd_fidelityfx_loader_dx12.dll', 'amd_fidelityfx_upscaler_dx12.dll') {
    Copy-Item -LiteralPath "$sdk/amd/signedbin/$name" -Destination $out -Force
}
foreach ($name in 'sl.interposer.dll', 'sl.common.dll', 'sl.dlss.dll', 'nvngx_dlss.dll',
                  'nvngx_dlss.license.txt', 'streamline.license.txt') {
    Copy-Item -LiteralPath "$sdk/nvidia/bin/x64/$name" -Destination $out -Force
}
Copy-Item -LiteralPath $library -Destination $out -Force
