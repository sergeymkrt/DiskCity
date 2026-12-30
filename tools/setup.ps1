# Собирает установщик и update.txt: по нему установленная программа узнаёт о новой версии.
param(
    [Parameter(Mandatory)][string]$Build,
    [Parameter(Mandatory)][string]$Package,
    [Parameter(Mandatory)][string]$Out
)
$ErrorActionPreference = "Stop"
$version = (Get-Content "$Build/version.txt" -Raw).Trim()
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
$Package = (Resolve-Path $Package).Path

# Inno Setup уже есть на сборочной машине GitHub.
$iscc = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe"
& $iscc /Qp "/DAppVersion=$version" "/DPackage=$Package" "/DOut=$Out" "$PSScriptRoot/../installer/DiskCity.iss"
if ($LASTEXITCODE) { throw "Установщик не собрался" }

$setup = Get-Item "$Out/DiskCity-windows-x64-setup.exe"
$hash = (Get-FileHash $setup -Algorithm SHA256).Hash.ToLower()
"version=$version`nsize=$($setup.Length)`nsha256=$hash`n" | Set-Content -NoNewline -Encoding ascii "$Out/update.txt"
Get-Content "$Out/update.txt"
