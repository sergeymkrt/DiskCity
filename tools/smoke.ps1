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

foreach ($count in 10000, 100000) {
    $p = Start-Process "$dir\DiskCity.exe" -ArgumentList "--smoke 15 --cubes $count" -PassThru
    $null = $p.Handle # без этого ExitCode останется пустым
    Start-Sleep 10
    try { Save-Screen "$Shots/cubes-$count.png" } catch { Write-Warning "Снимок не вышел: $_" }
    if (-not $p.WaitForExit(30000)) {
        $p.Refresh()
        Write-Host "Окно: '$($p.MainWindowTitle)', процессор $($p.TotalProcessorTime.TotalSeconds) с"
        Write-Host "Модули: $(($p.Modules | ForEach-Object ModuleName) -join ', ')"
        foreach ($t in $p.Threads) { Write-Host "Поток $($t.Id): $($t.ThreadState) $($t.WaitReason) $($t.TotalProcessorTime.TotalSeconds) с" }
        $p.Kill()
        $p.WaitForExit()
        Write-Host "Журнал есть: $(Test-Path $log)"
        Get-Content $log -ErrorAction SilentlyContinue
        throw "DiskCity завис на $count кубах"
    }
    Write-Host "== $count кубов, код выхода $($p.ExitCode)"
    Get-Content $log -ErrorAction SilentlyContinue
    Copy-Item $log "$Shots/log-$count.txt" -ErrorAction SilentlyContinue
    if ($p.ExitCode -ne 0) { throw "DiskCity завершился с кодом $($p.ExitCode)" }
}
