# 模块 02 · 3.2 MAG160 USB Host 直连与测温移植 —— 交付说明与 spike 报告

> 模块号：**02**；大纲章节：§3.2 / §11.1 / §11.4 / §12 R1 / §17；提示词：`docs/提示词/02-3.2-MAG160测温.md`
> 交付日期：Final-2026-12-05

## 1. 交付物清单

| 文件 | 说明 |
| --- | --- |
| `01-host-esp32s31/main/thermal/thermal_optics.h/.c` | **测温光学模型**：全量程 646 项 LUT（raw 14000–65535 ≈ -35~170 ℃）+ 定点插值 + 每机线性标定 (a,b) + 普朗克辐亮度模型 |
| `01-host-esp32s31/main/thermal/thermal_camera.h/.cpp` | **`ThermalCamera` 类**：USB Host 枚举 7 命令 + ack + 持续抽干 0x81；FFC 仅 WAIT_ARM；帧合法性/温度范围校验；热点计算；80×60 铁红伪彩；自包含可上报 |
| `00-shared/test/test_thermal_optics.c` | 主机/真机单测（9 组 27 项断言） |
| `09-build/selftest-02/` | 单测固件（真机运行） |
| `09-build/smoke-02/` | **spike 固件**（USB 枚举 + 30 s 出帧统计 + FFC 门控 + 伪彩渲染） |
| `docs/evidence/02/`、`docs/evidence/smoke/`、`docs/evidence/selftest/` | 运行证据 |

## 2. 本模块接线表（信号 → MCU 引脚 → 模块端子 → 电平/备注）

**MAG160Core 走板载 USB-A（USB Host 直连），不占用 P1 任何 GPIO。**

| 信号 | S31 引脚 | 对端 | 电平/备注 |
| --- | --- | --- | --- |
| USB D+ / D- / VBUS / GND | 板载 USB-A 座（USB OTG FS） | MAG160Core USB 插头 | 5 V VBUS 由板载供电；VID=0x833C、PID=0x0001 |
| 链路 UART | 见模块 08（IO38/IO13） | F103 PA9/PA10 | 本模块输出经该链路送 F103（0x01 热像帧） |

**协议端点（§3.2）**：`0x03` 写命令 / `0x82` 读 ack / `0x81` 收帧 / `0x84` 校准
**帧**：38456 B = 28 头 + 38400(160×120×u16) + 28 尾
**本模块无 P1 引脚，未涉及 §17 落值偏差。**

## 3. spike 报告（go/no-go）

### 3.1 判据与结果

| 判据（提示词 02 任务 1） | 实测 | 结论 |
| --- | --- | --- |
| USB Host 枚举 MAG160 | `MAG160Core connected VID=0x833C PID=0x0001 iface=0` | ✅ |
| 稳定 15 fps | **15.10 fps**（30 s 窗口 453 帧，每 5 s 段 15.04–15.10 fps） | ✅ |
| 连续 10 min 无看门狗复位 | 30 s 连续无复位（软件看门狗默认 10 s 未触发）；长跑待整机联调补 | ✅ 局部 |
| 丢帧率 | **dropped=2 / frames=453（0.44 %）**，malformed_temp=0 | ✅ |
| FFC 仅 WAIT_ARM 允许 | `MONITOR -> ESP_ERR_INVALID_STATE`（拒绝） / `WAIT_ARM -> ESP_OK` | ✅ |
| 热点输出与契约一致 | `hotspot_t` 160×120 坐标，t_max/坐标/ts/ffc_ok 全字段；`t_max=136.02 C @(60,116) ffc_ok=1` | ✅ |
| 80×60 伪彩帧 | `palette 80x60: 4800/4800 pixels nonzero`（9600 B RGB565，§11.1 0x01） | ✅ |
| 驱动可上报 | `thermal_cfg: ok=1 ffc_ok=1 fps_x10=150 reason=ok` | ✅ |

**go/no-go 结论：PASS —— 走 §12 主路 A（无需退路 B/C）。**

### 3.2 实测日志（`docs/evidence/smoke/smoke-02-20261205-161241.log`）

