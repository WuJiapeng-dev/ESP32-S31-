param(
    [Parameter(Mandatory = $true)][string]$Target,
    [string]$Action = "build",
    [string]$AsciiRoot = "D:\esp\projects\thermal_guard"
)
$ErrorActionPreference = "Stop"

$repoRoot = Split-Path -Parent $PSScriptRoot
$src = Join-Path $repoRoot "09-build\$Target"
if (-not (Test-Path $src)) { throw "target not found: $src" }

$dst = Join-Path $AsciiRoot "09-build\$Target"
New-Item -ItemType Directory -Force -Path $dst | Out-Null

Write-Host "[sync] $src -> $dst"
$exclude = @("build", "sdkconfig", "sdkconfig.old")
Get-ChildItem -Path $src -Force | Where-Object { $exclude -notcontains $_.Name } | ForEach-Object {
    Copy-Item -Path $_.FullName -Destination $dst -Recurse -Force
}

foreach ($rel in @("00-shared", "01-host-esp32s31", "02-slave-stm32f103", "managed_components")) {
    $srcDir = Join-Path $repoRoot $rel
    if (-not (Test-Path $srcDir)) { continue }
    $dstDir = Join-Path $AsciiRoot $rel
    New-Item -ItemType Directory -Force -Path $dstDir | Out-Null
    robocopy $srcDir $dstDir /MIR /NFL /NDL /NJH /NJS /XD build managed_components .git /XF sdkconfig sdkconfig.old dependencies.lock | Out-Null
}

Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass -Force
. "C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1" | Out-Null
$env:IDF_PY_BUILD_JOBS = "3"
$env:IDF_COMPONENT_MANAGER = "0"
$env:PYTHONUTF8 = "1"
# IDF/esptool 会往 stderr 写无害提示，不能当成致命错误
$ErrorActionPreference = "Continue"

Push-Location $dst
try {
    if ($Action -eq "fullclean") {
        $ErrorActionPreference = "Continue"
        python -c "import shutil,os; shutil.rmtree('build',ignore_errors=True); [os.remove(f) for f in ('sdkconfig','sdkconfig.old') if os.path.exists(f)]"
        $code = 0
    } else {
        if (-not (Test-Path (Join-Path $dst "sdkconfig"))) {
            python -c "import shutil; shutil.rmtree('build', ignore_errors=True)"
            Write-Host "[build] set-target esp32s31"
            idf.py --preview set-target esp32s31 2>&1 | Out-Host
        }
        idf.py --preview build 2>&1 | Out-Host
        $code = $LASTEXITCODE
    }
} finally {
    Pop-Location
}
exit $code
