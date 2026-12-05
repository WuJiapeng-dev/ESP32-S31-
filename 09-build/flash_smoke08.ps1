param(
    [string]$Port = "COM8",
    [int]$Seconds = 12
)
# 烧录冒烟固件并抓串口日志留证（模块 08 接板验证）
# 引脚（§17）：UART1 TX=IO38 / RX=IO13(10K 上拉)，由 board_pins.h 集中定义
$ErrorActionPreference = "Continue"
$ascii = "D:\esp\projects\thermal_guard\09-build\smoke-08"
Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass -Force
. "C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1" | Out-Null
$env:PYTHONUTF8 = "1"
Set-Location $ascii

Write-Host "[flash] $Port"
idf.py --preview -p $Port flash 2>&1 | Select-String -Pattern "Writing at|Hash of data|Leaving|Hard resetting|error|Error|FAILED" | Select-Object -Last 15

Write-Host "[log] capture ${Seconds}s"
$sp = New-Object System.IO.Ports.SerialPort($Port, 115200, "None", 8, "One")
$sp.ReadTimeout = 200
$sp.DtrEnable = $false
$sp.RtsEnable = $false
$sp.Open()
Start-Sleep -Milliseconds 200
# 复位：DTR=EN 下拉
$sp.DtrEnable = $true
Start-Sleep -Milliseconds 150
$sp.DtrEnable = $false
Start-Sleep -Milliseconds 100

$sb = New-Object System.Text.StringBuilder
$sw = [Diagnostics.Stopwatch]::StartNew()
$buf = ""
while ($sw.Elapsed.TotalSeconds -lt $Seconds) {
    try { $buf += $sp.ReadExisting() } catch { }
    while ($buf -match "`n") {
        $idx = $buf.IndexOf("`n")
        $line = $buf.Substring(0, $idx).TrimEnd("`r")
        $buf = $buf.Substring($idx + 1)
        if ($line -ne "") { [void]$sb.AppendLine($line) }
    }
    Start-Sleep -Milliseconds 50
}
$sp.Close()
$txt = $sb.ToString()
Write-Host "===== SERIAL LOG ====="
Write-Host $txt
$outDir = "C:\Users\yyn\Desktop\电路板过热保护器\docs\evidence\08"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$f = Join-Path $outDir "s31-link-smoke-$stamp.log"
$txt | Out-File -FilePath $f -Encoding utf8
Write-Host "saved: $f"
