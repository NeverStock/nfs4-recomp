# Recompiles the game, applies the patches and publishes it into build\<runtime>\.
# .\build.ps1                      Windows build in build\win-x64\
# .\build.ps1 -Runtime linux-x64   Linux build in build\linux-x64\ (also works from Windows)
param(
    [string]$Runtime = 'win-x64',
    [switch]$Recompiler,
    [string]$NativeCompiler = $env:NFS4_CXX,
    [switch]$SkipVendorUpscalers
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$toolDir = Join-Path $root 'build/.tools'
if ($env:OS -eq 'Windows_NT' -and (Test-Path (Join-Path $toolDir 'dotnet/dotnet.exe'))) {
    $env:DOTNET_ROOT = Join-Path $toolDir 'dotnet'
    $env:Path = "$env:DOTNET_ROOT;$(Join-Path $toolDir 'python');$env:Path"
    $env:DOTNET_CLI_HOME = Join-Path $toolDir 'cli-home'
    $env:DOTNET_CLI_TELEMETRY_OPTOUT = '1'
    $env:NUGET_PACKAGES = Join-Path $toolDir 'nuget'
    if ($Runtime -eq 'win-x64') {
        $env:RestoreSources = $env:NUGET_PACKAGES
        $env:NuGetAudit = 'false'
    }
}
$out = Join-Path $root "build/$Runtime"
$recompilerDir = Join-Path $root 'external/RecompOne/RecompOne.Recompiler'
$recompilerProj = Join-Path $recompilerDir 'RecompOne.Recompiler.csproj'
$recompilerDll = Join-Path $recompilerDir 'bin/Release/net10.0/recompone.dll'

# csc.exe may crash on some older Windows builds, runs the compiler through dotnet.exe instead
$csc = @()
if ($env:OS -eq 'Windows_NT') { $csc = '-p:UseSharedCompilation=false', "-p:CscToolPath=$root", '-p:CscToolExe=csc.cmd' }

$runtimeProj = Join-Path $root 'external/RecompOne/RecompOne.Runtime/RecompOne.Runtime.csproj'
foreach ($project in $recompilerProj, $runtimeProj) {
    if (-not (Test-Path -LiteralPath $project -PathType Leaf)) {
        throw "Missing bundled project $project. Restore external/RecompOne from this checkout."
    }
}

if ($Recompiler -or -not (Test-Path $recompilerDll)) {
    dotnet build $recompilerProj -c Release @csc
    if ($LASTEXITCODE -ne 0) { throw 'building the recompiler failed' }
}

$discDir = Join-Path $root 'disc'
$cue = @(Get-ChildItem $discDir -Filter *.cue -File)
if ($cue.Count -ne 1) { throw 'Place one US SLUS-00826 CUE and its BIN in disc/.' }
dotnet run --project (Join-Path $root 'tools/disc-checks') -c Release @csc -- $cue[0].FullName
if ($LASTEXITCODE -ne 0) { throw 'Incompatible game disc. Recompilation stopped.' }

Push-Location (Join-Path $root 'config')
try { dotnet $recompilerDll nfs4.json -disc $cue[0].FullName | Where-Object { $_ -notmatch '^\[Unknown\]' } }
finally { Pop-Location }
if ($LASTEXITCODE -ne 0) { throw 'recompile failed' }

$python = if (Get-Command python -ErrorAction SilentlyContinue) { 'python' } else { 'python3' }
& $python -I (Join-Path $root 'tools/apply_patches.py')
if ($LASTEXITCODE -ne 0) { throw 'applying the patches failed' }

& $python -I (Join-Path $root 'tools/check_surface_equivalence.py') --adapters-only
if ($LASTEXITCODE -ne 0) { throw 'The PC and Vita rendering adapters diverged.' }

dotnet publish (Join-Path $root 'nfs4.csproj') -c Release -r $Runtime --self-contained true `
    -p:PublishSingleFile=true -p:DebugType=none -p:NoConsole=true @csc -o $out
if ($LASTEXITCODE -ne 0) { throw 'publish failed' }

& (Join-Path $root 'pc/build_renderer.ps1') -Runtime $Runtime -OutputDir $out -NativeCompiler $NativeCompiler -CheckRules
if ($Runtime -eq 'win-x64' -and -not $SkipVendorUpscalers) {
    & (Join-Path $root 'pc/build_upscalers.ps1') -Runtime $Runtime -OutputDir $out -NativeCompiler $NativeCompiler
}

$outDisc = Join-Path $out 'disc'
New-Item -ItemType Directory -Force $outDisc | Out-Null
Get-ChildItem $discDir -File | Where-Object { $_.Extension -in '.cue', '.bin' } | ForEach-Object {
    if (-not (Test-Path (Join-Path $outDisc $_.Name))) {
        Write-Host "copying $($_.Name)"
        Copy-Item $_.FullName $outDisc
    }
}
& (Join-Path $root 'pc/launchers.ps1') -Runtime $Runtime -OutputDir $out
Write-Host "built to $out"
