# 模块 13 · 一期配套检验网站

> 提示词 16 §8 升级版：**串口 + 热成像 + 可见光同屏**
> 更新日期：Final-2026-12-07

## 1. 怎么打开（这里最容易翻车）

### 必须走 localhost，不能双击打开

```
双击        03-web-verify\index.html        ← 不行！WebSerial 只在安全上下文可用
用 http://   http://localhost:8000/...      ← 可以
```

**原因**：浏览器规定 WebSerial / Web Bluetooth 只在**安全上下文**
（`https://` 或 `http://localhost`）下可用。`file://` 一律被拒绝。

### 一行命令启动

```powershell
cd C:\Users\yyn\Desktop\电路板过热保护器
一键脚本\13-打开检验网站.bat
```

它会：
1. 起 `python -m http.server 8000 --directory 03-web-verify`
2. 自动打开 `http://localhost:8000/index.html`

### 只支持 Chrome / Edge

| 浏览器 | 支持 |
| --- | --- |
| Chrome | ✅ |
| Edge | ✅ |
| Firefox | ❌ 无 WebSerial |
| Safari | ❌ 无 WebSerial |

### 三个常见坑

| 现象 | 原因 | 解决 |
| --- | --- | --- |
| 点连接没反应 | 用 file:// 打开的 | 改走 http://localhost |
| 选不到串口 | 被别的工具占着 | 先关掉串口监视器 / Arduino IDE |
| 连上但没数据 | 首次连接要在弹窗里选端口 | 弹窗里手动选，别直接关 |

## 2. 三个通道

| 通道 | 用途 | 状态 |
| --- | --- | --- |
| **WebSerial**（USB CDC） | **主通道** | ✅ 可用 |
| WebSocket `ws://<ip>/ws` | WiFi 局域网 | ⚠ **未实现**（§8.6：S31 侧本轮没做 WS 服务） |
| WebSocket 本地 mock | 演示/联调 | ✅ 可用（见第 3 节） |

> **关于 WebSocket 的说明（§8.6 要求如实标注）**：
> 网站保留了入口，但设备侧 WebSocket 服务本轮没有实现，连真机会失败。
> 主通道用 WebSerial；本地 mock 演示时用 `ws://127.0.0.1:8080`。

## 3. 没板子也能看（演示模式）

这是硬要求（§8.4）：不接板、不开串口，只开页面也能看到画面在动。

```powershell
cd C:\Users\yyn\Desktop\电路板过热保护器\03-web-verify
node src\mock_device.js --ws 8080 --demo
```

然后浏览器打开 `http://localhost:8000/index.html`：
- 传输方式选 `WebSocket (WiFi)`
- 地址填 `ws://127.0.0.1:8080`
- 点「连接」
- 切到「画面」页签 → **热像和可见光都会动**

### 演示模式实测结果（无浏览器验证）

```
node src/demo_verify.js --port 8812 --seconds 6
  热像帧 (0x01)  : 54，其中内容变化 53
  可见光帧 (0x05): 17，其中内容变化 16
  状态帧 (0x02)  : 5
  CRC 错         : 0
=== 通过 9 / 失败 0 ===
```

## 4. 画面从哪来（只许用既有帧，不许新造）

| 帧类型 | 载荷 | 大小 | 频率 | 用途 |
| --- | --- | --- | --- | --- |
| 0x01 热像帧 | 80×60 RGB565 行优先，像素小端 | 9600 B | 15 fps | 主画面，常开 |
| 0x05 可见光帧 | 160×120 RGB565 | 38400 B | 识别/拍照期间 | 摄像头画面 |
| 0x02 状态帧 | state / t_max(float) / station / relay / motor_pwr | 8 B | 1 Hz | 状态条 |
| 0x03 / 0x04 | 命令 / 应答 | 4 B / 3 B | 按需 | 按钮下发 |

### 带宽账（不吹）

```
链路 4.5 Mbps ≈ 562 kB/s
单帧可见光 38400 B ≈ 68 ms  → 理论上限约 14 fps
热像同时开，一帧组 48000 B  → 实际封顶 10 fps 左右
```

**160×120 是契约定的，不许为提高清晰度私自改分辨率或换 JPEG**（§8.9）。

## 5. 画面实现要点（§8.3 六件事）

