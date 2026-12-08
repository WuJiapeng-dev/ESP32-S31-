# WiFi 联网与网站使用（2026-12-08 新增）

> 本文解决三件事：**WiFi 怎么连上**、**网站怎么找到设备**、**连上后能做什么**。
> 配套代码：`01-host-esp32s31/main/net/{app_config,wifi_sta,ws_server}.c`

---

## 一、先看结论

| 能力 | 状态 | 说明 |
| --- | --- | --- |
| ESP32 连你家路由器（STA） | ✅ **已实现** | 账号密码存 NVS，掉线自动重连 |
| 手机/电脑浏览器打开设备页 | ✅ **已实现** | `http://<设备IP>/` |
| 网站看**实时热像**（80×60） | ✅ **已实现** | WebSocket 推流，5 fps |
| 网站看状态（温度/锁定） | ✅ **已实现** | 1 Hz |
| 网站下发命令（继电器/电机/运动/停止） | ✅ **已实现** | 走既有异步命令队列 |
| 网站改 WiFi 账号 | ✅ **已实现** | 写入 NVS 后自动重启生效 |
| 掉电保持配置 / 报警锁定 | ✅ **已实现** | NVS 持久化（此前是缺口） |

---

## 二、WiFi 怎么连上（三种方式，任选其一）

### 方式 A：改默认账号（最简单，适合首次）

固件里写死了默认值（`net/app_config.h`）：

```c
#define APP_CFG_DEFAULT_SSID "ThermalGuard"
#define APP_CFG_DEFAULT_PASS "12345678"
```

- 首次上电、NVS 为空时会写入这两个值并尝试连接
- 如果你家路由器不是这个 SSID，**改用方式 B 或 C**

### 方式 B：用网站改（推荐，改一次永久记住）

1. 先让设备连上某个能用的 WiFi（用方式 A 或 C）
2. 浏览器打开设备页 `http://<设备IP>/`
3. 用检验网站连 `ws://<设备IP>/ws`
4. 在网站里发：

```json
{"cmd":"wifi","ssid":"你家WiFi名","pass":"你家WiFi密码"}
```

5. 设备会：写 NVS → 回 `{"ok":true}` → **自动重启** → 用新账号重连

> 重启是刻意的：动态切换 WiFi 配置容易留下状态残留，重启最干净。

### 方式 C：串口看日志 + 直接改源码重烧

如果你连一次都连不上，用这个兜底：

1. 打开 `01-host-esp32s31/main/net/app_config.h`
2. 改 `APP_CFG_DEFAULT_SSID` / `APP_CFG_DEFAULT_PASS`
3. 重新编译烧录
4. 注意：**NVS 里已有旧配置时默认值不会生效**，需先擦 NVS：
   ```powershell
   python -m esptool --chip esp32s31 -p COM8 erase-region 0x9000 0x6000
   ```

### 连上后怎么知道 IP

串口日志会打印得很醒目：

```
I (xxxx) WIFI: ========================================
I (xxxx) WIFI:  WiFi CONNECTED  IP = 192.168.1.123
I (xxxx) WIFI:  网站地址: http://192.168.1.123/  (WebSocket: ws://192.168.1.123/ws)
I (xxxx) WIFI: ========================================
```

**把这个 IP 记下来**，网站里要填。

---

## 三、网站怎么配置（照着做）

### 3.1 启动网站（电脑上）

```powershell
cd C:\Users\yyn\Desktop\电路板过热保护器
一键脚本\13-打开检验网站.bat
```

或手动：

```powershell
python -m http.server 8000 --directory 03-web-verify
```

浏览器开 `http://localhost:8000/index.html`（**必须 Chrome/Edge**，且必须走 localhost，不能双击 html）。

### 3.2 连接设备

| 控件 | 填什么 |
| --- | --- |
| 传输方式 | **WebSocket (WiFi)** |
| 地址 | `ws://192.168.1.123/ws`（换成你的设备 IP） |
| 「连接」 | 点它 |

连接成功后：
- 状态灯变绿
- 「画面」页签的热像开始动（5 fps）
- 状态条显示温度（1 Hz 更新）
- 协议日志出现 `{"auth":...}` 及后续推送

### 3.3 手机直接看（不用电脑）

手机连同一个 WiFi，浏览器打开：

```
http://192.168.1.123/
```

会看到一个简单页面，告诉你 WebSocket 地址。手机浏览器对 WebSocket 支持没问题，
但检验网站的完整界面在手机上体验一般，建议用电脑。

