# Downloads bore.exe (official release from github.com/ekzhang/bore) next to the game.
$ErrorActionPreference = 'Stop'
try {
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    $url = 'https://github.com/ekzhang/bore/releases/download/v0.6.0/bore-v0.6.0-x86_64-pc-windows-msvc.zip'
    $tmp = Join-Path $env:TEMP 'bore_dl'
    if (Test-Path $tmp) { Remove-Item $tmp -Recurse -Force }
    New-Item -ItemType Directory -Path $tmp | Out-Null
    $zip = Join-Path $tmp 'bore.zip'
    Invoke-WebRequest -Uri $url -OutFile $zip -UseBasicParsing
    Expand-Archive -Path $zip -DestinationPath $tmp -Force
    $exe = Get-ChildItem -Path $tmp -Recurse -Filter bore.exe | Select-Object -First 1
    if (-not $exe) { throw 'bore.exe not found inside the archive' }
    Copy-Item $exe.FullName (Join-Path $PSScriptRoot 'bore.exe') -Force
    Remove-Item $tmp -Recurse -Force
    Write-Host 'bore.exe downloaded OK'
} catch {
    Write-Host ('bore download failed: ' + $_.Exception.Message)
    exit 1
}
