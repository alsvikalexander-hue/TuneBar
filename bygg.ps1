# Bygger TuneBar til mappen "app". Innstillingene dine der blir ikke rort.
param([string]$Ut = "$PSScriptRoot\app", [string[]]$Ekstra = @())
$ErrorActionPreference = 'Stop'
$r = $PSScriptRoot; $v = "$r\verktoy"; $app = $Ut
$bin = (Get-ChildItem $v -Directory -Filter 'llvm-mingw-*' | Select-Object -First 1).FullName + '\bin'
New-Item -ItemType Directory -Force $app | Out-Null
Push-Location "$r\src"
try {
    & "$bin\x86_64-w64-mingw32-windres.exe" app.rc -O coff -o "$v\app.res"
    if ($LASTEXITCODE) { throw 'Ressurser feilet' }
    # En spiller som kjorer kan ikke overskrives, men den kan gis nytt navn.
    Remove-Item "$app\TuneBar.gammel.exe" -ErrorAction SilentlyContinue
    & "$bin\clang++.exe" @Ekstra -std=c++20 -Os -s -static -municode -mwindows -Wall -Wno-misleading-indentation "-I$v\bass24\c" main.cpp "$v\app.res" "$v\bass24\c\x64\bass.lib" -o "$v\TuneBar.ny.exe" -ld2d1 -ldwrite -ldwmapi -lmfplat -lmfreadwrite -lmfuuid -lole32 -loleaut32 -lshell32 -lshlwapi -lpropsys -luuid -lgdi32 -ladvapi32 -lruntimeobject -lshcore -lwindowscodecs -lurlmon
    if ($LASTEXITCODE) { throw 'Kompilering feilet' }
} finally { Pop-Location }
if (Test-Path "$app\TuneBar.exe") {
    try { Remove-Item "$app\TuneBar.exe" } catch { Move-Item "$app\TuneBar.exe" "$app\TuneBar.gammel.exe" -Force; 'TuneBar kjorer: avslutt og start den for a fa ny versjon.' }
}
Move-Item "$v\TuneBar.ny.exe" "$app\TuneBar.exe"
foreach ($n in 'bass24', 'bassopus24', 'basswebm24', 'bassflac24') {
    $d = Get-ChildItem "$v\$n\x64\*.dll"; if (-not (Test-Path "$app\$($d.Name)")) { Copy-Item $d.FullName $app }
}
Get-ChildItem $app | Select-Object Name, Length
