# 架构变更：屏幕出图改走 SPI（160×120 原生显示）

> 变更日期：2026-12-08
> 依据仓库：<https://github.com/llc-5/STM-ESP-MAG160>（开源参考实现，已实测跑通）
> 影响范围：ESP32 热像管线、F103 显示管线、接线表、使用文档

---

## 一、为什么要改

### 1.1 旧方案的实际表现

| 项 | 旧方案（本工程原实现） | 实测结果 |
| --- | --- | --- |
| 热像来源 | 自写 `thermal_camera.cpp` | USB 主机间歇性 `USB bus empty: 0 devices` |
| 测温 | 自拟线性公式 `raw = 250.3×T + 22822` | 室温读出 **63~67℃**（真值 27℃） |
| 非均匀性校正 | 未实现 | 把固定空间偏置误判成"传感器大偏置"，热点乱跳 |
| 屏幕链路 | UART1 @4.5 Mbps，发 80×60 RGB565（9600 B/帧） | F103 端 ×4 放大上屏，清晰度低 |
| 屏幕内容 | 80×60 放大 + 状态条 | 只有 1/4 原生分辨率 |

### 1.2 参考方案（已实测跑通）

同一块板（ESP32-S31 CB V1.1 + MAG160 + F103 + ILI9341）用参考仓库的固件实测：

```
THERMAL: 温度 max raw=30044 → 27.0℃  min raw=29588 → 25.2℃  fpa=24791
THERMAL: 已发 2010 帧 / 136829 ms ≈ 14.7 fps，单帧 26 ms
THERMAL: ffc=1  seq=2010
```

- MAG160 稳定识别，14.7 fps
- **室温读 27.0℃（准确）**
- FFC 正常
- ESP32→F103 SPI 握手 2010 帧零失败

### 1.3 结论

**硬件没问题，是旧固件实现有问题。** 屏幕沿用参考的 SPI 方案（清晰、已验证）。

---

## 二、改成了什么

### 2.1 数据通路

```
改前：
  MAG160 --USB--> ESP32(自写) --UART1 9600B/帧 80×60 RGB565--> F103(自写) --> ILI9341 ×4 放大

改后：
  MAG160 --USB--> ESP32(参考模块) --SPI 166B/行 ×120行 160×120 8bit索引--> F103(参考模块) --> ILI9341 原生 1:1
                  └ 同时：测温查表 + FFC + 环形坏点剔除 + 温度叠加进图像

保留：
  ESP32 <--UART1(IO38/IO13)--> F103   控制命令 / 状态上报 / 按键事件（不变）
```

**关键点**：显示走 SPI，控制仍走 UART，两条链路并存，互不冲突。

### 2.2 ESP32 侧改动

| 文件 | 动作 | 说明 |
| --- | --- | --- |
| `main/disp/thermal_preview.c` | **新增**（移植） | 参考实现原样移植：USB Host 取流、测温查表、FFC、伪彩索引、温度叠加、旋转、SPI 发送、READY 握手、按键切方向（IO56） |
| `main/disp/thermal_preview.h` | **新增** | 对外只暴露 `thermal_run()` + `thermal_get_hotspot()` |
| `main/disp/temp_lut.h` | **新增**（移植） | 温度双线性查表 T(raw, fpa)，单位 0.01℃ |
| `main/disp/link_proto_spi.h` | **新增**（移植） | SPI 显示协议（改名避免与 UART 的 `link_proto.h` 冲突） |
| `main/disp/temp_glyphs*.h` | **新增**（移植） | 温度数字点阵 |
| `main/main.cpp` | **修改** | ① 热像源换成 `thermal_get_hotspot()`；② `app_main` 里用任务跑 `thermal_run()`；③ 删除 UART 热像推送与 80×60 伪彩缓冲；④ 1 Hz 日志改为 `t_max/t_min/fps/ffc` |
| `main/thermal/thermal_camera.cpp` | **停止参与编译** | USB Host 全局只有一个实例，两套同时装会冲突 |
| `09-build/app-full/main/CMakeLists.txt`<br>`01-host-esp32s31/main/CMakeLists.txt` | **修改** | 源文件换成 `disp/thermal_preview.c`，加 `disp` include 与 `esp_driver_spi` 依赖 |

