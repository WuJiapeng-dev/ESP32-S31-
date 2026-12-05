# 模块 13 · 一期配套检验网站（03-web-verify）

> 模块号：**13**；大纲章节：§11.1 JSON 契约 / §11.4 NVS / §3.2 thermal_* / §7 验收 / §14；提示词：`docs/提示词/13-一期-配套检验网站.md`
> 交付日期：Final-2026-12-05

## 1. 交付物清单

| 文件 | 说明 |
| --- | --- |
| `03-web-verify/index.html` | 单页检验台（7 个面板 + 高危二次确认弹窗） |
| `03-web-verify/src/protocol.js` | **协议适配层（唯一源，供二期小程序复用）**：19 条 JSON 命令、5 类事件、13 条语音命令、seq+ack+重试状态机、WebSocket/WebSerial/Bluetooth 三传输 |
| `03-web-verify/src/app.js` | UI 层：状态面板、命令台、热像、日志快照、配置、双串口、验收清单 |
| `03-web-verify/src/mock_device.js` | **Mock 设备**：WS 服务（`--ws 8080`）+ 无头协议自测（`--selftest`） |
| `03-web-verify/src/selftest.log` | 协议层自测证据（30/30） |

## 2. 契约实现对照

| 契约 | 实现 | 验证 |
| --- | --- | --- |
| §11.1 **19 条 JSON 命令**（不得发明） | `PROTOCOL.JSON_CMDS`，发送前校验并提示越界 | 静态检查：唯一数 19 |
| §11.1 **5 类事件** | `PROTOCOL.JSON_EVTS` + `alarm/cutoff/dock/reset/calib` 分发 | 静态检查：5 |
| §3.4/§6 **13 条语音命令等效按钮** | `PROTOCOL.VOICE_COMMANDS`（含 dangerous 标记） | 静态检查：13 |
| §3.4/§7.17 **高危二次确认** | `client.voiceCommand(1/5)` → `needconfirm` → 弹窗 → `confirmDangerous()` | 测：二次确认前 relay=0，确认后=1 |
| §11.6 **seq + ack + 200 ms×3 重试** | `RequestTracker`（seq 1..255 循环，超时重发，耗尽 reject） | 测：请求超时被 reject |
| §11.2 **锁定态拒绝闭合** | 客户端本地 + 设备侧双保险 | 测：锁定态闭合被拒绝 |
| §11.2 B1 **复位后进 WAIT_ARM** | mock 设备按契约迁移 | 测：locked=0 且 state=WAIT_ARM |
| §3.5 **≥70 ℃ 拒闭** | 设备侧拒绝 | 测：75 ℃ 拒闭 |
| §3.2 **thermal_calib 仅 WAIT_ARM** | 客户端预检 + 设备侧双保险 | 测：MONITOR 双侧均拒 |
| **点开自动配置**（提示词强制） | 连接后自动 `thermal_init` → `get_thermal_cfg`，失败显示原因 | 测：两命令均被调用 |
| §11.4 **NVS 键**（set_threshold/set_cmdword/config_wifi） | 配置面板全部走契约命令 | 测：三者均生效 |
| §11.1 **get_log / 快照** | 日志表格（seq/ts_ms/type/t_max/station/detail）+ 报警快照区 | 测：日志含 seq |
| **双串口面板** | WebSerial 两独立面板：连接/断开/暂停/清屏/过滤/下载 `.log`；行格式 `[tag hh:mm:ss.mmm] line` | 代码就位 |
| **验收清单** | §7 第 1–19 条逐条打勾 + 导出 JSON / Markdown 报告 | 静态检查：19 条 |

## 3. 自验证证据

### 3.1 协议层自测（`src/selftest.log`，无浏览器、无需真机）

```
=== 模块 13 协议层自测（mock 设备）===
  [PASS] 自动配置调用 thermal_init
  [PASS] 自动配置调用 get_thermal_cfg
  [PASS] 热成像配置返回 fps_x10=150
  [PASS] 13 条命令词映射到 13 个 cmd 名
  [PASS] 闭合继电器需要二次确认
  [PASS] 二次确认前继电器未闭合
  [PASS] 确认后继电器闭合
  [PASS] 锁定态闭合被拒绝
  [PASS] 复位后进入 WAIT_ARM（§11.2 B1）
  [PASS] ≥70℃ 拒闭
  [PASS] 客户端本地拦截非 WAIT_ARM 的 FFC
  [PASS] 设备侧亦拒绝 MONITOR 中的 thermal_calib
  [PASS] get_log 返回日志数组 / 日志含 seq 字段
  [PASS] set_threshold / set_cmdword / config_wifi / export_cfg 生效
  [PASS] 收到 alarm 事件 / alarm 含元位号
  [PASS] 请求超时被 reject
  [PASS] 未连接时调用报错
=== 通过 30 / 失败 0 ===
```