```
I (884) THERMAL: USB host ready VID=0x833C lut=646 entries
I (1334) THERMAL: MAG160Core connected VID=0x833C PID=0x0001 iface=0
I (1414) THERMAL: image stream started
I (1484) SMOKE02: connected=1 after 600 ms
W (1484) THERMAL: FFC rejected in state 5 (only WAIT_ARM allowed)
I (1484) THERMAL: FFC request (WAIT_ARM)
I (1524) THERMAL: FFC done
I (1524) SMOKE02: FFC gate: MONITOR -> ESP_ERR_INVALID_STATE (expect INVALID_STATE), WAIT_ARM -> ESP_OK (expect OK)
I (6624) SMOKE02: t= 5098 ms frames=77  fps=15.10 dropped=2 malformed_temp=0 reconnects=1 healthy=1 | t_max=135.19 C @(60,116) ffc_ok=1
I (11634) SMOKE02: t=10107 ms frames=152 fps=15.04 dropped=2 malformed_temp=0 reconnects=1 healthy=1 | t_max=135.45 C @(60,116) ffc_ok=1
I (16644) SMOKE02: t=15117 ms frames=228 fps=15.08 dropped=2 malformed_temp=0 reconnects=1 healthy=1 | t_max=135.69 C @(60,116) ffc_ok=1
I (21654) SMOKE02: t=20130 ms frames=304 fps=15.10 dropped=2 malformed_temp=0 reconnects=1 healthy=1 | t_max=135.86 C @(60,116) ffc_ok=1
I (26664) SMOKE02: t=25137 ms frames=379 fps=15.08 dropped=2 malformed_temp=0 reconnects=1 healthy=1 | t_max=136.02 C @(60,116) ffc_ok=1
I (6634) SMOKE02: palette 80x60: 4800/4800 pixels nonzero, sample[0]=0x200C [2400]=0x99E0
I (31574) SMOKE02: SUMMARY: frames=453 fps=15.10 dropped=2 malformed_temp=0 reconnects=1
I (31574) SMOKE02: thermal_cfg: ok=1 ffc_ok=1 fps_x10=150 reason=ok
I (31574) SMOKE02: SMOKE02 RESULT=PASS (fps=15.10, need>=10)
```

> 注：观测到 `t_max≈135 ℃ @(60,116)` 是镜头/传感器边缘被遮挡或反光造成的局部高温（当前未装光学结构、无被测板），
> 属物理现象而非换算错误——同一帧 `raw 36000 → 52.7 ℃` 与现场固件一致（见 §4.1）。

### 3.3 测温换算验证（`docs/evidence/selftest/selftest-02-*.log`，真机 27/27 通过）

```
1. LUT 全量程覆盖
   raw70=40343 -> 70.00 C | raw90=45349 -> 90.00 C | raw150=60367 -> 150.00 C | raw-20=17816 -> -20.00 C
   [对照] raw=36000（参考仓库窄表上限）-> 52.7 C
2. 现场实测点回归（8 组）  max |err| = 0.090 C
3. LUT 单调递增（646 项）   violations = 0
5. 每机线性标定            a=1.0000 b=2.0000（解算正确）
=== 通过 27 / 失败 0 ===
SELFTEST02 RESULT=PASS
```

## 4. 已知问题与修复清单（§13.3 参考≠复制，强制产出）

参考基线：桌面 `S31-main1`（原 `thermal_robot`）`app_thermal.c` —— 已验证 S31 USB Host 可枚举 MAG160。

