# 复位 ESP32 并抓取 USB 原始字节（含二进制镜像帧）
param([int]$WaitSec = 8, [int]$CapSec = 10)

$out = "C:\Users\yyn\Desktop\电路板过热保护器\docs\evidence\app\usb-mirror-raw.bin"

$port = New-Object System.IO.Ports.SerialPort("COM8", 115200, "None", 8, "One")
$port.ReadTimeout = 200
$port.ReadBufferSize = 65536
$port.DtrEnable = $false
$port.RtsEnable = $true
Start-Sleep -Milliseconds 200
$port.Open()
Start-Sleep -Milliseconds 100
$port.RtsEnable = $false

Write-Host "复位完成，等待 MAG160 枚举 $WaitSec 秒 ..."
Start-Sleep -Seconds $WaitSec

Write-Host "开始抓取 $CapSec 秒 ..."
$ms = New-Object System.IO.MemoryStream
$buf = New-Object byte[] 8192
$end = (Get-Date).AddSeconds($CapSec)
while ((Get-Date) -lt $end) {
    try {
        $n = $port.Read($buf, 0, $buf.Length)
        if ($n -gt 0) { $ms.Write($buf, 0, $n) }
    } catch { }
}
$port.Close()

$bytes = $ms.ToArray()
[System.IO.File]::WriteAllBytes($out, $bytes)
Write-Host "抓到 $($bytes.Length) 字节 -> $out"
