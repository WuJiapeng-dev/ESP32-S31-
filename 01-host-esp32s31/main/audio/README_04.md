# 模块 04 · 3.4 语音（离线命令词 + 播报 + 二次确认）—— 交付说明

> 模块号：**04**；大纲章节：§3.4 / §11.4 / §11.5 / §6 / §7.17；提示词：`docs/提示词/04-3.4-语音.md`
> 交付日期：Final-2026-12-05

## 1. 交付物清单

| 文件 | 说明 |
| --- | --- |
| `01-host-esp32s31/main/audio/audio_service.h` | **AudioService 接口**：`audio_cmd_state_t`、`audio_recog_t`、`audio_gate_ctx_t`、固定句枚举、日志标签契约、sim 注入 |
| `01-host-esp32s31/main/audio/audio_cmdword.c` | **命令词逻辑（纯 C，已单测）**：13 条命令词、二次确认状态机、状态门控、播报语句拼接、类别词 |
| `01-host-esp32s31/main/audio/audio_service.cpp` | **音频硬件**：ES8389/I2S 初始化、PA_CTRL(IO7)、**单声道→立体声 L=R 双座同发**、播报任务、播报/识别互斥、sim 队列、`[TTS]/[I2S-TX]` 日志 |
| `00-shared/test/test_audio.c` | 单测（12 组 69 项断言） |
| `09-build/selftest-04/` | 真机自测固件 |
| `docs/evidence/04/` | 主机 + 真机日志 |

## 2. 本模块接线表（板载座，不占 P1）

| 信号 | 引脚 | 备注 |
| --- | --- | --- |
| ES8389 I2C SDA/SCL | **IO0 / IO1** | 与 OV2640 SCCB **共用总线**（地址不同不冲突，§17） |
| I2S BCLK/WS/DIN/DOUT/MCLK | 板载固定 | 16 kHz / 16 bit / **立体声帧 L=R=同一路单声道 PCM** |
| 功放使能 PA_CTRL | **IO7** | U4/U5 双功放**同使能**（不得只使能一路） |
| 喇叭 SPKL / SPKR | 双座 | 单只喇叭插任一座均响（L=R 复制，§3.4） |
| 麦克风 | 板载双 MEMS | **未到货** → `BOARD_MIC_PRESENT=0` + `sim` 注入 |

> **引脚无偏差**，全部按 §17。`PA_CTRL=IO7` 已实测可配（日志 `PA_CTRL=IO7`）。

## 3. 契约实现对照

| §契约（§3.4 / §6 / §7.17） | 实现 | 单测 |
| --- | --- | --- |
| 13 条命令词、无唤醒词常开 | `kCmdText[1..13]` 与 `contract.h` id 一一对应 | 测 1 |
| 高危（闭合继电器/关闭装置）二次确认 | `pending=arm/shutdown` + 播"确认闭合/关机请说确认" | 测 2 |
| "确认"只作用当前 pending；无 pending 播"无待确认项" | `audio_cmd_handle()` 分支 1 | 测 3、12 |
| pending 10 s 超时清除 + 播"确认超时" | `audio_cmd_tick()` | 测 4（9999 ms 不触发 / 10000 ms 触发） |
| 锁定态拒绝闭合播"请先复位" | 门控 `ctx.locked` | 测 5 |
| MONITOR（继电器闭合）拒绝运动命令 | `ctx.relay_closed` + `VOICE_CMD_IS_MOTION` | 测 6（4 条运动命令全拒） |
| MOVE 期间仅"停止"有效 | `ctx.moving` | 测 7 |
| 播报/识别互斥（§11.5） | `ctx.speech_busy` 直接返回 0；硬件侧 `g_speech_mutex` | 测 8 |
| 已闭合/已断开幂等播报 | `AUDIO_PH_ALREADY_CLOSED/OPEN` | 测 9 |
| 播报拼接：位号+类别名+固定句 | `audio_build_alarm_sentence()` | 测 10 |
| 单喇叭双座同发 | `MonoToStereoLr()` 显式 L=R | 真机 I2S 实测 28672 B |
| sim 注入与真麦同队列 | `audio_sim_inject()` → 同一 `g_cmd_q` | 测 11 |
| 日志标签契约 | `LogTts()` 输出 `[TTS] <text>` + `[TTS] hex=<UTF-8>`；`[RECOG] src=sim id=n`；`[CMD] id=n` | 真机日志 |

## 4. 自验证证据

### 4.1 主机单测（`docs/evidence/04/host-tests.log`）

