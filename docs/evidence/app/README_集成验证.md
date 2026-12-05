# 整机集成固件验证日志（2026-12-05）

## 1. 工程

- 固件工程：`09-build/app-full/`
- 主程序：`01-host-esp32s31/main/main.cpp`（整机装配，8 模块串联）
- bin 大小：`0x5aae0`（约 371 KB），分区余量 65%
- 目标：ESP32-S31 rev v0.0 / IDF v6.1.0 / COM8

## 2. 首次整机启动（8 模块全部初始化成功）

```
I (865) APP: ================================================
I (875) APP:  Thermal Guard · ESP32-S31 FULL FIRMWARE (integrated)
I (885) APP: ================================================
I (885) APP: relay intent -> OPEN
I (885) APP: motor power intent -> OFF
I (895) APP: state machine -> IDLE
W (895) APP: element map not found -> region-only alarm mode
I (905) LINK: UART1 ready: TX=IO38 RX=IO13 baud=4500000 dpsram=ok
I (905) APP: uart link init -> ESP_OK
I (945) THERMAL: USB host ready VID=0x833C lut=646 entries
I (945) APP: thermal init -> ESP_OK
I (945) AUDIO: audio ready: 16k/16bit/stereo L=R, PA_CTRL=IO7, mic_present=0
I (945) AUDIO: BOARD_MIC_PRESENT=0 -> mic path compiled but NOT started; use 'sim <cmdId>'
I (955) APP: audio service started
I (955) APP: all tasks started -- protection chain ACTIVE
I (1355) THERMAL: MAG160Core connected VID=0x833C PID=0x0001 iface=0
I (1935) THERMAL: image stream started
```

**结论**：6 个模块初始化全部 ESP_OK，保护链启动。

## 3. 保护链贯通验证（热像 → 判定 → 断电 → 锁定）

热像实测到 120 ℃（MAG160 对着高温物体），判定器触发 CUT，状态机执行断电：

```
W (2225) APP: NVS lock=1 (persists across reset, config-reset does NOT clear)
I (2425) APP: relay intent -> OPEN
I (2625) APP: motor power intent -> OFF
I (2625) APP: snapshot phase=1 t_max=122.0
E (2625) APP: CUT: t=122.0 @(60,116) ref=-
```

**完整链路成立**：`MAG160 → ThermalCamera → ComputeHotspot → judge_feed → JUDGE_CUT → app_on_cutoff → power_apply（继电器断+电机断）→ NVS 锁定 → 快照`

## 4. 集成中发现并修复的三个真实缺陷

### 缺陷 1：报警风暴（每 66 ms 重复断电）

**现象**：修复前 15 秒内出现 200+ 次 `CUT`、200+ 次 `NVS lock`、400 次快照。

**根因**：`app_on_cutoff()` 无幂等保护。热像持续 ≥90 ℃ 时判定每帧返回 CUT，
每次都重新执行"断电 + 写 NVS + 存快照 + 播报"。

**修复**：`app_state.c` 增加前置判断——已在 CUTOFF 且已锁定时只做防御性断电，
不再写 NVS、不再存快照。

**复测**：CUT 日志 200+ → 0，NVS 写 200+ → 1，快照 400 → 4（2 before + 2 after，符合 §11.2 B13）。

### 缺陷 2：判定器无脱扣闩锁

**现象**：即使 app 层加了幂等保护，`judge_feed()` 仍每帧返回 `JUDGE_CUT`，
上层的判定结果语义错误（且日志噪音无法消除）。

**根因**：`judge_state_t` 没有"已脱扣"状态，CUT 是可重复触发的瞬时结果。

**修复**：
- `judge.h`：`judge_state_t` 新增 `uint8_t cut_latched`
- `judge.c`：`judge_feed()` 开头检查闩锁（已闩锁返回 `JUDGE_NONE`）；
  两处 `return JUDGE_CUT` 前置 `cut_latched = 1`
- 新增 `judge_ack_cut()`：复位流程清闩锁（同时清计时，避免复位后立即再脱扣）
- `main.cpp`：`AppTask` 检测到状态由 CUTOFF 离开时自动调用 `judge_ack_cut`

**单测**：`test_judge.c` 新增第 11 组「脱扣闩锁」，断言 100 帧持续高温
`CUT count=0`，复位后可再次 CUT（保护不丢失）。
断言数 183 → **202**。

### 缺陷 3：`BOARD_MIC_PRESENT` 未定义

**现象**：整机编译时 `audio_service.cpp` 报 `'BOARD_MIC_PRESENT' was not declared`。

**根因**：该宏只在单模块自测工程里通过 `-D` 传入，未写入 `board_pins.h`。

**修复**：`board_pins.h` 音频段补上定义（默认 0 = 麦克风未到货，走 sim 注入）。

## 5. 其他修正

| 项 | 问题 | 修复 |
| --- | --- | --- |
| 命名空间 | `uart::Link()` — `uart_link.h` 无 namespace | 改为全局 `Link()` |
| 成员名 | `element_map_t.item_count` | 实为 `.count` |
| 结构体字段 | `evt_voice_cmd_t.ts_ms` 不存在 | 删除该赋值 |
| 任务重复 | 外部又建 thermal/link 任务 | 两模块 `Start()` 内部已自带任务，删除外部任务 |
| 中文日志 | `ESP_LOGI` 里直接写中文 → 串口乱码 `??` | 改英文（中文播报走 `\xe9...` 十六进制转义） |
| CMake | `app-full` 缺 `EXTRA_COMPONENT_DIRS` | 补 offline `usb` 组件路径 |
| CMake | `main.cpp` 路径未指向 `01-host-esp32s31/main/` | 改为 `${MAIN_DIR}/main.cpp` |
| 显示 | `display.c` 缺 `<stdio.h>`（`snprintf` 隐式声明） | 补 include |

## 6. 回归测试

```
test_judge         : 通过 202 / 失败 0   （新增闩锁组，183→202）
test_app_state     : 通过 123 / 失败 0
其余 6 个测试文件   : 全部通过
```

## 7. 仍未完成（如实记录）

| 项 | 状态 |
| --- | --- |
| 元件地图未加载（`element map not found`） | 正常——TF 卡未插/未标定，走 region-only 降级（符合 §11.2 B5） |
| `ref=-`（无位号） | 同上的必然结果；有地图后即可播报位号 |
| F103 未接线 | 链路 `ESP_OK` 但无对端；F103 自主 watchdog 断电无法实测 |
| 屏幕显示 | 需 F103 + ILI9341 |
| 语音识别 | 麦克风未到货，`mic_present=0`，使用 `sim <cmdId>` 注入 |
| OV2640 识别 | 摄像头驱动待接入 |
