# Проверяет установщик и обновление целиком: ставит «старую» версию, которая
# ищет релизы на локальном сервере, и ждёт, что она сама станет новой.
# Старая собрана с DISKCITY_RELEASES=http://127.0.0.1:8765.
param(
    [Parameter(Mandatory)][string]$OldSetup,   # папка со старым установщиком
    [Parameter(Mandatory)][string]$OldPackage, # та же старая версия без установки
    [Parameter(Mandatory)][string]$NewSetup,   # папка с настоящим установщиком и update.txt
    [Parameter(Mandatory)][string]$NewPackage,
    [Parameter(Mandatory)][string]$Shots
)
$ErrorActionPreference = "Stop"
. "$PSScriptRoot/shot.ps1"
New-Item -ItemType Directory -Force $Shots | Out-Null
$app = "$env:LOCALAPPDATA\Programs\DiskCity"
$data = "$env:LOCALAPPDATA\DiskCity"
$log = "$data\log.txt"
$key = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\DiskCity_is1"
$file = "DiskCity-windows-x64-setup.exe"
$new = (Select-String -Path "$NewSetup/update.txt" -Pattern '^version=(.+)$').Matches[0].Groups[1].Value
if (Test-Path $app) { throw "DiskCity уже установлен, проверка его бы испортила" }

function Wait-For([string]$what, [int]$seconds, [scriptblock]$ready) {
    $until = (Get-Date).AddSeconds($seconds)
    while (-not (& $ready)) {
        if ((Get-Date) -gt $until) {
            Get-Content $log, "$data\update\setup.log" -ErrorAction SilentlyContinue | Write-Host
            throw "Не дождались: $what"
        }
        Start-Sleep -Milliseconds 300
    }
    Write-Host "ok   $what"
}
function Assert([bool]$ok, [string]$what) {
    if (-not $ok) { Get-Content $log -ErrorAction SilentlyContinue | Write-Host; throw "Не так: $what" }
    Write-Host "ok   $what"
}
function Get-Log { Get-Content $log -Raw -ErrorAction SilentlyContinue }
function Get-Installed { (Get-ItemProperty $key -ErrorAction SilentlyContinue).DisplayVersion }
function Install([string]$folder, [string[]]$more = @()) {
    $p = Start-Process "$folder/$file" -ArgumentList (@("/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART") + $more) -PassThru -Wait
    if ($p.ExitCode) { throw "Установщик завершился с кодом $($p.ExitCode)" }
}
# Пункт «Сканировать в DiskCity» в меню Проводника.
$menus = "Directory", "Drive", "Directory\Background" | ForEach-Object { "HKCU:\Software\Classes\$_\shell\DiskCity" }
function Get-Menus { @($menus | Where-Object { Test-Path $_ }).Count }
function Start-App([string]$exe = "$app\DiskCity.exe") {
    Remove-Item $log -ErrorAction SilentlyContinue
    $p = Start-Process $exe -PassThru
    $null = $p.Handle
    return $p
}
function Close-App($p) {
    Wait-For "окно открыто" 30 { $p.Refresh(); $p.MainWindowHandle -ne 0 }
    $null = $p.CloseMainWindow()
    if (-not $p.WaitForExit(20000)) { $p.Kill(); throw "Окно не закрылось" }
}

# «GitHub»: те же адреса, что у страницы релизов.
$site = Join-Path $env:RUNNER_TEMP "releases"
New-Item -ItemType Directory -Force "$site/latest/download", "$site/download/v$new" | Out-Null
Copy-Item "$NewSetup/update.txt" "$site/latest/download/"
Copy-Item "$NewSetup/$file" "$site/download/v$new/"
$requests = Join-Path $env:RUNNER_TEMP "requests.txt"
$server = Start-Process python -ArgumentList "-m http.server 8765 --bind 127.0.0.1 --directory `"$site`"" `
    -RedirectStandardError $requests -RedirectStandardOutput "$requests.out" -PassThru
function Get-Requests { @(Get-Content $requests -ErrorAction SilentlyContinue | Select-String '"GET ').Count }

