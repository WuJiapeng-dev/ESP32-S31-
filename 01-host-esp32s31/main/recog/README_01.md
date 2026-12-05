# 模块 01 · 3.1 OV2640 采集与 AI 元器件识别 —— 交付说明

> 模块号：**01**；大纲章节：§3.1 / §11.1（element_map）/ §11.4（存储）/ §7.14；提示词：`docs/提示词/01-3.1-OV2640识别.md`
> 交付日期：Final-2026-12-05

## 1. 交付物清单

| 文件 | 说明 |
| --- | --- |
| `01-host-esp32s31/main/recog/element_map.h` | 地图契约接口：JSON 编解码、CRC32、存储 HAL（TF/NVS）、识别状态机、视觉上传 HAL |
| `01-host-esp32s31/main/recog/element_map.c` | 实现：§11.1 JSON 序列化/解析、CRC32、**原子落盘 tmp→rename→NVS**、TF 缺失回退 NVS 缓存、识别流程状态机（预览→拍照→上云→核对→确认锁定→切回热像）、降级 |
| `00-shared/test/test_element_map.c` | 单测（12 组 69 项断言） |
| `09-build/selftest-01/` | 真机自测固件 |
| `docs/evidence/01/` | 主机 + 真机日志 |

## 2. 本模块接线表（§17 板载 DVP 18pin 座，不占 P1）

| 信号 | GPIO | 备注 |
| --- | --- | --- |
| SCCB SDA | **IO0** | 与 ES8389 I2C **共用总线**（地址不同不冲突） |
| SCCB SCL | **IO1** | 同上 |
| D0–D7 | **IO46–IO53** | 8 位并口数据 |
| PCLK | **IO54** | 像素时钟 |
| VSYNC | **IO56** | 场同步 |
| HSYNC | **IO57** | 行同步 |
| PWDN | **IO42** | 掉电控制 |
| RESET | **IO60** | 与 LCD_RST 同网络 |
| LED_EN | 悬空 | R45 NC |

> **引脚无偏差**，全部按 §17。本模块交付为**地图/流程/存储层**（纯逻辑 + HAL 抽象，已单测）；
> OV2640 DVP 寄存器级驱动与 HTTPS 上传为硬件/网络 HAL 实现位，接口已固定（`vision_hal_t` / `map_store_hal_t`）。

## 3. 契约实现对照

| §契约 | 实现 | 单测 |
| --- | --- | --- |
| §11.1 element_map JSON 字段 | `element_map_to_json()` 输出 `{ver,img_w,img_h,items[{id,ref,name,cat,bbox}]}` | 测 1 |
| §11.1 cat 枚举名（regulator/ic/…） | 复用 `contract.h` `element_cat_to_str()` | 测 1（`"cat":"regulator"`） |
| §11.1 bbox 为 VGA 640×480 像素 | 序列化/校验按 640×480 边界 | 测 1、12 |
| **§11.4 原子落盘** | `write_tmp → rename → NVS(ptr/crc/cache)` 显式顺序 | 测 5（`order: 1 2 3`） |
| §11.4 NVS 只存指针 + CRC | `map_ptr`=路径、`map_crc`=CRC32 | 测 5 |
| §11.4 TF 缺失回退 NVS 小缓存 | `element_map_load()` 两级回退 | 测 6 |
| §3.1 确认后锁定地图 | `recog_on_confirm()` 仅 `WAIT_CONFIRM` 可锁定 | 测 8、10 |
| §3.1 清晰度预筛**仅提示不作硬判据** | 低清晰度**不阻断**上传，只置 `laplacian_ok=0` | 测 9 |
| §3.1 核对不符重新识别 | `recog_on_reidentify()` → PREVIEW + retry++ | 测 10 |
| §7.14 无缓存且断网 → 降级 | `recog_on_upload_failed()` → `degrade=1` | 测 7、11 |
| §3.1 图片 token 上限 384 / 分区 2–4 张 | `VISION_MAX_TOKENS=384`、`VISION_MAX_REGIONS=4` | 常量 |

