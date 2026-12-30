# Run the actual Vita update selector and installer on a host with mocked
# platform calls. Use a throwaway signing key and no console or network.
[CmdletBinding()]
param([string]$Compiler = 'clang++')
$ErrorActionPreference='Stop'
$root = Split-Path -Parent $PSScriptRoot
$base = [IO.Path]::GetFullPath((Join-Path $root 'build/vita'))
$temp = Join-Path $base ('installer-test-' + [guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path "$temp/vita/dev","$temp/shared","$temp/psp2/io","$temp/psp2/kernel","$temp/app","$temp/data"
$signer = [Security.Cryptography.ECDsa]::Create([Security.Cryptography.ECCurve+NamedCurves]::nistP256)
try {
    Copy-Item -LiteralPath "$root/shared/update" -Destination "$temp/shared" -Recurse
    $pub = $signer.ExportParameters($false).Q
    $hex = [Convert]::ToHexString([byte[]]($pub.X + $pub.Y)).ToLowerInvariant()
    @"
#define NFS4_RELEASE_VERSION "0.2.0"
#define NFS4_SIGNER_HEX "$hex"
"@ | Set-Content "$temp/shared/update/release.hpp" -Encoding ascii
    # A Vita mount point contains a colon which is reserved on Windows.
    # Map the two aliases of the same installed slot to our local app folder.
    foreach($file in 'release_slot.hpp','release_installer.cpp') {
        $source = [IO.File]::ReadAllText("$root/vita/dev/$file")
        $source = $source.Replace('ux0:app/NFSH00004/','app/').Replace('ux0:data/nfs4hs/','data/').Replace('app0:nfs4-','app/nfs4-')
        [IO.File]::WriteAllText("$temp/vita/dev/$file",$source)
    }
    foreach($header in 'psp2/io/fcntl.h','psp2/kernel/threadmgr.h','psp2/appmgr.h') {
        [IO.File]::WriteAllText("$temp/$header",'')
    }
    @'
#include <cstdio>
#include <cstring>
namespace vita_update {
struct Screen {
    bool title(const char*) {return false;}
    void choose(int) {}
};
}
constexpr int SCE_CTRL_CIRCLE=1;
static void psvDebugScreenPuts(const char*) {}
static bool allow=true,correct_title=true,commit=true;
static int sceAppMgrAppParamGetString(int pid,int param,char* dest,size_t) {
    if(pid||param!=12)return -1;
    std::strcpy(dest,correct_title?"NFSH00004":"OTHER0001");
    return 0;
}
static int sceAppMgrUmount(const char*) {return allow?0:-1;}
static int sceIoSync(const char*,int) {return 0;}
static int sceIoRemove(const char* path) {return std::remove(path);}
static int sceIoRename(const char* path,const char* out) {return commit?std::rename(path,out):-1;}
'@ | Set-Content "$temp/vita/dev/release_ui.hpp" -Encoding ascii
    foreach($v in '0.1.9','0.2.0','0.2.1','0.2.2','0.2.10','0.3.0') {
        $payload=[Text.Encoding]::ASCII.GetBytes(("test SELF $v|" * 1000))
        $sha=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($payload)).ToLowerInvariant()
        $body="NFS4-UPDATE-1 $v" + [char]10 + "vita $($payload.Length) $sha" + [char]10
        $signature=$signer.SignData([Text.Encoding]::ASCII.GetBytes($body),
            [Security.Cryptography.HashAlgorithmName]::SHA256,
            [Security.Cryptography.DSASignatureFormat]::IeeeP1363FixedFieldConcatenation)
        [IO.File]::WriteAllBytes("$temp/$v.self",$payload)
        [IO.File]::WriteAllText("$temp/$v.txt",$body+'signature '+[Convert]::ToHexString($signature).ToLowerInvariant()+[char]10)
    }
    @'
#include <cassert>
#include <filesystem>
#include <fstream>
#include <string>
#define main vita_main
#include "vita/dev/release_installer.cpp"
#undef main
using namespace vita_update;
namespace fs=std::filesystem;
static void stage(std::string v) {
    fs::copy_file(v+".self",StagedSelf,fs::copy_options::overwrite_existing);
    fs::copy_file(v+".txt",StagedManifest,fs::copy_options::overwrite_existing);
}
static void expect(int index,const char* version="") {
    Offer offer{};
    assert(active_slot(offer)==index);
    assert(!std::strcmp(offer.version,version));
}
int main() {
    expect(-1);
    stage("0.1.9");assert(!install());
    stage("0.2.0");assert(!install());
    stage("0.2.1");allow=false;assert(!install());allow=true;
    correct_title=false;assert(!install());correct_title=true;
    expect(-1);
    assert(install());expect(0,"0.2.1");
    stage("0.2.2");
    std::fstream(StagedManifest,std::ios::in|std::ios::out|std::ios::binary).seekp(18).put('3');
    assert(!install());expect(0,"0.2.1");
    stage("0.2.2");fs::resize_file(StagedSelf,300);
    assert(!install());expect(0,"0.2.1");
    stage("0.2.2");commit=false;assert(!install());expect(0,"0.2.1");
    commit=true;assert(install());expect(1,"0.2.2");
    stage("0.2.1");assert(!install());expect(1,"0.2.2");
    stage("0.2.10");assert(install());expect(0,"0.2.10");
    fs::resize_file(Installed[0].self,1);expect(1,"0.2.2");
    stage("0.3.0");assert(install());expect(0,"0.3.0");
    fs::resize_file(Installed[0].manifest,15);expect(1,"0.2.2");
    fs::remove(Installed[1].manifest);expect(-1);
    std::puts("PASS signed Vita updates, downgrade rejection, permissions, A/B recovery");
}
'@ | Set-Content "$temp/test.cpp" -Encoding ascii
    Push-Location -LiteralPath $temp
    try {
        & $Compiler -std=c++17 -O2 -static -I. test.cpp -o test.exe
        if($LASTEXITCODE){throw 'Could not compile Vita installer test'}
        & "$temp/test.exe"
        if($LASTEXITCODE){throw 'Installer test failed'}
    } finally { Pop-Location }
} finally {
    $signer.Dispose()
    $resolved = (Resolve-Path -LiteralPath $temp).Path
    if((Split-Path -Parent $resolved) -eq $base -and (Split-Path -Leaf $resolved) -match '^installer-test-[a-f0-9]{32}$'){
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