| # | 要求 | 实现 |
| --- | --- | --- |
| 1 | 一个 reader 分流 | `src/frames.js` `FrameReader`：扫 A5 5A → 读 type/len → 校验 CRC → 出帧；不通过字节退回按 `\n` 切行当日志 |
| 2 | 流式拼帧 | 环形缓冲跨 chunk 拼接；超长帧/超时半帧丢弃并计数 |
| 3 | 三块画布 | 热像 80×60→320×240（开平滑）；可见光 160×120→480×360；RGB565→RGBA 用 **65536 项预计算查表** |
| 4 | 不掉帧写法 | 预分配 ImageData；只保留最新一帧；统一 rAF 绘制；显示 fps/丢帧/CRC 三计数 |
| 5 | 状态条 | 从 0x02 取 t_max/state/relay/motor，大字 + 色标；阈值从固件常量注入，前端不抄 |
| 6 | 命令面板 | 0x03 带 seq，200 ms 超时重发 ×3；按钮 pending / ack / 失败三态 |

## 6. 文件清单（§8.8）

| 文件 | 动作 | 说明 |
| --- | --- | --- |
| `src/frames.js` | **新增** | 扫帧头 / 长度校验 / CRC16 / 环形拼帧 / 统计计数（零 DOM 依赖） |
| `src/render.js` | **新增** | RGB565 查表 → ImageData，画布 + 状态条 + 计数 |
| `src/selftest.js` | **新增** | Node 编解码自测（67 项） |
| `src/demo_verify.js` | **新增** | 演示模式无浏览器验证（连 WS 统计帧） |
| `src/app.js` | 修改 | 接 reader 分流 + 画面页签逻辑 |
| `index.html` | 修改 | 新增「画面」页签（热像/可见光/状态条/命令面板/计数） |
| `src/protocol.js` | 只加不改 | 加 `binary` 事件分流，既有导出 API 保持兼容 |
| `src/mock_device.js` | 修改 | 加假画面帧（`--demo`） |
| `README_13.md` | 重写 | 本文件 |

## 7. 自测

### 编解码自测（不需要板、不需要浏览器）

```powershell
cd 03-web-verify
node src\selftest.js
```

覆盖 12 组 67 项：
- CRC 标准值 0x29B1
- 5 种帧类型 pack/parse 往返
- CRC 错 / 超长帧被拒并计数
- 两帧粘连 → 2 帧；半帧拆分 → 1 帧
- 半帧超时丢弃
- 文本日志与二进制帧混流分流
- 状态帧 t_max float 往返
- 命令帧 arg 符号扩展（-1234）
- 契约常量与 `link_proto.h` 一致

结果写 `src/selftest.log`。

### 协议层自测（mock 设备）

```powershell
node src\mock_device.js --selftest
```

30 项：自动配置 / 13 命令映射 / 高危二次确认 / 锁定拒绝 / 复位 / 高温拒闭 /
FFC 门限 / 日志 / 配置 / alarm 事件 / 超时。

### 演示模式自测

```powershell
# 终端 1
node src\mock_device.js --ws 8812 --demo
# 终端 2
node src\demo_verify.js --port 8812 --seconds 6
```

## 8. 依赖

```json
{ "ws": "^8.23.1" }
```

安装：`pnpm add ws`（或 `npm install ws`）。仅 mock 演示服务需要，页面本身无依赖。

## 9. 本轮明令禁止的事项（§8.9）

- ❌ 不再写"拍照 / 取图 / 上传到电脑"的独立 bat 或 python 小工具 —— 统一由网站承担
- ❌ 不改《大纲》§11 的帧格式
- ❌ 不为提高清晰度改分辨率或换 JPEG

## 10. 已知限制

| 项 | 状态 | 说明 |
| --- | --- | --- |
| WebSocket 连真机 | ❌ 不可用 | S31 侧本轮无 WS 服务（§8.6 如实标注，未实现） |
| WebSerial 连真机 | ⚠ 待接板验证 | 代码就绪，需实际接板测试 fps ≥8、CRC 错 0 |
| 可见光实拍 | ⚠ 待硬件 | 需 OV2640 接上 P1 后才有真实画面 |

## 11. 与二期小程序的关系

`src/frames.js` 与 `src/render.js` 均为**零 DOM 依赖 / 有 DOM 依赖分离**：
- `frames.js`：纯逻辑，Node 与浏览器通用，**小程序可直接复用**
- `render.js`：依赖 Canvas，小程序侧只需替换绘制层

`src/protocol.js` 的 JSON 协议层同样零 DOM 依赖，二期小程序换传输层即可复用。
