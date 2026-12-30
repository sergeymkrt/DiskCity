# Собирает папку и zip: распаковал и запустил.
param(
    [Parameter(Mandatory)][string]$Build,
    [Parameter(Mandatory)][string]$BambouI,
    [Parameter(Mandatory)][string]$Out
)
$ErrorActionPreference = "Stop"
$dir = Join-Path $Out "DiskCity"
Remove-Item -Recurse -Force $dir -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $dir | Out-Null

Copy-Item "$Build/bin/DiskCity.exe", "$Build/bin/DiskCityScan.exe", "$Build/bin/diskcity_scene.dll" $dir
Copy-Item -Recurse "$PSScriptRoot/../app/assets" $dir
Copy-Item "$BambouI/bin/*.dll" $dir
Copy-Item "$BambouI/BambouI-LICENSE.txt" $dir

# Библиотеки Visual C++ кладём рядом, чтобы ничего не устанавливать.
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -property installationPath
$crt = Get-ChildItem "$vs/VC/Redist/MSVC/*/x64/Microsoft.VC*.CRT" -Directory |
    Sort-Object FullName | Select-Object -Last 1
if (-not $crt) { throw "Не найдены библиотеки Visual C++" }
Copy-Item "$($crt.FullName)/*.dll" $dir

# Замер: выдуманный диск на миллион файлов, без ограничения частотой монитора.
"@echo off`r`nstart """" ""%~dp0DiskCity.exe"" --demo 1000000 --no-vsync --spin`r`n" |
    Set-Content -NoNewline -Encoding ascii "$dir/bench-no-vsync.cmd"

$need = "DiskCity.exe", "DiskCityScan.exe", "diskcity_scene.dll", "bamboo.dll", "dxcompiler.dll", "dxil.dll",
        "d3dcompiler_47.dll", "VCRUNTIME140.dll", "VCRUNTIME140_1.dll", "MSVCP140.dll",
        "assets/logo.png", "assets/Unbounded-SemiBold.ttf", "assets/Inter-SemiBold.ttf", "assets/LICENSES.txt"
foreach ($f in $need) { if (-not (Test-Path "$dir/$f")) { throw "В сборке нет $f" } }
Get-ChildItem $dir | Format-Table Name, Length
