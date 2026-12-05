param(
    [string[]]$Tests = @("test_link_proto", "test_thermal_optics", "test_judge", "test_power_manager", "test_audio", "test_element_map")
)
# Host unit tests: compile 00-shared tests with native x86_64 clang (LLVM-MinGW) and run them.
# Usage: run_host_tests.ps1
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
    "-I$repo\01-host-esp32s31\main\boards\cb_v1_1"
)
$outDir = Join-Path $repo "_host_build"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

$commonSrcs = @(
    "$repo\00-shared\src\link_proto.c",
    "$repo\00-shared\src\contract.c"
)

$fail = 0
foreach ($t in $Tests) {
    $src = "$repo\00-shared\test\$t.c"
    if (-not (Test-Path $src)) { Write-Host "[skip] $t (not found)"; continue }
    $exe = Join-Path $outDir "$t.exe"

    $srcs = @($src) + $commonSrcs
    if ($t -eq "test_thermal_optics") { $srcs += "$repo\01-host-esp32s31\main\thermal\thermal_optics.c" }
    if ($t -eq "test_judge") { $srcs += "$repo\01-host-esp32s31\main\judge\judge.c" }
    if ($t -eq "test_power_manager") { $srcs += "$repo\01-host-esp32s31\main\protect\power_manager.c" }
    if ($t -eq "test_audio") {
        $srcs += "$repo\01-host-esp32s31\main\audio\audio_cmdword.c"
    }
    if ($t -eq "test_element_map") {
        $srcs += "$repo\01-host-esp32s31\main\recog\element_map.c"
    }

    Write-Host "[clang] $t"
    $out = & $clang -std=c11 -O1 -Wall -Wextra -Wno-unused-parameter @inc $srcs -o $exe -lm 2>&1
    if ($LASTEXITCODE -ne 0) {
        $out | Select-Object -First 30 | ForEach-Object { Write-Host "  $_" }
        Write-Host "[FAIL compile] $t"
        ++$fail
        continue
    }
    Write-Host "[run] $t"
    & $exe
    if ($LASTEXITCODE -ne 0) { Write-Host "[FAIL run] $t"; ++$fail }
}

if ($fail -eq 0) { Write-Host "HOST TESTS: ALL PASS" } else { Write-Host "HOST TESTS: $fail FAILED" }
exit $fail