**保留下来的本工程能力**（未动）：状态机、判温、保护链、音频（麦克风/扬声器）、摄像头、命令异步队列、看门狗、断流限速。

### 2.3 F103 侧改动

| 文件 | 动作 | 说明 |
| --- | --- | --- |
| `User/spidisplay/spi_display.c` | **新增**（由参考 `main.c` 改造） | SPI2 从机 + DMA1_Channel4 收 166 B/包、magic/异或校验、查调色板、原生 1:1 写屏。拆成 `spi_display_init()` + `spi_display_poll()` |
| `User/spidisplay/spi_display.h` | **新增** | 接口声明 |
| `User/spidisplay/ili9341.c/.h` | **新增**（移植） | ILI9341 驱动（PA0=RES PA1=CS PA2=DC PA5=SCK PA7=SDI PA4=背光） |
| `User/spidisplay/palette_table.h` | **新增**（移植） | 256 色铁红调色板（254=最高温亮橙，255=最低温青） |
| `User/spidisplay/mode_glyphs.h` | **新增**（移植） | 24×24「铁红」字模 |
| `User/spidisplay/delay.c/.h` | **新增**（移植） | 延时 |
| `User/spidisplay/link_proto_spi.h` | **新增**（移植） | 与 ESP32 侧逐字一致的协议头 |
| `User/main.c` | **修改** | ① `app_init` 改调 `spi_display_init()`；② `app_loop` 第 5 步改调 `spi_display_poll()`；③ 移除旧 `display_*` 调用（两套 LCD 驱动会抢同一组 PA 口） |
| `MAG160/Project.uvprojx` | **修改** | 加入 3 个新源文件 + `.\User\spidisplay` 头文件路径 |

**保留**：按键、继电器、电机、protect、link（UART 控制）、timebase。

### 2.4 与参考实现的 3 处必要差异（都是集成需要，不改算法）

| # | 差异 | 原因 |
| --- | --- | --- |
| 1 | `main()` + `while(1)` → `spi_display_init()` + `spi_display_poll()` | F103 还要跑按键/继电器/电机/看门狗，不能把整个 MCU 交给显示循环 |
| 2 | 去掉 `IWDG_*` 初始化与喂狗 | 本工程看门狗由 protect 模块统一管理，再开一处会节奏冲突导致误复位 |
| 3 | `poll()` 收不到整包立即返回（不阻塞） | 不能拖慢主循环；ESP32 侧 READY 握手自带节流 |

ESP32 侧另加了一个**只读** API `thermal_get_hotspot()`，把参考模块算好的热点温度（0.01℃）+ 坐标 + 帧数 + fps 暴露给本工程的判温/保护链；不改参考的任何温算与滤波逻辑。

---

## 三、顺带修掉的问题

### 3.1 测温：查表 + FFC 取代自拟公式

| 项 | 旧 | 新 |
| --- | --- | --- |
| 温度换算 | 线性公式，室温读 63~67℃ | `temp_lut.h` 双线性查表 T(raw, fpa)，室温读 **27℃** |
| 非均匀性 | 无校正 | 上电 FFC（参考帧均值）+ 每 `FFC_INTERVAL_MS` 一次 |
| 坏点 | 自写"孤立坏点剔除" | 参考的 `th_find_extremes()`：9 邻域均值 + `DIFF_LIMIT=600` 剔除 + 裁边 14 px |

> 旧日志里 `raw[min/max/p50/p90/p995] outlier disc reconn` 那组诊断字段是为排查"27℃ 读成 67℃"加的，
> 换成查表 + FFC 后不再需要，已从 1 Hz 日志中移除。新日志：
> ```
> [THERMAL] state=IDLE frames=120 t_max=27.03C t_min=25.12C @(14,104) fps=14.7 stream=ON ffc=DONE
> ```