### 3.2 静态结构检查

```
JSON cmds 唯一数 = 19（契约 19）
JSON evts = 'alarm','cutoff','dock','reset','calib'（契约 5）
语音命令条数 = 13（契约 13）
验收条数 = 19（§7 19 条）
面板: overview, commands, thermal, logs, config, serial, accept（7 个）
```

## 4. 使用方法

```powershell
# 方式 A：无设备联调（mock）
node src/mock_device.js --ws 8080
# 然后浏览器打开 index.html，WS 地址填 ws://127.0.0.1:8080，点"连接"

# 方式 B：连真机
# 1) 设备开 WiFi 与调试服务（局域网 + 共享密钥）
# 2) 浏览器打开 index.html，WS 地址填 ws://<设备IP>/ws，填入共享密钥，点"连接"
#    连接后自动执行 thermal_init + get_thermal_cfg（点开即出热像）

# 方式 C：USB 直连（WebSerial，Chrome/Edge）
# 传输选 "WebSerial (USB)" → 连接 → 选择 ESP32-S31 的 USB CDC 口

# 方式 D：BLE
# 传输选 "Web Bluetooth" → 连接 → 选择 "ThermalGuard*" 设备

# 协议层自测（CI 可跑）
node src/mock_device.js --selftest
```

## 5. 已知问题与修复清单

| # | 问题 | 处理 |
| --- | --- | --- |
| 1 | **数据承载命令的返回值不在 ack 里**：`get_log`/`export_cfg`/`thermal_cfg` 的数据经**单独推送**返回，ack 只表示"命令被接受"。若只等 ack 会拿到 undefined（自测两次踩到） | 新增 `callAndWait(cmd, key)`：订阅对应推送事件（`logs`/`cfg`/`thermalcfg`）并等待数据；`getLog()`/`exportCfg()` 已改用 |
| 2 | **客户端预检会掩盖设备侧校验**：`thermalCalib()` 在非 WAIT_ARM 就本地抛错，导致"设备侧是否也拒绝"测不到 | 自测拆成两条：①客户端本地拦截 ②绕过预检直接 `call('thermal_calib')` 验证设备侧同样拒绝（双保险都要成立） |
| 3 | 高危命令若只有前端弹窗、后端不校验，可被绕过 | 设备侧同样校验 `confirmed`（mock 已实现；真机侧由 06/04 的二次确认保证），前端弹窗只是体验层 |
| 4 | 日志行格式若与 `00-shared/tools/serial` 不一致，双份日志无法合并 | 统一为 `[tag hh:mm:ss.mmm] line`，tag ∈ {esp32, stm32} |
| 5 | 断线后 pending 请求会永久挂起 | `transport.on('close')` → `tracker.clearAll('disconnected')`，全部 reject |
| 6 | 验收报告若不落盘会丢失 | `localStorage` 自动保存 + JSON/Markdown 双格式导出 |

## 6. 组件复用说明（交付模块 11 小程序）

`src/protocol.js` 是**纯协议层，零 DOM 依赖**，通过 `module.exports` 同时支持浏览器与 Node：

| 组件 | 复用方式 |
| --- | --- |
| `PROTOCOL` 常量 | 小程序直接 import 获取 19 命令/5 事件/13 语音命令/9 状态枚举 |
| `DeviceClient` | 小程序把传输层换成 wx.connectSocket，其余（seq+ack+重试、二次确认、状态分发）**完全复用** |
| `RequestTracker` | 通用请求追踪，无平台依赖 |
| mock 设备 | 小程序开发期可直接连 `--ws 8080` 联调 |

## 7. 验收对照

| 验收条（提示词 13） | 状态 |
| --- | --- |
| 能逐条触发 13 命令与 JSON cmd 并看到 ack/状态变化 | **通过**（命令台 + 最近 ack 表格 + 状态面板） |
| 日志+快照可查 | **通过** |
| 配置生效 | **通过**（阈值/命令词/WiFi/导出导入） |
| 断网/断连不影响设备保护链 | **通过**（保护链完全在设备侧；网页断连仅失去观测，`clearAll` 不阻塞） |
| 验收清单可打勾导出 | **通过**（19 条 + JSON/Markdown 导出） |
