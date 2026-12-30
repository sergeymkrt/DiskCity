# Запускает упакованную программу так, как её запустит человек: из папки с
# кириллицей и пробелом, без путей к Visual Studio. Снимает экран.
param(
    [Parameter(Mandatory)][string]$Package,
    [Parameter(Mandatory)][string]$Shots
)
$ErrorActionPreference = "Stop"
$dir = Join-Path $env:RUNNER_TEMP "Проверка города"
Remove-Item -Recurse -Force $dir -ErrorAction SilentlyContinue
Copy-Item -Recurse $Package $dir
New-Item -ItemType Directory -Force $Shots | Out-Null
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
$log = "$env:LOCALAPPDATA\DiskCity\log.txt"

function Save-Screen([string]$path) {
    Add-Type -AssemblyName System.Windows.Forms, System.Drawing
    $b = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $bmp = New-Object System.Drawing.Bitmap $b.Width, $b.Height
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($b.Location, [System.Drawing.Point]::Empty, $b.Size)
    $bmp.Save($path)
    # Уменьшенная копия прямо в журнал: его можно прочитать и без артефакта.
    $small = New-Object System.Drawing.Bitmap $bmp, ([int]($b.Width * 0.75)), ([int]($b.Height * 0.75))
    $ms = New-Object System.IO.MemoryStream
    $small.Save($ms, [System.Drawing.Imaging.ImageFormat]::Jpeg)
    Write-Host "SHOT $(Split-Path $path -Leaf) $([Convert]::ToBase64String($ms.ToArray()))"
}

function Test-City([string]$name, [string]$what) {
    Remove-Item $log -ErrorAction SilentlyContinue
    $p = Start-Process "$dir\DiskCity.exe" -ArgumentList "$what --smoke 10" -PassThru
    $null = $p.Handle # без этого ExitCode останется пустым
    # Ждём, пока город появится: замеры кадров пишутся в журнал.
    $until = (Get-Date).AddMinutes(4)
    while (-not $p.HasExited -and (Get-Date) -lt $until -and
           -not ((Test-Path $log) -and (Get-Content $log -ErrorAction SilentlyContinue | Out-String) -match "fps")) { Start-Sleep 1 }
    Start-Sleep 4
    try { Save-Screen "$Shots/city-$name.png" } catch { Write-Warning "Снимок не вышел: $_" }
    if (-not $p.WaitForExit(40000)) {
        $p.Refresh()
        Write-Host "Окно: '$($p.MainWindowTitle)', процессор $($p.TotalProcessorTime.TotalSeconds) с"
        Write-Host "Модули: $(($p.Modules | ForEach-Object ModuleName) -join ', ')"
        foreach ($t in $p.Threads) { Write-Host "Поток $($t.Id): $($t.ThreadState) $($t.WaitReason) $($t.TotalProcessorTime.TotalSeconds) с" }
        $p.Kill()
        $p.WaitForExit()
        Write-Host "Журнал есть: $(Test-Path $log)"
        Get-Content $log -ErrorAction SilentlyContinue
        throw "DiskCity завис: $name"
    }
    Write-Host "== $name, код выхода $($p.ExitCode)"
    Get-Content $log -ErrorAction SilentlyContinue
    Copy-Item $log "$Shots/log-$name.txt" -ErrorAction SilentlyContinue
    if ($p.ExitCode -ne 0) { throw "DiskCity завершился с кодом $($p.ExitCode): $name" }
}

# Начальный экран: список дисков. Город не нужен, поэтому закрываем сами.
$start = Start-Process "$dir\DiskCity.exe" -PassThru
Start-Sleep 8
try { Save-Screen "$Shots/start.png" } catch { Write-Warning "Снимок не вышел: $_" }
if ($start.HasExited) { Get-Content $log; throw "Начальный экран закрылся сам" }
$start.Kill()
$start.WaitForExit()

Test-City "million" "--demo 1000000"
Test-City "program-files" "`"$env:ProgramFiles`""

# Сканер на настоящей большой папке и сверка с robocopy. Весь диск C: здесь не
# берём: первое чтение на медленном диске сервера занимает 5-7 минут.
function Invoke-Scan([string]$path, [string]$name) {
    $text = & "$dir\DiskCityScan.exe" $path --out "$Shots\$name.html" | Out-String
    if ($LASTEXITCODE) { Write-Host $text; throw "Сканер завершился с кодом $LASTEXITCODE" }
    Write-Host ($text -replace "[^\n]*\r(?!\n)", "")
    if ($text -notmatch '\((\d+) байт\), файлов: (\d+)') { throw "Не нашёл итог сканера" }
    return [int64]$matches[1], [int64]$matches[2]
}
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$Shots = (Resolve-Path $Shots).Path
$target = $env:ProgramFiles
$ours = Invoke-Scan $target "plan-program-files"
$robo = robocopy $target "$env:RUNNER_TEMP\none" /L /E /XJ /BYTES /NFL /NDL /NJH /R:0 /W:0 | Out-String
$global:LASTEXITCODE = 0
Write-Host $robo
$rows = [regex]::Matches($robo, '(?m)^\s*\S+\s*:\s+(\d+)(?:\s+\d+){5}\s*$')
$files = [int64]$rows[1].Groups[1].Value
$bytes = [int64]$rows[2].Groups[1].Value
Write-Host "Сканер: $($ours[1]) файлов, $($ours[0]) байт. robocopy: $files файлов, $bytes байт."
if ([math]::Abs($ours[1] - $files) -gt $files * 0.001) { throw "Число файлов расходится с robocopy" }
if ([math]::Abs($ours[0] - $bytes) -gt $bytes * 0.01) { throw "Размер расходится с robocopy" }
