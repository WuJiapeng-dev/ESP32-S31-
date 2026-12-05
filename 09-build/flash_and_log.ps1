param(
    [string]$Target = "selftest-02",
    [string]$Port = "COM8",
    [string]$EvidenceName = "selftest-02",
    [int]$Seconds = 15
)
# Flash a 09-build target and capture serial log as evidence.
# Builds happen in D:\esp\projects\thermal_guard (ASCII path, see build_module.ps1).
$ErrorActionPreference = "Continue"
$ascii = "D:\esp\projects\thermal_guard\09-build\$Target"
# NOTE: this script file is UTF-8; when run via pwsh -Command the literal path can be
# mis-decoded, so derive the project root from the script location instead.
$repoRoot = Split-Path -Parent $PSScriptRoot
$outDir = Join-Path $repoRoot "docs\evidence"

Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass -Force
. "C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1" | Out-Null
$env:PYTHONUTF8 = "1"
Set-Location $ascii

Write-Host "[flash] $Target -> $Port"
idf.py --preview -p $Port flash 2>&1 | Select-String -Pattern "Hash of data verified|Hard resetting|error|FAILED" | Select-Object -Last 6

Write-Host "[log] capture ${Seconds}s"
$sp = New-Object System.IO.Ports.SerialPort($Port, 115200, "None", 8, "One")
$sp.ReadTimeout = 200
$sp.DtrEnable = $false
$sp.RtsEnable = $false
$sp.Open()
Start-Sleep -Milliseconds 200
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

$sub = Join-Path $outDir ($EvidenceName.Split('-')[0])
New-Item -ItemType Directory -Force -Path $sub | Out-Null
$stamp = Get-Date -Format "yyyyMMdd-HHmmss"
$f = Join-Path $sub "$EvidenceName-$stamp.log"
[IO.File]::WriteAllText($f, $txt, [Text.UTF8Encoding]::new($false))
Write-Host "saved: $f"