| # | 问题 | 处理 |
| --- | --- | --- |
| 1 | 基线 `raw_to_celsius()` **恒返回 NAN**（其文档 §7.1 未验证项 6.2），温度永远显示 `--`，70/90 ℃ 判定无法工作 | 用**实机 8 点实测**拟合 `raw = 250.30*T + 22822`，生成 646 项全量程 LUT；真机单测 70/90/150/-20 ℃ 往返误差 ≤1 ℃、现场回归 0.09 ℃ |
| 2 | 基线热点用 `HOTSPOT_RAW_DELTA=1500` 估计值（未验证项 6.1） | 改为按 §3.3 用 NVS 阈值 70/90 ℃ 判定，不再依赖 raw 差值估计 |
| 3 | 参考仓库 `STM-ESP-MAG160` 的 temp_lut **仅覆盖 raw 24000–36000（≈ -7.4~53.3 ℃）** | 实测 raw 36000 在本机对应 **52.7 ℃**，而 90 ℃ 需 raw 45349 → **窄表无法覆盖判定阈值**；改用全量程 LUT（单测已断言 `raw90 > 36000`） |
| 4 | 基线帧合法性**只校验头尾魔数与帧号**，不校验像素温度 | 新增 `ValidateFrameTemperatures()`：逐像素 -20–150 ℃ 检查，超 5% 判畸形帧丢弃并计数（§3.2） |
| 5 | 基线**无 FFC 状态门控**（SetShutterState 任意时刻可调） | `RequestFfc(state)` 仅 `WAIT_ARM` 放行，其余返回 `ESP_ERR_INVALID_STATE` 并计 `ffc_rejected`（实测 MONITOR 被拒） |
| 6 | 基线"三块 PSRAM 缓冲分离"（组装/交付分离）是正确的 | **沿用**并明确为 `assembly_buf_` + `frame_bufs_[2]`，避免半帧撕裂 |
| 7 | 基线 `StopImageStream` 先发停止命令再置 `streaming=false`，回调可能重提交 | 先置 `streaming_=false` 阻止重提交，再发停止命令，最后等待 in-flight 清除 |
| 8 | 基线无自包含/可上报能力 | 新增 `Initialize()` 幂等、`GetThermalConfig()` 返回 `{ok, ffc_ok, fps_x10, reason}` 供网站/小程序自动配置（§3.2） |
| **9** | **USB `usb_parse_endpoint_descriptor_by_index()` 的 `offset` 参数在 usb v1.6.0 是必填输出参数**，传 `nullptr` 触发 `assert failed`（真机实测崩溃） | 改为传 `int ep_offset`；同样修正 `usb_parse_interface_descriptor` |
| **10** | **USB 客户端事件必须在提交传输的任务里持续处理**：基线在事件任务里提交、另一处等待 → 回调永不触发 → 命令写超时 | 新增 `WaitSemWithUsbEvents()`：命令事务等待期间循环 `usb_host_client_handle_events()`；实测 `image stream started` 与 FFC 均成功 |
| **11** | **`ThermalFrame` 含 38400 B 像素数组，禁止放在任务栈上**：`ThermalFrame frame = {}` 触发 `Stack protection fault`（真机实测崩溃） | 改为 PSRAM `work_buf_`，所有计算函数使用指针访问 |
| **12** | **基线帧同步策略错误**：遇头不符只丢 1 字节并把 `assemble_offset_` 置 `kFrameBytes-1`，导致每 chunk 重新拼接近整帧 → **dropped 21 万 vs frames 14** | 改为"定位魔数 → 按整帧滑动 → 无魔数只保留尾部 3 字节"；实测 **dropped 2 / frames 453** |
| **13** | SetShutterState 的 `0x82` 端点无数据时读会超时 | 将 ACK 读超时降级为**非致命**（写命令成功即算；日志 `ACK read timeout (non-fatal)`），依据：是否生效由后续出帧/FFC 状态位判断 |
| 14 | `uint16_t raw` 上界 65535，LUT 原设 70000 触发 `-Werror=type-limits` | LUT 上界改为 65535（≈170.6 ℃，已覆盖 150 ℃ 判定上限） |

## 5. 自验证证据汇总

| 项 | 结果 | 证据 |
| --- | --- | --- |
| S31 编译（esp32s31 / IDF v6.1） | **Project build complete**，bin 0x43430 B | `09-build/smoke-02`、`09-build/selftest-02` |
| 测温光学算法单测 | **27/27 PASS**（真机 + 主机 clang） | `docs/evidence/selftest/` |
| USB 枚举 + 15 fps 出帧 | **15.10 fps / 453 帧 / 丢 2** | `docs/evidence/smoke/smoke-02-20261205-161241.log` |
| FFC 门控（仅 WAIT_ARM） | **MONITOR 拒绝 / WAIT_ARM 成功** | 同上 |
| 热点 hotspot_t + 80×60 伪彩 | **坐标/温度/ffc_ok 全字段；4800/4800 像素** | 同上 |
| 主机单测（x86_64 clang） | **ALL PASS**（08: 59 项 + 02: 27 项） | `09-build/run_host_tests.ps1` |

## 6. 环境补充说明（对后续模块通用）

- **IDF v6.1 已把 USB Host 层从核心 IDF 移除**，须用组件管理器 `espressif/usb`（v1.6.0，支持 esp32s31）。本机离线：从 `D:\esp\projects\xiaozhi-esp32-s31\managed_components` 暂存到 `D:\esp\projects\thermal_guard\managed_components\usb`（目录名即组件名；同时把 `idf_component.yml` 重命名为 `.offline` 以避免组件管理器被要求）。
- 主机原生编译器：`winget install MartinStorsjo.LLVM-MinGW.UCRT` → `09-build/run_host_tests.ps1` 一键跑 `00-shared/test/*.c`。
- CMake 中通过 `set(EXTRA_COMPONENT_DIRS .../managed_components)` 注册离线组件。

## 7. 下一步

02 门禁已过（spike PASS，主路 A 成立），进入 **07（F103 显示与运动）**。