---

## 四、连上后能做什么（功能清单）

### 4.1 能看到

| 内容 | 来源 | 频率 |
| --- | --- | --- |
| 热像画面 80×60 | 160×120 索引图 2×2 降采样 + 查铁红调色板 | 5 fps |
| 最高温 / 最低温 | temp_lut 双线性查表 + FFC 校正 | 5 fps |
| 锁定状态 | NVS 里的报警锁定标志 | 1 Hz |
| 帧数 / fps / FFC 状态 | 参考热像模块统计 | 请求时 |

### 4.2 能控制

用文本 JSON 发送（网站按钮已封装，也可手动发）：

| 命令 | JSON | 作用 |
| --- | --- | --- |
| 继电器 | `{"cmd":"relay","arg":1}` | 1=闭合请求 0=断开（走保护决策） |
| 电机供电 | `{"cmd":"motor","arg":1}` | 1=通 0=断 |
| 运动到工位 | `{"cmd":"move","arg":2}` | arg=工位号 |
| 回桩 | `{"cmd":"dock"}` | 回停靠点 |
| 停止 | `{"cmd":"stop"}` | 立即停 |
| 查状态 | `{"cmd":"stats"}` | 回 `{"stats":{...}}` |
| 改 WiFi | `{"cmd":"wifi","ssid":"..","pass":".."}` | 写 NVS 并重启 |
| 改阈值 | `{"cmd":"thr","warn":70.0,"cut":90.0}` | 写 NVS（见下方限制） |

### 4.3 ⚠ 两个必须知道的限制

1. **阈值下发只存不生效**
   `{"cmd":"thr"}` 会把阈值写进 NVS 并回 ok，但**判温器 judge 目前仍用编译期常量**
   （`judge.c` 里的 70℃/90℃）。也就是说：存下来了，但还没接入判定。日志会明确打印
   `注：judge 目前仍用编译期常量，阈值下发尚未接入判定器`。这是如实标注，不假装已生效。

2. **运动/继电器命令的实际执行端在 F103**
   命令经 UART 转给 F103 执行。F103 若没接或没烧固件，命令会 `ack_to` 超时，
   日志显示 `async cmd ... ESP_FAIL (F103 offline?)`。

---

## 五、协议细节（给二次开发用）

### 5.1 下行（设备 → 网站）二进制帧

格式与 UART 链路完全一致（`A5 5A | type | len_lo len_hi | payload | crc_hi crc_lo`）：

| 类型 | 载荷 | 大小 | 频率 |
| --- | --- | --- | --- |
| 0x01 热像 | 80×60 RGB565，行优先，像素小端 | 9600 B | 5 fps |
| 0x02 状态 | state(u8) + t_max(f32) + station(u8) + relay(u8) + motor(u8) | 8 B | 1 Hz |

`state`：`7` = 已锁定（与 link_proto 的 LINK_STATE_CUTOFF 对齐），`0` = 正常。

### 5.2 上行（网站 → 设备）文本 JSON

见 4.2 表格。设备对未知命令回 `{"ok":false,"msg":"unknown cmd"}`。

### 5.3 带宽

- 热像：9600 B × 5 = 48 kB/s
- 状态：8 B × 1 ≈ 8 B/s
- 合计 < 50 kB/s，普通 2.4G WiFi 毫无压力

---

## 六、NVS 里存了什么

命名空间 `tg_cfg`：

| key | 类型 | 含义 |
| --- | --- | --- |
| `wifi_ssid` | str | WiFi 名（≤32 字节） |
| `wifi_pass` | str | WiFi 密码（≤64 字节） |
| `lock` | u8 | 报警锁定（**跨重启保持**，§3.5 安全要求） |
| `warn_c` | i32 | 预警阈值 ×10（700 = 70.0℃） |
| `cut_c` | i32 | 断电阈值 ×10（900 = 90.0℃） |

> 报警锁定此前一直是桩函数（读永远返回 0，重启就丢），本轮已真正落 NVS。
> 这解决了「过热断电 → 重启 → 锁定清零 → 又能给未降温板子供电」的安全隐患。

---

## 七、排错表

