param(
    [Parameter(Mandatory)][string]$Runtime,
    [Parameter(Mandatory)][string]$OutputDir
)
$ErrorActionPreference = 'Stop'
$folder = (Resolve-Path -LiteralPath $OutputDir).Path
$art = Join-Path $folder 'Artwork'
New-Item -ItemType Directory -Force -Path $art | Out-Null
Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot '../assets/branding') -File |
    Copy-Item -Destination $art -Force

if ($Runtime -like 'win-*' -and $env:OS -eq 'Windows_NT') {
    $title = 'Need for Speed 4: High Stakes'
    # NTFS reserves ASCII colon for streams. Keep the literal title in metadata.
    $filename = $title.Replace([char]58, [char]0xA789) + '.lnk'
    $shell = New-Object -ComObject WScript.Shell
    # WScript.Shell encodes the link filename using the system code page.
    $temporary = Join-Path $folder ([guid]::NewGuid().ToString() + '.lnk')
    $link = $shell.CreateShortcut($temporary)
    $link.TargetPath = (Get-Item -LiteralPath (Join-Path $folder 'nfs4.exe')).FullName
    $link.WorkingDirectory = $folder
    $link.Description = $title
    $link.IconLocation = $link.TargetPath + ',0'
    $link.Save()
    Move-Item -LiteralPath $temporary -Destination (Join-Path $folder $filename) -Force
} elseif ($Runtime -like 'linux-*') {
    $installer = Join-Path $folder 'install-launcher.py'
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'install-launcher.py') -Destination $installer
    if ($IsLinux) {
        & python3 -I $installer --local
        if ($LASTEXITCODE -ne 0) { throw 'Linux desktop entry creation failed' }
    }
}
