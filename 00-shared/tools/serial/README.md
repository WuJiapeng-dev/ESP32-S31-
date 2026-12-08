# 串口观测工具（00-shared/tools/serial）

| 工具 | 用途 |
| --- | --- |
| log-esp32.bat [COMx] | ESP32-S31 全量串口日志（tee 到 logs/esp32-*.log） |
| log-stm32.bat [COMx] | STM32F103 全量串口日志（tee 到 logs/stm32-*.log） |
| log-voice.bat [COMx] [simCmdId] | **语音链路观测**：只看对话输出标签 + 出站字节 hex + 每轮总结 |
| serial_log.py | 上述全量 bat 的后端 |
| voice_probe.py | log-voice.bat 的后端 |

## log-voice.bat 看什么

过滤并美化以下标签（主机固件按 04 提示词约定打印）：

- `[RECOG]` 命令词命中（含 sim 注入）→ `[CMD] id=n` 开启一轮
- `[CONFIRM]` 二次确认状态（pending_confirm / 超时）
- `[TTS]` 播报文本
- `[I2S-TX] n=<字节>` 功放路径出站字节数（累加进本轮总结）
- `[LINK-TX] hex=<...>` 发往 F103 的帧，按 16 字节/行 hex dump，另存 logs/voice-*.hex
- `[TURN-END]` 收尾，打印一轮总结：cmd / confirm / i2s 字节 / link 帧数与字节 / 耗时 / TTS 文本

`--all`（voice_probe.py 参数）看全量行；默认只过滤语音标签。

## 麦克风未到货期间（BOARD_MIC_PRESENT=0）

- 真麦采集路径（ES8389 ADC → I2S RX → MultiNet）代码照写照编译，仅运行时不启用。
- 串口控制台输入 `sim <cmdId>`（1–13）注入命令词，走与真麦命中完全相同的队列与状态机。
- 用 `log-voice.bat COM5 7` 一条命令同时开观测 + 注入 cmd7，即可在无麦情况下跑完整对话链并看到输出字节。
- 麦克风到货插好后置 `BOARD_MIC_PRESENT=1`，sim 注入保留作调试口，业务代码不改。

## 依赖

`python -m pip install pyserial`。bat 仅 ASCII 参数；中文日志由 python 侧 UTF-8 输出。

---

## 编码与 Python 输出（2026-12-08 更新）

- 本目录 3 个 `.bat` 已统一 **UTF-8（无 BOM）+ CRLF + `chcp 65001`**（原为 GBK + chcp 936）。
- 三个脚本都注入了：
  ```
  set PYTHONUTF8=1
  set PYTHONIOENCODING=utf-8
  ```
  原因：控制台切到 65001 后，Python 3 在 Windows 仍按 ANSI(GBK) 写 stdout，
  中文会被控制台按 UTF-8 误解 → 乱码（实测"通信端口 (COM1)"显示为乱码，已修）。
- 解释器探测顺序不变：`SERIAL_PYTHON` > ESP-IDF venv > PATH 中能 `import serial` 的 python。

## 输出格式（本版）

- ESP32 日志里现在每秒会出现两行统计（不再刷原始 PCM）：
  ```
  I AUDIO: [MIC] 1s bytes=16000 rms0=... rms1=... peak0=... peak1=... err=0
  I APP: [THERMAL] state=... frames=... t_max=... dropped=... fps=... stream=...
         raw[min= max= p995=] outlier=N disc=N reconn=N
  ```
- 麦克风声道是**交叉**的：`ch0 = codec MIC1 = board MIC2`，`ch1 = codec MIC2 = board MIC1`。
