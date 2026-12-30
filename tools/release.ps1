#requires -Version 7.2
[CmdletBinding()]
param(
    [ValidateSet('Init','Prepare','Collect','Sign','Verify','Backup')][string]$Action='Verify',
    [string]$ReleaseVersion,
    [string]$Directory,
    [string]$BackupPath,
    [switch]$PendingMac,
    [string]$KeyPath = $env:NFS4_RELEASE_KEY
)
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot -Parent
if(!$Directory){ $Directory=Join-Path $root 'build/release' }
$version=(Get-Content "$root/VERSION" -Raw).Trim()
if($ReleaseVersion){
    if($Action -ne 'Prepare'){throw 'Specify -ReleaseVersion only with Prepare'}
    $version=$ReleaseVersion
}
if($version -cnotmatch '^(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})$'){throw 'Use MAJOR.MINOR.PATCH in VERSION'}
if([int]$version.Split('.')[0] -gt 99 -or [int]$version.Split('.')[1] -gt 9 -or [int]$version.Split('.')[2] -gt 9){
    throw 'This version needs a new Vita APP_VER mapping. Update the packager and release check together.'
}
$header=Join-Path $root 'shared/update/release.hpp'
$signer=[Security.Cryptography.ECDsa]::Create([Security.Cryptography.ECCurve+NamedCurves]::nistP256)
$encrypted = [string]::IsNullOrEmpty($KeyPath)
if ($encrypted -and $IsWindows){ $KeyPath=Join-Path $env:LOCALAPPDATA 'NFS4-Release/signing.dpapi' }
function PublicHex {
    $q=$signer.ExportParameters($false).Q
    return [Convert]::ToHexString([byte[]]($q.X+$q.Y)).ToLowerInvariant()
}
function ReadSigningKey {
    if(!$KeyPath -or !(Test-Path -LiteralPath $KeyPath -PathType Leaf)){throw 'Missing release signing key. Restore the encrypted backup via NFS4_RELEASE_KEY.'}
    if($encrypted){
        $data=[Security.Cryptography.ProtectedData]::Unprotect([IO.File]::ReadAllBytes($KeyPath),$null,'CurrentUser')
        try{$count=0;$signer.ImportPkcs8PrivateKey($data,[ref]$count)}
        finally{[Array]::Clear($data)}
    } else {
        $pw=Read-Host 'Release backup passphrase' -MaskInput
        $signer.ImportFromEncryptedPem([IO.File]::ReadAllText($KeyPath),$pw)
        $pw=$null
    }
    if((PublicHex) -cne $publicKey){throw 'Signing key does not match the embedded public key'}
}
if($Action -eq 'Init'){
    if(!$IsWindows -or !$encrypted){throw 'Run Init on the Windows release workstation using its protected key store'}
    if((Test-Path $header) -or (Test-Path $KeyPath)){throw 'Refusing to replace an existing update key'}
    [IO.Directory]::CreateDirectory((Split-Path $KeyPath))|Out-Null
    $secret=$signer.ExportPkcs8PrivateKey()
    try{$data=[Security.Cryptography.ProtectedData]::Protect($secret,$null,'CurrentUser')}
    finally{[Array]::Clear($secret)}
    $f=[IO.File]::Open($KeyPath,'CreateNew','Write','None')
    try{$f.Write($data)}finally{$f.Dispose()}
    $publicKey=PublicHex
} else {
    $current=[IO.File]::ReadAllText($header)
    if($current -cnotmatch '#define NFS4_SIGNER_HEX "([0-9a-f]{128})"'){throw 'Invalid public key'}
    $publicKey=$Matches[1]
}
$expected="#pragma once\n#define NFS4_RELEASE_VERSION ""$version""\n#define NFS4_SIGNER_HEX ""$publicKey""\n".Replace('\n',[string][char]10)
if($Action -in 'Init','Prepare'){
    if($ReleaseVersion){[IO.File]::WriteAllText("$root/VERSION",$version+[char]10)}
    if($current -cne $expected){[IO.File]::WriteAllText($header,$expected)}
    Write-Host "Configured v$version"
    return
}
if($Action -eq 'Backup'){
    if(!$BackupPath -or ![IO.Path]::IsPathFullyQualified($BackupPath) -or [IO.Path]::GetFullPath($BackupPath).StartsWith($root,[StringComparison]::OrdinalIgnoreCase)){throw 'Specify an absolute backup path outside the project.'}
    ReadSigningKey
    $pw=Read-Host 'New backup passphrase' -MaskInput
    if($pw.Length -lt 16 -or $pw -cne (Read-Host 'Repeat passphrase' -MaskInput)){throw 'Passphrases must match and have at least 16 characters.'}
    $pbe=[Security.Cryptography.PbeParameters]::new('Aes256Cbc',[Security.Cryptography.HashAlgorithmName]::SHA256,600000)
    $pem=$signer.ExportEncryptedPkcs8PrivateKeyPem($pw,$pbe)
    $pw=$null
    $file=[IO.File]::Open($BackupPath,'CreateNew','Write','None')
    try{$file.Write([Text.Encoding]::ASCII.GetBytes($pem))}finally{$file.Dispose()}
    return
}
if($current.Replace([string][char]13,'') -cne $expected){throw 'Run Prepare before building all release binaries.'}
$python=Join-Path $root 'build/.tools/python/python.exe'
if(!(Test-Path -LiteralPath $python)){$python=if($IsWindows){'python'}else{'python3'}}
$flags=@()
if($PendingMac){$flags+='--pending-mac'}
if($Action -eq 'Collect'){
    [IO.Directory]::CreateDirectory($Directory)|Out-Null
    foreach($rid in 'win-x64','linux-x64'){
        & $python -I "$PSScriptRoot/package_desktop.py" $rid --source "$root/build/release-work/$rid" --output $Directory
        if($LASTEXITCODE){throw "Cannot package $rid"}
    }
    foreach($file in 'switch/NFS4-Switch.zip','switch/nfs4.nro','vita/NFS4-Vita.vpk','vita/nfs4.self'){
        Copy-Item -LiteralPath (Join-Path "$root/build" $file) -Destination $Directory -Force
    }
}
& $python -I "$PSScriptRoot/check_release.py" $Directory @flags
if($LASTEXITCODE){throw 'The release package checks failed.'}
if($Action -eq 'Collect'){return}
$assets=[ordered]@{'win-x64'='NFS4-win-x64.zip';'linux-x64'='NFS4-linux-x64.zip';'osx-arm64'='NFS4-osx-arm64.zip';'switch'='nfs4.nro';'vita'='nfs4.self'}
if($PendingMac){
    if(Test-Path (Join-Path $Directory 'NFS4-osx-arm64.zip')){throw 'The Mac application package is present. Run without -PendingMac.'}
    $assets.Remove('osx-arm64')
    Write-Warning 'Mac application pending. The assembly kit cannot be installed by the updater.'
}
$files=@($assets.Values)+@('NFS4-Switch.zip','NFS4-Vita.vpk','NFS4-win-x64-Setup.exe')
$manifest=Join-Path $Directory 'nfs4-updates.txt'
$body="NFS4-UPDATE-1 $version"+[char]10
foreach($key in $assets.Keys){
    $file=Get-Item -LiteralPath (Join-Path $Directory $assets[$key])
    if($file.Length -le 0 -or $file.Length -gt 536870912){throw "Bad length $file"}
    if($key -in 'switch','vita' -and $file.Length -gt 67108864){throw "Console payload too large: $file"}
    $digest=(Get-FileHash -LiteralPath $file.FullName).Hash.ToLowerInvariant()
    $body+="$key $($file.Length) $digest"+[char]10
}
foreach($file in $files){if(!(Test-Path -LiteralPath (Join-Path $Directory $file) -PathType Leaf)){throw "Missing release file $file"}}
$bytes=[Text.Encoding]::ASCII.GetBytes($body)
$scheme=[Security.Cryptography.DSASignatureFormat]::IeeeP1363FixedFieldConcatenation
$hash=[Security.Cryptography.HashAlgorithmName]::SHA256
if($Action -eq 'Sign'){
    ReadSigningKey
    $sig=[Convert]::ToHexString($signer.SignData($bytes,$hash,$scheme)).ToLowerInvariant()
    [IO.File]::WriteAllText($manifest,$body+"signature $sig"+[char]10)
}
$ec=[Security.Cryptography.ECParameters]::new()
$ec.Curve=[Security.Cryptography.ECCurve+NamedCurves]::nistP256
$point=[Security.Cryptography.ECPoint]::new()
$point.X=[Convert]::FromHexString($publicKey.Substring(0,64))
$point.Y=[Convert]::FromHexString($publicKey.Substring(64))
$ec.Q=$point
$signer.ImportParameters($ec)
$raw=[Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($manifest))
if(!$raw.StartsWith($body,[StringComparison]::Ordinal) -or $raw.Substring($body.Length) -cnotmatch '^signature ([0-9a-f]{128})\n\z' -or
    !$signer.VerifyData($bytes,[Convert]::FromHexString($Matches[1]),$hash,$scheme)){throw 'Release signature or contents do not match'}
$sums=foreach($name in $files+@('nfs4-updates.txt')){(Get-FileHash -LiteralPath (Join-Path $Directory $name)).Hash.ToLowerInvariant()+"  $name"}
$sums=($sums -join [char]10)+[char]10
$checks=Join-Path $Directory 'SHA256SUMS'
if($Action -eq 'Sign'){[IO.File]::WriteAllText($checks,$sums)}
if([IO.File]::ReadAllText($checks) -cne $sums){throw 'Checksum file mismatch'}
Write-Host "Verified release v$version"