| 现象 | 原因 | 处理 |
| --- | --- | --- |
| 串口无 `WiFi CONNECTED` | SSID/密码错，或 5G 频段 | 只能用 **2.4G** WiFi；核对密码 |
| 反复 `disconnected ... retrying` | 密码错 / 信号弱 / 路由器开了 MAC 过滤 | 看日志里 RSSI；换密码或关过滤 |
| 连上了但网站连不上 | 手机/电脑和设备不在同一网段 | 确认同一路由器；别用访客网络（常隔离） |
| `ws://IP/ws` 报 404 | 端口/路径错 | 路径必须是 `/ws`，端口 80 |
| 页面能开但热像不动 | MAG160 没插或没出帧 | 看串口 `帧=` 行；先解决热像 |
| 热像卡顿 | 信号弱 | 看 RSSI，靠近路由器 |
| 发 wifi 命令后失联 | 新账号错，设备连不上新 WiFi | 用方式 C 擦 NVS 或改源码重烧 |
| `nvs init failed` | NVS 分区异常 | 日志继续跑（配置只在内存），可 `erase-region 0x9000 0x6000` 后重启 |

---

## 八、为什么用 STA 而不是 AP 热点模式

| 方案 | 优点 | 缺点 | 采用 |
| --- | --- | --- | --- |
| **STA（连路由器）** | 手机/电脑和板子在同一局域网，能同时上网；IP 由路由器分配 | 需要有一个 2.4G 路由器 | ✅ 采用 |
| AP（板子开热点） | 无路由器也能连 | 手机连上后无法上网；IP 固定但要切换网络 | ❌ 未采用 |

如果你需要"无路由器也能用"，可以再加 AP 模式（`esp_wifi_set_mode(WIFI_MODE_APSTA)`），
本轮未实现。

---

## 九、编译与烧录注意

1. **分区表变了**：WiFi 版本固件 1.23 MB，超过 IDE 默认 1 MB 单 app 分区，
   已改为自定义 `09-build/app-full/partitions.csv`：factory 4 MB。
   **首次烧新固件必须连带 `partition-table.bin` 一起烧**（`@flash_args` 已包含）。
2. `CONFIG_HTTPD_WS_SUPPORT=y` 必须开启（已加入 `sdkconfig.defaults` 与现有 sdkconfig）。
3. 固件体积：`0x13abe0` 字节，4 MB 分区剩余 69%。

编译结果（2026-12-08）：

```
ESP32: Project build complete.
       thermal_guard_s31_full.bin = 0x13abe0 字节（1.23 MB）
       最小 app 分区 0x400000，剩余 0x2c5420（69%）
```

---

## 十、AP 兜底热点（2026-12-08 新增，无路由器也能用）

STA 连不上路由器（密码错 / 只有 5G / 根本没路由器）时，设备会**自己开热点**：

| 项 | 值 |
| --- | --- |
| SSID | `ThermalGuard-AP` |
| 密码 | `tg12345678` |
| 设备页 | `http://192.168.4.1/` |
| WebSocket | `ws://192.168.4.1/ws` |

工作方式：`WIFI_MODE_APSTA` —— STA 与 AP 同时跑。
- 有路由器 → 优先用 STA（IP 由路由器分配，能上网）
- 无路由器 → 手机/电脑连 `ThermalGuard-AP`，打开 192.168.4.1 照样能用网站
- 两套共用同一个 HTTP/WS 服务端，网站代码无需改动

**典型用法**：AP 连上后，在网站里发 `{"cmd":"wifi","ssid":"..","pass":".."}` 把 STA 账号改对，
设备重启后就能走 STA。

---

## 十一、TF 卡与元件地图（2026-12-08 补齐）

此前 `element_map_load()` 因为**从未注入存储后端**，第一行就失败，
永远走 "element map not found -> region-only alarm mode" 降级。

现在 `net/storage.c` 补齐：

| 项 | 实现 |
| --- | --- |
| 挂载 | SDMMC 4-bit（CLK=IO24 CMD=IO25 D0=IO20 D1=IO21 D2=IO22 D3=IO23）→ `/sdcard` |
| 地图路径 | `/sdcard/map.json`（主）；NVS `map_cache`（回退，§11.4） |
| 写入原子性 | 写 `.tmp` → rename 覆盖（断电不留半文件） |
| 失败处理 | TF 缺失只降级识别为"区域报警"，**不影响保护链** |

串口日志：
```
I STORAGE: TF mounted at /sdcard: <卡名> 15200 MB, 4-bit @ 20000 kHz
I STORAGE: found /sdcard/map.json (1234 bytes)
I APP: element map loaded: 12 items, degraded=0
```

若没插卡：
```
W STORAGE: TF mount failed: ESP_ERR_TIMEOUT -> 元件地图走 NVS 回退/区域报警（保护链不受影响）
```