### 3.2 USB Host 配置

参考用 `intr_flags = ESP_INTR_FLAG_LEVEL1`，旧代码是 `0`。新代码用参考值。

---

## 四、屏幕现在长什么样

| 方向 | 源画幅 | 显示区域 | 顶部留白 |
| --- | --- | --- | --- |
| 0° / 180° | 160×120 | **160×120 @ (40,70)** 原生 1:1 居中 | 70 px |
| 90° / 270° | 120×160 | **120×160 @ (60,40)** 原生 1:1 居中 | 40 px |

- 顶部黑色留白区居中显示中文「铁红」（24×24 点阵）
- 温度数字与十字由 **ESP32 叠加在图像里**（不再有独立状态条）
- 按一下 IO56 的按键，画面在 0°→90°→180°→270° 循环

---

## 五、性能预期

| 环节 | 参数 |
| --- | --- |
| 收包 | 166 B @ 8 MHz ≈ 166 µs/行 |
| 写屏 | 320 B @ 18 MHz ≈ 142 µs/行 |
| 单帧 | ≈ 46 ms（120 行），**约 20 fps** |
| 热像源 | 15 fps |
| 结论 | 链路快于源帧率，不会因链路慢丢帧 |

参考实现实测单帧 26 ms（ESP32 侧发送耗时），整机 14.7 fps。

---

## 六、编译验证结果（2026-12-08）

### ESP32

```
Project build complete.
thermal_guard_s31_full.bin binary size 0x82bd0 bytes (536 KB)
Smallest app partition is 0x100000 bytes. 0x7d430 bytes (49%) free.
```

### F103

```
0 Error(s), 0 Warning(s)
Program Size: Code=10860 RO-data=2260 RW-data=148 ZI-data=15212
```

> 说明：ZI-data 15212 + RW 148 ≈ 15.1 KB，F103CBT6 有 20 KB SRAM，余量约 5 KB 给栈与堆，
> 链接通过；若后续加功能需注意内存。

### 烧录状态

**本轮按用户要求只编译、不烧录。**

---

## 七、烧录后怎么验证

| 步 | 看什么 | 期望 |
| --- | --- | --- |
| 1 | ESP32 串口 | `MAG160 热成像 -> STM32` 标题 + `USB Host 已就绪` |
| 2 | ESP32 串口 | `帧=30 fpa=xxxxx ffc=1`（说明取流正常） |
| 3 | ESP32 串口 | `第一帧已送达 STM32（120 行 × 166 字节，耗时 xx ms）` |
| 4 | ESP32 串口 | `已发 15 帧 / xxx ms ≈ 14.x fps` |
| 5 | **屏幕** | 出现彩色热像，顶部有「铁红」字样，图像中央有温度数字与十字 |
| 6 | 按 IO56 按键 | 画面旋转 90° |
| 7 | 放一个热源（如打火机远处） | 图像出现亮点，数字温度上升 |

若第 2 步无 `帧=` 行：USB-A 没供电或数据线只供电不传数据。
若第 3 步出现 `发帧中断: ... STM32 未就绪`：SPI 四根线接错或 F103 没烧新固件。

---

## 八、风险与遗留

| # | 项 | 说明 |
| --- | --- | --- |
| 1 | 未实机烧录验证 | 本轮只编译；需烧 ESP32 + F103 两端才能确认屏幕出图 |
| 2 | 旧 `thermal_camera.cpp` 保留但停编译 | 留作对照；确认新方案稳定后可删除 |
| 3 | 旧 `display.c` 保留但不再初始化 | 同样留作对照；两套 LCD 驱动不能同时跑 |
| 4 | 状态条消失 | 温度改由 ESP32 叠加进图像；继电器/模式状态不再显示在屏幕上（仍可在 ESP32 串口日志看） |
| 5 | 屏幕旋转按键占用 IO56 | 与 DVP 摄像头排共用引脚；摄像头座空着才可用 |
| 6 | 网站实时画面仍不支持 | 热像索引现走 SPI，需另做分片镜像才能给网站 |
