param(
    [string]$OutDir = "_build_check/f103"
)
# Full Keil AC5 (armcc+armlink) build of the F103 slave project:
#   00-shared contract + module 08 link + module 07 (display/motion/key/protect/timebase/main)
# + STM32F10x StdPeriph library + startup, linked against a 128 KB flash / 20 KB SRAM scatter file.
$ErrorActionPreference = "Continue"

$repo = Split-Path -Parent $PSScriptRoot
$armcc = "D:\Keil_v5\ARM\ARMCC\bin\armcc.exe"
$armasm = "D:\Keil_v5\ARM\ARMCC\bin\armasm.exe"
$armlink = "D:\Keil_v5\ARM\ARMCC\bin\armlink.exe"
$fromelf = "D:\Keil_v5\ARM\ARMCC\bin\fromelf.exe"
$dfp = "D:\Keil_v5\ARM\PACK\Keil\STM32F1xx_DFP\2.2.0\Device"
$cmsis = "D:\Keil_v5\ARM\PACK\ARM\CMSIS\5.0.1\CMSIS\Include"

$out = Join-Path $repo $OutDir
New-Item -ItemType Directory -Force -Path $out | Out-Null
Set-Location $out
Get-ChildItem -Filter "*.o" | Remove-Item -Force
Get-ChildItem -Filter "*.axf" | Remove-Item -Force

$incs = @(
    "-I$repo\00-shared\include",
    "-I$repo\02-slave-stm32f103\User",
    "-I$repo\02-slave-stm32f103\User\link",
    "-I$repo\02-slave-stm32f103\User\display",
    "-I$repo\02-slave-stm32f103\User\motion",
    "-I$repo\02-slave-stm32f103\User\key",
    "-I$repo\02-slave-stm32f103\User\protect",
    "-I$dfp\Include",
    "-I$dfp\StdPeriph_Driver\inc",
    "-I$cmsis"
)
$defines = @("-DSTM32F10X_MD", "-DUSE_STDPERIPH_DRIVER", "-DHSE_VALUE=8000000")

$u = "$repo\02-slave-stm32f103\User"
$ownSources = @(
    "$repo\00-shared\src\link_proto.c",
    "$repo\00-shared\src\contract.c",
    "$u\link\link.c",
    "$u\link\link_port.c",
    "$u\display\display.c",
    "$u\motion\motion.c",
    "$u\key\key.c",
    "$u\protect\protect.c",
    "$u\timebase.c",
    "$u\stm32f10x_it.c",
    "$u\main.c"
)
$splModules = @("misc", "stm32f10x_gpio", "stm32f10x_rcc", "stm32f10x_usart",
                "stm32f10x_dma", "stm32f10x_spi", "stm32f10x_tim", "stm32f10x_exti")
$splSources = $splModules | ForEach-Object { "$dfp\StdPeriph_Driver\src\$_.c" }
$splSources += "$dfp\Source\system_stm32f10x.c"

$errors = 0
$warnings = 0
$objs = @()

function Compile-One([string]$src) {
    $name = Split-Path -Leaf $src
    $obj = [IO.Path]::ChangeExtension($name, ".o")
    $lines = & $armcc --c99 -c -O2 --cpu Cortex-M3 --apcs=interwork -W @defines @incs $src -o $obj 2>&1
    $e = @($lines | Where-Object { "$_" -match "Error:" })
    $w = @($lines | Where-Object { "$_" -match "Warning:" })
    if ($e.Count -gt 0) {
        Write-Host "[FAIL] $name"
        $e | Select-Object -First 5 | ForEach-Object { Write-Host "   $_" }
        $script:errors += $e.Count
    } else {
        if ($w.Count -gt 0) {
            Write-Host "[warn] $name ($($w.Count))"
            $w | Select-Object -First 3 | ForEach-Object { Write-Host "   $_" }
        } else {
            Write-Host "[ok]   $name"
        }
        $script:warnings += $w.Count
    }
    if (Test-Path $obj) { $script:objs += (Join-Path $out $obj) }
}

Write-Host "=== project sources ==="
foreach ($s in $ownSources) { Compile-One $s }
Write-Host "=== StdPeriph library ==="
foreach ($s in $splSources) { Compile-One $s }

$startup = "$dfp\Source\ARM\startup_stm32f10x_md.s"
Write-Host "=== startup ==="
$null = & $armasm --cpu Cortex-M3 $startup -o startup_stm32f10x_md.o 2>&1
if ($LASTEXITCODE -ne 0) { Write-Host "[FAIL] startup"; $errors++ }
else { Write-Host "[ok]   startup_stm32f10x_md.s"; $objs += (Join-Path $out "startup_stm32f10x_md.o") }

Write-Host ""
if ($errors -eq 0) {
    Write-Host "=== link (scatter: 128K flash / 20K SRAM) ==="
    $elf = Join-Path $out "thermal_guard_f103.axf"
    $linkArgs = @($objs) + @("--cpu=Cortex-M3", "--entry=Reset_Handler",
                             "--scatter=$repo\02-slave-stm32f103\thermal_guard_f103.sct",
                             "--callgraph", "-o", $elf)
    $lr = & $armlink @linkArgs 2>&1
    $lr | Where-Object { "$_" -match "Error|Warning|Total RO|Total RW|Total ROM" } | ForEach-Object { Write-Host "  $_" }
    if ($LASTEXITCODE -ne 0) {
        $lr | Where-Object { "$_" -match "L64" } | Select-Object -First 5 | ForEach-Object { Write-Host "  $_" }
        $errors++
    } else {
        Write-Host "[ok]   linked"
        & $fromelf --text -z $elf 2>&1 | Where-Object { "$_" -match "Size|RW|RO|ZI" } | Select-Object -First 10 | ForEach-Object { Write-Host "  $_" }
    }
}

Write-Host ""
Write-Host ("F103 build: {0} error(s), {1} warning(s)" -f $errors, $warnings)
exit $(if ($errors -eq 0) { 0 } else { 1 })