## 4. 自验证证据

### 4.1 主机单测（`docs/evidence/01/host-tests.log`）

```
=== 模块 01 元件地图单测 ===
1. JSON 序列化符合 §11.1 结构
   json(267) = {"ver":1,"img_w":640,"img_h":480,"items":[
     {"id":1,"ref":"U3","name":"LDO","cat":"regulator","bbox":[100,120,80,60]},
     {"id":2,"ref":"R7","name":"10k","cat":"resistor","bbox":[300,200,20,10]},
     {"id":3,"ref":"C12","name":"100uF","cat":"capacitor","bbox":[500,400,40,40]}]}
5. 原子落盘：tmp -> rename -> NVS(ptr/crc/cache)
   order: 1 2 3  (1=write_tmp 2=rename 3=nvs_set)
6. TF 缺失 -> NVS 小地图缓存回退   degraded=0 item_count=3
9. 清晰度预筛仅提示  low laplacian: state=3 laplacian_ok=0   ← 不阻断上传
10. 重新识别  after reidentify: state=1 retry=1
11. 上云失败  state=6 degrade=1 reason=network unreachable
=== 通过 69 / 失败 0 ===
HOST TESTS: ALL PASS（08:59 + 02:27 + 03:183 + 05:71 + 04:69 + 01:69 = 478 项）
```

### 4.2 真机（`docs/evidence/01/element-map-selftest-pass.log`）

```
I (837) SELFTEST01: === 模块 01 元件地图单测开始（真机）===
   json(267) = {"ver":1,"img_w":640,"img_h":480,"items":[...]}
   order: 1 2 3
   degraded=0 item_count=3
   state=6 degrade=1 reason=network unreachable
=== 通过 69 / 失败 0 ===
I (1027) SELFTEST01: SELFTEST01 RESULT=PASS
```

**主机与真机 69/69 一致，JSON 字节级符合 §11.1。**

## 5. 已知问题与修复清单

| # | 问题 | 处理 |
| --- | --- | --- |
| 1 | `element_map_t` 约 11 KB，栈上分配会崩（模块 03 已实测 `Stack protection fault`） | 本模块所有函数**只接受调用方提供的指针**；单测用静态 `g_map` |
| 2 | 直接 `fopen/fwrite` 落盘断电会留半文件 | 实现 `tmp → rename` 原子替换；单测断言 `order: 1 2 3` |
| 3 | TF 拔出后无地图 → 无法定位元件 | NVS 小缓存回退（§11.4），测 6 验证 `degraded=0 item_count=3` |
| 4 | 清晰度预筛若做成硬判据会误拒可识别图片（§3.1 明确要求仅提示） | 只置 flag 不阻断；测 9 验证低清晰度仍进入 UPLOADING |
| 5 | 解析器手写（不引入 cJSON，保持 F103/主机可移植） | 只认契约字段；ver≠1、缺 bbox/ref、bbox 越界全部拒绝（测 3） |
| 6 | NVS CRC 不符时曾直接判加载失败 | 视为地图损坏并**回退 NVS 缓存**，而不是直接降级 |

## 6. 未完成项（需硬件/网络资产）

| 项 | 原因 | 接口就绪度 |
| --- | --- | --- |
| OV2640 DVP 寄存器级驱动 + VGA/QQVGA 双流 | 需相机模组实测（当前未插 OV2640） | HAL 接口固定，替换实现即可 |
| HTTPS + deepseek-flash 上传 + base64 | 需 WiFi 凭证与 API Key（**NVS 配置，禁写死**） | `vision_hal_t::post_image_and_get_json` 已定义 |
| 拉普拉斯方差计算 | 需真实帧 | 阈值常量 `VISION_LAPLACIAN_HINT` 已定，算法为纯图像运算 |

## 7. 下一步

01 门禁：地图契约 / 原子存储 / 回退 / 识别流程 / 降级 **全部通过（主机+真机 69/69）**。
进入 **06（主状态机）**——集大成模块，把 01–08 串起来。
