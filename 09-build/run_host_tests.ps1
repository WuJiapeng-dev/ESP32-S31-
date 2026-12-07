param(
    [string[]]$Tests = @()
)
# Host unit tests: compile 00-shared tests with native x86_64 clang (LLVM-MinGW) and run them.
#
# Usage:
#   run_host_tests.ps1                  # run all registered tests
#   run_host_tests.ps1 -Tests test_judge
#
# Source mapping is an explicit table (a PowerShell comma inside -eq builds an ARRAY and
# silently breaks the test, which bit us twice — keep it a hashtable).
$ErrorActionPreference = "Continue"

$pkg = (Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match 'LLVM-MinGW' } | Select-Object -First 1).FullName
if (-not $pkg) { throw "LLVM-MinGW not found; run: winget install MartinStorsjo.LLVM-MinGW.UCRT" }
$clang = (Get-ChildItem $pkg -Recurse -Filter "clang.exe" -File -ErrorAction SilentlyContinue |
          Select-Object -First 1).FullName
if (-not $clang) { throw "clang.exe not found in $pkg" }

$repo = Split-Path -Parent $PSScriptRoot
$inc = @(
    "-I$repo\00-shared\include",
    "-I$repo\01-host-esp32s31\main",
    "-I$repo\01-host-esp32s31\main\thermal",
    "-I$repo\01-host-esp32s31\main\link",
    "-I$repo\01-host-esp32s31\main\judge",
    "-I$repo\01-host-esp32s31\main\protect",
    "-I$repo\01-host-esp32s31\main\audio",
    "-I$repo\01-host-esp32s31\main\recog",
    "-I$repo\01-host-esp32s31\main\app",
    "-I$repo\01-host-esp32s31\tools\calib",
    "-I$repo\01-host-esp32s31\main\boards\cb_v1_1"
)
$outDir = Join-Path $repo "_host_build"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

$commonSrcs = @(
    "$repo\00-shared\src\link_proto.c",
    "$repo\00-shared\src\contract.c"
)

# test name -> extra production sources under test
$extra = @{
    "test_link_proto"     = @()
    "test_thermal_optics" = @("$repo\01-host-esp32s31\main\thermal\thermal_optics.c")
    "test_judge"          = @("$repo\01-host-esp32s31\main\judge\judge.c")
    "test_power_manager"  = @("$repo\01-host-esp32s31\main\protect\power_manager.c")
    "test_audio"          = @("$repo\01-host-esp32s31\main\audio\audio_cmdword.c")
    "test_element_map"    = @("$repo\01-host-esp32s31\main\recog\element_map.c")
    "test_app_state"      = @("$repo\01-host-esp32s31\main\app\app_state.c")
    "test_calibrate"      = @("$repo\01-host-esp32s31\tools\calib\calibrate.c")
    "test_arduino_core"   = @()
    "test_link_duplex"    = @()
}

if (-not $Tests -or $Tests.Count -eq 0) { $Tests = @($extra.Keys | Sort-Object) }

$fail = 0
$summary = @()
foreach ($t in $Tests) {
    $src = "$repo\00-shared\test\$t.c"
    if (-not (Test-Path $src)) { Write-Host "[skip] $t (not found)"; continue }
    if (-not $extra.ContainsKey($t)) { Write-Host "[skip] $t (no source mapping)"; continue }
    $exe = Join-Path $outDir "$t.exe"

    $srcs = @($src) + $commonSrcs + $extra[$t]
    Write-Host "[clang] $t"
    $out = & $clang -std=c11 -O1 -Wall -Wextra -Wno-unused-parameter @inc $srcs -o $exe -lm 2>&1
    if ($LASTEXITCODE -ne 0) {
        $out | Select-Object -First 25 | ForEach-Object { Write-Host "  $_" }
        Write-Host "[FAIL compile] $t"
        ++$fail
        $summary += "$t : COMPILE-FAIL"
        continue
    }
    Write-Host "[run] $t"
    $res = & $exe 2>&1 | Out-String
    $res.Trim() | ForEach-Object { Write-Output $_ }
    $line = ($res -split "`n" | Where-Object { $_ -match "(?i)pass|fail|\u901a\u8fc7" } | Select-Object -Last 1)
    $summary += "$t : $line"
    if ($LASTEXITCODE -ne 0) { Write-Host "[FAIL run] $t"; ++$fail }
}

Write-Host ""
Write-Host "===== SUMMARY ====="
$summary | ForEach-Object { Write-Host "  $_" }
if ($fail -eq 0) { Write-Host "HOST TESTS: ALL PASS" } else { Write-Host "HOST TESTS: $fail FAILED" }
exit $fail
