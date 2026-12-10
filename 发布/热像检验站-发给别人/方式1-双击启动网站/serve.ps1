# ============================================================
#  热像检验站 - 本地网站服务（不需要 Python）
#  用 PowerShell 自带能力启动一个静态文件服务
#  端口 8000，只监听本机 127.0.0.1
# ============================================================
$ErrorActionPreference = 'Stop'

$root = $PSScriptRoot
$port = 8000

if (-not (Test-Path (Join-Path $root 'index.html'))) {
    Write-Host "[ERROR] index.html not found in $root" -ForegroundColor Red
    Read-Host "Press Enter to exit"
    exit 1
}

function Get-Mime([string]$ext) {
    switch ($ext.ToLower()) {
        '.html' { 'text/html; charset=utf-8' }
        '.htm'  { 'text/html; charset=utf-8' }
        '.js'   { 'application/javascript; charset=utf-8' }
        '.css'  { 'text/css; charset=utf-8' }
        '.json' { 'application/json; charset=utf-8' }
        '.png'  { 'image/png' }
        '.jpg'  { 'image/jpeg' }
        '.jpeg' { 'image/jpeg' }
        '.gif'  { 'image/gif' }
        '.svg'  { 'image/svg+xml' }
        '.ico'  { 'image/x-icon' }
        default { 'application/octet-stream' }
    }
}

# 端口占用检查
$busy = $false
try {
    $probe = [System.Net.Sockets.TcpClient]::new()
    $probe.Connect('127.0.0.1', $port)
    $probe.Close()
    $busy = $true
} catch { $busy = $false }

if ($busy) {
    Write-Host ""
    Write-Host "  Port $port is already in use - a server may already be running." -ForegroundColor Yellow
    Write-Host "  Opening the page directly..." -ForegroundColor Yellow
    Write-Host ""
    Start-Process "http://127.0.0.1:$port/index.html"
    Read-Host "Press Enter to close this window"
    exit 0
}

try {
    $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $port)
    $listener.Start()
} catch {
    Write-Host "[ERROR] Cannot start server on port ${port}: $($_.Exception.Message)" -ForegroundColor Red
    Read-Host "Press Enter to exit"
    exit 1
}

Write-Host ""
Write-Host "============================================" -ForegroundColor Cyan
Write-Host "  Web server started" -ForegroundColor Green
Write-Host "============================================" -ForegroundColor Cyan
Write-Host "  URL : http://127.0.0.1:$port/index.html"
Write-Host "  Dir : $root"
Write-Host ""
Write-Host "  Keep this window OPEN." -ForegroundColor Yellow
Write-Host "  Press Ctrl+C to stop." -ForegroundColor Yellow
Write-Host "============================================" -ForegroundColor Cyan
Write-Host ""

Start-Process "http://127.0.0.1:$port/index.html"

while ($true) {
    $client = $null
    try {
        $client = $listener.AcceptTcpClient()
        $stream = $client.GetStream()
        $stream.ReadTimeout = 3000

        $sb = New-Object System.Text.StringBuilder
        $buf = New-Object byte[] 4096
        $total = 0
        while ($total -lt 65536) {
            $n = $stream.Read($buf, 0, $buf.Length)
            if ($n -le 0) { break }
            [void]$sb.Append([System.Text.Encoding]::ASCII.GetString($buf, 0, $n))
            $total += $n
            if ($sb.ToString().Contains("`r`n`r`n")) { break }
        }

        $req = $sb.ToString()
        $lines = $req -split "`r`n"
        $first = if ($lines.Length -gt 0) { $lines[0] } else { '' }
        $parts = $first -split ' '
        $urlPath = if ($parts.Length -ge 2) { $parts[1] } else { '/' }

        $urlPath = $urlPath.Split('?')[0]
        $urlPath = $urlPath.TrimStart('/')
        if ([string]::IsNullOrWhiteSpace($urlPath)) { $urlPath = 'index.html' }
        $urlPath = [System.Uri]::UnescapeDataString($urlPath)
        $urlPath = $urlPath -replace '/', '\'

        $full = Join-Path $root $urlPath
        $full = [System.IO.Path]::GetFullPath($full)

        # 防目录穿越
        if (-not $full.StartsWith($root, [System.StringComparison]::OrdinalIgnoreCase)) {
            $body = [System.Text.Encoding]::UTF8.GetBytes('403 Forbidden')
            $hdr = "HTTP/1.1 403 Forbidden`r`nContent-Type: text/plain; charset=utf-8`r`nContent-Length: $($body.Length)`r`nConnection: close`r`n`r`n"
        } elseif (Test-Path $full -PathType Leaf) {
            $body = [System.IO.File]::ReadAllBytes($full)
            $mime = Get-Mime ([System.IO.Path]::GetExtension($full))
            $hdr = "HTTP/1.1 200 OK`r`nContent-Type: $mime`r`nContent-Length: $($body.Length)`r`nConnection: close`r`nCache-Control: no-store`r`n`r`n"
        } else {
            $body = [System.Text.Encoding]::UTF8.GetBytes("404 Not Found: $urlPath")
            $hdr = "HTTP/1.1 404 Not Found`r`nContent-Type: text/plain; charset=utf-8`r`nContent-Length: $($body.Length)`r`nConnection: close`r`n`r`n"
        }

        $hb = [System.Text.Encoding]::ASCII.GetBytes($hdr)
        $stream.Write($hb, 0, $hb.Length)
        $stream.Write($body, 0, $body.Length)
        $stream.Flush()
    } catch {
    } finally {
        if ($client -ne $null) { try { $client.Close() } catch {} }
    }
}