try {
    Wait-For "сервер отвечает" 30 { try { $null = Invoke-WebRequest "http://127.0.0.1:8765/latest/download/update.txt"; $true } catch { $false } }
    $seen = Get-Requests

    # Без установки: в сеть не ходит.
    $p = Start-App "$OldPackage\DiskCity.exe"
    Start-Sleep 10
    Close-App $p
    Assert ((Get-Requests) -eq $seen) "версия без установки не ходит в сеть"
    Assert ((Get-Menus) -eq 0) "версия без установки не трогает меню Проводника"

    Install $OldSetup
    Assert ((Get-Installed) -eq "0.0.1") "старая версия установлена"
    Assert (Test-Path "$([Environment]::GetFolderPath('Programs'))\DiskCity.lnk") "ярлык в меню Пуск"

    # Настройка выключена: в сеть не ходит.
    "auto_update=0`n" | Set-Content -NoNewline "$data\settings.txt"
    $p = Start-App
    Start-Sleep 10
    Close-App $p
    Assert ((Get-Requests) -eq $seen) "с выключенной настройкой не ходит в сеть"
    Assert ((Get-Menus) -eq 3) "пункт в меню Проводника есть"
    $command = (Get-Item "$($menus[1])\command").GetValue("")
    Assert ($command -eq "`"$app\DiskCity.exe`" `"%V\.`"") "команда меню: $command"
    "auto_update=0`nexplorer_menu=0`n" | Set-Content -NoNewline "$data\settings.txt"
    $p = Start-App
    Start-Sleep 5
    Close-App $p
    Assert ((Get-Menus) -eq 0) "с выключенной настройкой пункта в меню нет"
    Remove-Item "$data\settings.txt"

    # Файл не совпал с описанием: не ставится.
    $good = Get-Content "$site/latest/download/update.txt" -Raw
    $good -replace 'sha256=.*', "sha256=$('0' * 64)" | Set-Content -NoNewline "$site/latest/download/update.txt"
    $p = Start-App
    Wait-For "испорченный файл отвергнут" 60 { (Get-Log) -match "update: файл не совпал" }
    Close-App $p
    Start-Sleep 3
    Assert ((Get-Installed) -eq "0.0.1") "испорченный файл не установлен"
    Assert (-not (Get-ChildItem "$data\update" -Include *.exe, *.part -Recurse)) "испорченный файл стёрт"
    $good | Set-Content -NoNewline "$site/latest/download/update.txt"

    # Главное: скачать, закрыть окно, получить новую версию.
    $p = Start-App
    Wait-For "обновление скачано" 90 { (Get-Log) -match "update: ready $([regex]::Escape($new))" }
    Start-Sleep 3
    try { Save-Screen "$Shots/update-ready.png" } catch { Write-Warning "Снимок не вышел: $_" }
    Close-App $p
    Wait-For "после закрытия стоит $new" 90 { (Get-Installed) -eq $new }
    Wait-For "установщик завершился" 60 { -not (Get-Process "DiskCity-$new-setup*" -ErrorAction SilentlyContinue) }
    foreach ($f in Get-ChildItem $NewPackage -File) {
        if ($f.Name -eq "bench-no-vsync.cmd") { continue }
        if ((Get-FileHash $f).Hash -ne (Get-FileHash "$app\$($f.Name)").Hash) { throw "Файл не обновился: $($f.Name)" }
    }
    Write-Host "ok   все файлы новые"
    Assert (-not (Get-Process DiskCity -ErrorAction SilentlyContinue)) "после тихого обновления окно само не открывается"

    # «Обновить сейчас»: установщик ждёт закрытия и открывает программу снова.
    Install $OldSetup
    $p = Start-App
    Wait-For "окно открыто" 30 { $p.Refresh(); $p.MainWindowHandle -ne 0 }
    $s = Start-Process "$NewSetup/$file" -ArgumentList "/SILENT /SUPPRESSMSGBOXES /NORESTART /REOPEN=1" -PassThru
    Start-Sleep 5
    Assert ((Get-Installed) -eq "0.0.1") "пока программа открыта, файлы не меняются"
    Close-App $p
    Wait-For "программа открылась снова" 90 { Get-Process DiskCity -ErrorAction SilentlyContinue }
    Assert ((Get-Installed) -eq $new) "и она новая"
    Start-Sleep 8
    try { Save-Screen "$Shots/updated.png" } catch { Write-Warning "Снимок не вышел: $_" }
    Close-App (Get-Process DiskCity)
    Wait-For "установщик завершился" 30 { $s.HasExited }

    # Удаление не оставляет следов.
    $u = Start-Process "$app\unins000.exe" -ArgumentList "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART" -PassThru -Wait
    Wait-For "программа удалена" 30 { -not (Test-Path $app) -and -not (Test-Path $key) -and -not (Test-Path $data) -and (Get-Menus) -eq 0 }
} finally {
    Get-Process DiskCity -ErrorAction SilentlyContinue | Stop-Process -Force
    Stop-Process -Id $server.Id -ErrorAction SilentlyContinue
}
