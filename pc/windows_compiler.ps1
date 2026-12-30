# Both native Windows libraries use the same MinGW toolchain.
$ErrorActionPreference = 'Stop'
$toolchain = Join-Path (Split-Path (Split-Path $PSScriptRoot)) 'redriver2_vita/.toolchain'
if (Test-Path -LiteralPath $toolchain) {
    $compiler = Get-ChildItem -LiteralPath $toolchain -Directory -Filter 'llvm-mingw*' |
        ForEach-Object { Get-ChildItem -LiteralPath $_.FullName -Recurse -Filter 'clang++.exe' -File } |
        Select-Object -First 1 -ExpandProperty FullName
    if ($compiler) { return $compiler }
}
Get-Command clang++,g++ -CommandType Application -ErrorAction SilentlyContinue |
    Select-Object -First 1 -ExpandProperty Source
