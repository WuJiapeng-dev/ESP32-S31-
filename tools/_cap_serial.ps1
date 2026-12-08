# 采集串口 N 秒并统计（不烧录）
param([int]$Seconds = 100)

. "C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1" | Out-Null
$log = Join-Path $env:TEMP "cap_serial.txt"
Remove-Item $log -ErrorAction SilentlyContinue

$port = New-Object System.IO.Ports.SerialPort("COM8", 115200, "None", 8, "One")
$port.ReadTimeout = 500
$port.DtrEnable = $false; $port.RtsEnable = $false
$port.Open()
# 复位一次，确保从头抓
$port.DtrEnable = $true; $port.RtsEnable = $true; Start-Sleep -Milliseconds 120
$port.DtrEnable = $false; $port.RtsEnable = $false

$sw = [System.Diagnostics.Stopwatch]::StartNew()
$sb = New-Object System.Text.StringBuilder
while ($sw.Elapsed.TotalSeconds -lt $Seconds) {
    try { [void]$sb.AppendLine($port.ReadLine()) } catch { }
}
$port.Close()
[System.IO.File]::WriteAllText($log, $sb.ToString(), [System.Text.UTF8Encoding]::new($false))

$lines = $sb.ToString() -split "`r?`n"
function C($p) { return ($lines | Where-Object { $_ -match $p }).Count }

Write-Host "captured -> $log   lines=$($lines.Count)"
Write-Host ""
Write-Host "=== counters ==="
Write-Host ("  app compile time  : {0}" -f (($lines | Select-String -Pattern 'app_init: Compile time') | ForEach-Object { $_.Line.Trim() }))
Write-Host ("  new-format BEGIN  : {0}" -f (C '\(BEGIN'))
Write-Host ("  link fault old    : {0}" -f (C 'link fault \(>'))
Write-Host ("  device gone       : {0}" -f (C 'MAG160 device gone'))
Write-Host ("  reconnected       : {0}" -f (C 'MAG160 reconnected'))
Write-Host ("  waiting for MAG   : {0}" -f (C 'waiting for MAG160'))
Write-Host ("  new USB device    : {0}" -f (C 'new USB device'))
Write-Host ("  MAG160 connected  : {0}" -f (C 'MAG160Core connected'))
Write-Host ("  image stream      : {0}" -f (C 'image stream started'))
Write-Host ("  TONE              : {0}" -f (C '\[TONE\]'))
Write-Host ("  CUT               : {0}" -f (C 'CUT:'))
Write-Host ("  ESP-ROM(reboot)   : {0}" -f (C 'ESP-ROM'))
Write-Host ("  Guru/panic        : {0}" -f (C 'Guru|panic'))
Write-Host ""
Write-Host "=== thermal lines (first/last) ==="
$t = $lines | Where-Object { $_ -match '\[THERMAL\]' }
$t | Select-Object -First 1 | ForEach-Object { Write-Host "  $_" }
$t | Select-Object -Last 1  | ForEach-Object { Write-Host "  $_" }
Write-Host ""
Write-Host "=== mic lines (first/last) ==="
$m = $lines | Where-Object { $_ -match '\[MIC\]' }
$m | Select-Object -First 1 | ForEach-Object { Write-Host "  $_" }
$m | Select-Object -Last 1  | ForEach-Object { Write-Host "  $_" }
Write-Host ""
Write-Host "=== key events ==="
$lines | Where-Object { $_ -match 'device gone|reconnected|link fault|link restored|waiting for MAG|MAG160Core connected|image stream|boot FFC' } |
    Select-Object -First 15 | ForEach-Object { Write-Host "  $_" }
