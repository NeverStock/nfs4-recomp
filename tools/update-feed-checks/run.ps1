#requires -Version 7.6
# Run with pwsh -File tools/update-feed-checks/run.ps1 [-Cxx path/to/clang++]
param([string]$Cxx)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/../..").Path
$source = "$root/shared/update"
$sdk = "$root/build/.tools/dotnet"
if (!$Cxx -and $IsWindows) {
    $Cxx = Get-ChildItem "$root/../redriver2_vita/.toolchain/llvm*/*/bin/clang++.exe" -File -ErrorAction SilentlyContinue |
        Select-Object -First 1 -ExpandProperty FullName
}
if (!$Cxx) { $Cxx = 'clang++' }
$compiler = Get-Command $Cxx -CommandType Application | Select-Object -First 1 -ExpandProperty Source
$windowsBuild = $IsWindows -and (Test-Path "$sdk/dotnet.exe")
$name = 'fixture-' + [guid]::NewGuid().ToString('N')
$work = [IO.Directory]::CreateDirectory("$PSScriptRoot/obj/$name").FullName
$signer = [Security.Cryptography.ECDsa]::Create([Security.Cryptography.ECCurve+NamedCurves]::nistP256)
$oldPath = $env:PATH
$oldRoot = $env:DOTNET_ROOT
$oldHome = $env:DOTNET_CLI_HOME
try {
    if ($windowsBuild) {
        $env:DOTNET_ROOT = $sdk
        $env:DOTNET_CLI_HOME = "$root/build/.tools/cli-home"
        $env:PATH = "$sdk;$oldPath"
    }
    # Only the disposable *public* point is serialized. The signing key stays
    # in memory and is never imported from the release environment.
    $point = $signer.ExportParameters($false).Q
    $pub = [Convert]::ToHexStringLower($point.X + $point.Y)
    $header = "$work/release.hpp"
    @"
#pragma once
#define NFS4_RELEASE_VERSION "0.2.0"
#define NFS4_SIGNER_HEX "$pub"
"@ | Set-Content -LiteralPath $header -Encoding ascii
    Copy-Item -LiteralPath "$source/update.hpp" -Destination $work
    $native = "$work/native" + $(if ($IsWindows) { '.exe' })
    $flags = @('-std=c++17','-O2',"-I$work","-I$source")
    if ($IsWindows) { $flags += '-static' }
    & $compiler @flags "$PSScriptRoot/native.cpp" -o $native
    if ($LASTEXITCODE) { throw 'Native feed checks did not compile.' }

    $opts = @("-p:FixtureHeader=$header", "-p:RestoreSources=$work", '-p:UseSharedCompilation=false')
    if ($windowsBuild -and (Test-Path "$sdk/sdk/10.0.401")) {
        $opts += @("-p:CscToolPath=$root", '-p:CscToolExe=csc.cmd')
    }
    & dotnet build "$PSScriptRoot/FeedChecks.csproj" -c Release --artifacts-path "$work/artifacts" @opts
    if ($LASTEXITCODE) { throw 'Managed feed checks did not compile.' }
    $dll = [IO.File]::ReadAllBytes("$work/artifacts/bin/FeedChecks/release/FeedChecks.dll")
    $tests = [Reflection.Assembly]::Load($dll).GetType('Nfs4Port.FeedChecks', $true)
    $tests::Run($signer, $work, $native)
}
finally {
    $signer.Dispose()
    $env:PATH = $oldPath
    $env:DOTNET_ROOT = $oldRoot
    $env:DOTNET_CLI_HOME = $oldHome
    $resolved = (Resolve-Path -LiteralPath $work).Path
    if ($resolved -eq [IO.Path]::GetFullPath("$PSScriptRoot/obj/$name")) {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
