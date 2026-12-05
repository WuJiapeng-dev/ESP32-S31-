param(
    [string]$OutDir = "_build_check/f103"
)
$ErrorActionPreference = "Stop"

$repo = Split-Path -Parent $PSScriptRoot
$armcc = "D:\Keil_v5\ARM\ARMCC\bin\armcc.exe"
$dfp = "D:\Keil_v5\ARM\PACK\Keil\STM32F1xx_DFP\2.2.0\Device"
$cmsis = "D:\Keil_v5\ARM\PACK\ARM\CMSIS\5.0.1\CMSIS\Include"

$out = Join-Path $repo $OutDir
New-Item -ItemType Directory -Force -Path $out | Out-Null
Set-Location $out

$incs = @(
    "-I$repo\00-shared\include",
    "-I$repo\02-slave-stm32f103\User",
    "-I$repo\02-slave-stm32f103\User\link",
    "-I$dfp\Include",
    "-I$dfp\StdPeriph_Driver\inc",
    "-I$cmsis"
)

$defines = @(
    "-DSTM32F10X_MD",
    "-DUSE_STDPERIPH_DRIVER",
    "-DHSE_VALUE=8000000"
)

$sources = @(
    "$repo\00-shared\src\link_proto.c",
    "$repo\00-shared\src\contract.c",
    "$repo\02-slave-stm32f103\User\link\link.c",
    "$repo\02-slave-stm32f103\User\link\link_port.c"
)

$fail = 0
foreach ($s in $sources) {
    $name = Split-Path -Leaf $s
    $obj = [IO.Path]::ChangeExtension($name, ".o")
    Write-Host "[armcc] $name"
    $outLines = & $armcc --c99 -c -O2 --cpu Cortex-M3 --apcs=interwork @defines @incs $s -o $obj 2>&1
    $outLines | ForEach-Object { if ("$_" -match "Error|error") { Write-Host "  $_"; $script:fail++ } }
}
if ($fail -eq 0) { Write-Host "F103 module 08: 0 errors" } else { Write-Host "F103 module 08: $fail error line(s)" }
Get-ChildItem -Filter *.o | Select-Object Name,Length | Format-Table -AutoSize
exit $fail