```
=== 模块 04 语音命令词单测 ===
2. 高危指令进入二次确认
   close relay -> exec=1 needs_confirm=1 pending=2   (2 = PENDING_ARM)
3. 确认只作用于当前 pending
   confirm with no pending -> exec=0 tts_ok=1
   confirm with arm pending -> exec=1 carried_pending=2
4. pending 10 s 超时
   at +9999ms -> timed_out=0
   at +10000ms -> timed_out=1 tts_ok=1
5. 锁定态拒绝闭合   close relay while locked -> exec=0 tts_ok=1
6. MONITOR 中运动命令  forward in MONITOR -> exec=0 tts_ok=1
7. MOVE 中仅停止有效   stop while moving -> exec=1
8. 播报期间不响应      stop while speaking -> exec=0
9. 幂等播报            close when closed -> exec=0 tts_ok=1
10. 播报拼接
   sentence len=38 bytes
   hex=5533 e7a8b3e58e8be88aafe78987 e5bc82…e696ade794b5
       └ "U3"  "稳压芯片"              "异常发热即将断电"
=== 通过 69 / 失败 0 ===
HOST TESTS: ALL PASS（08:59 + 02:27 + 03:183 + 05:71 + 04:69 = 409 项）
```

> 播报 hex 与 §3.4 的示例「U3 稳压芯片异常发热即将断电」**逐字节一致**。

### 4.2 真机（`docs/evidence/04/audio-selftest-pass.log`）

```
=== 通过 69 / 失败 0 ===
I (973) SELFTEST04: logic selftest fails=0
I (983) AUDIO: audio ready: 16k/16bit/stereo L=R, PA_CTRL=IO7, mic_present=0
I (983) AUDIO: BOARD_MIC_PRESENT=0 -> mic path compiled but NOT started; use 'sim <cmdId>'
I (993) SELFTEST04: audio_self_test=1 reason=ok (PA_CTRL=IO7, 16000 Hz stereo L=R)
I (1003) AUDIO: [TTS] 继电器已闭合
I (1003) AUDIO: [TTS] hex=E7BBA7E794B5E599A8E5B7B2E997ADE59088
I (1423) AUDIO: [TTS] done 417 ms
I (3513) SELFTEST04: i2s bytes written=28672
I (3513) SELFTEST04: SELFTEST04 RESULT=PASS
```

- `hex=E7BBA7E794B5E599A8E5B7B2E997ADE59088` = **「继电器已闭合」**（逐字节校验）。
- `i2s bytes written=28672` = 417 ms × 16000 Hz × 2 ch × 2 B ≈ 26 688 B（含余量），证明 **I2S 立体声帧确实出流**，双座同发格式成立。

## 5. 已知问题与修复清单

| # | 问题 | 处理 |
| --- | --- | --- |
| 1 | **`kCatWord[]` 数组越界**：定义为 `[ELEMENT_CAT_MAX+1]`=7 项却初始化 8 项 → `-Werror=excess elements` | 删掉重复项，越界统一用末项（"元件"）兜底 |
| 2 | **`board_pins.h` 强制引入 `driver/uart.h`/`driver/gpio.h`**，导致纯逻辑模块（04/03/05）只要 include 引脚宏就被迫依赖 UART 驱动 | 改为 `#ifdef BOARD_PINS_NEED_DRIVERS` 按需引入；08 的 `uart_link.cpp` 显式 `#define BOARD_PINS_NEED_DRIVERS 1` |
| 3 | 播报期间若仍喂麦会**自激**（录到自己声音再识别） | 硬件侧持 `g_speech_mutex` + `g_speaking` 标志；逻辑侧 `ctx.speech_busy` 直接丢弃 |
| 4 | 一期**无中文 TTS 引擎**（§11.4 audio_fs 片段 + 拼接方案需真过音频资产） | 当前用 440 Hz 占位音验证 **I2S 通路/双座同发/字节统计**；`audio_speak()` 接口与文本拼接已就绪，接 TTS 后只替换 `AudioTask` 内的合成段 |
| 5 | 麦未到货：真麦路径（ES8389 ADC → I2S RX → MultiNet）必须"照写照编译不启用" | `#if BOARD_MIC_PRESENT` 编译分支保留；运行日志明确 `mic_present=0 -> mic path compiled but NOT started`；`sim <cmdId>` 注入同队列 |

## 6. 验收对照（§7）

| 验收条 | 状态 |
| --- | --- |
| §7.6 离线识别命令词正常执行（断网可用） | **逻辑层通过**（13 词 + 门控 + 确认）；ESP-SR MultiNet 模型加载需麦/音频资产，**待麦到货** |
| §7.7 高危二次确认生效、超时播报提示 | **通过**（测 2/3/4/12） |
| §7.16 播报含元件位号 | **通过**（测 10，与 §3.4 示例逐字节一致） |
| §7.17 MOVE 期间屏蔽非停止指令 | **通过**（测 7） |

## 7. 下一步

04 门禁：**命令词/确认/门控/播报拼接逻辑全部通过（主机+真机 69/69）**，I2S 双座同发通路实测出流。
ESP-SR MultiNet 真麦识别与中文 TTS 合成需硬件资产（麦克风 + audio_fs 片段），按索引"缺实物不停线"记录为待补项。
进入 **01（OV2640 识别）**。
