# Скачивает зафиксированный BambouI, накладывает патчи, собирает bamboo.dll
# его же скриптом и складывает готовое в -Prefix.
param(
    [Parameter(Mandatory)][string]$Prefix,
    [string]$Source = "out/bamboui-src"
)
$ErrorActionPreference = "Stop"
$PSNativeCommandUseErrorActionPreference = $true
$root = Split-Path $PSScriptRoot -Parent
$commit = (Get-Content "$root/third_party/bamboui/version.txt").Trim()

New-Item -ItemType Directory -Force $Source | Out-Null
$Source = (Resolve-Path $Source).Path
git -C $Source init -q
git -C $Source fetch -q --depth 1 https://github.com/Scrakk-Team/bamboui $commit
git -C $Source -c advice.detachedHead=false checkout -q -f FETCH_HEAD
Get-ChildItem "$root/third_party/bamboui/patches/*.patch" | Sort-Object Name | ForEach-Object {
    Write-Host "Патч: $($_.Name)"
    git -C $Source apply --ignore-whitespace $_.FullName
}

& "$Source/build-windows.ps1" -Target bamboo
if ($LASTEXITCODE) { throw "BambouI не собрался" }
$build = "$Source/build-win-msvc"
cmake --install $build --prefix $Prefix --component bamboo-sdk

# Компилятор шейдеров для Direct3D 12: BambouI кладёт его рядом с bamboo.dll.
foreach ($dll in "dxcompiler.dll", "dxil.dll", "d3dcompiler_47.dll") {
    Copy-Item "$build/$dll" "$Prefix/bin/"
}
Copy-Item "$Source/LICENSE" "$Prefix/BambouI-LICENSE.txt"
