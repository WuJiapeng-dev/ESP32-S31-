# 模块 05 · 3.5 断电保护 —— 交付说明

> 模块号：**05**；大纲章节：§3.5 / §11.1 / §11.2 / §11.6 / §6 / §17；提示词：`docs/提示词/05-3.5-断电保护.md`
> 交付日期：Final-2026-12-05

## 1. 交付物清单

| 文件 | 说明 |
| --- | --- |
| `01-host-esp32s31/main/protect/power_manager.h` | **PowerManager 接口**：`power_state_t`（权威状态）、`power_config_t`（阈值集中）、`power_action_t`、`power_result_t`、`power_hal_t`（硬件注入） |
| `01-host-esp32s31/main/protect/power_manager.c` | **核心状态迁移**：闭合/断开/锁定/急停/自关机/复位/链路故障/高温拒闭/断电顺序 |
| `02-slave-stm32f103/User/protect/protect.h/.c` | **F103 执行端**（模块 07 已交付，本模块统筹）：继电器 PB5 / 负载开关 PB6 / fail-safe |
| `00-shared/test/test_power_manager.c` | 状态×指令矩阵单测（15 组 71 项断言） |
| `09-build/selftest-05/` | 真机自测固件 |
| `docs/evidence/05/` | 主机 + 真机单测日志 |

## 2. 本模块接线表（执行端在 F103，S31 只发令+监督）

| 信号 | 引脚 | 电平 / 备注 |
| --- | --- | --- |
| 继电器 IN | **F103 PB5** | **低电平吸合**；上电默认高=断开（§3.5 常开，被测板不带电） |
| 负载开关 EN | **F103 PB6** | **高=通**；上电默认低=断（禁止移动） |
| 到站传感器 | F103 PB7 | 一期预留不装 |
| S31 深睡/总负载监督 | **S31 IO12** | 一期自关机语义：断总负载 + deep sleep |
| 链路 | S31 IO38/IO13 ↔ F103 PA9/PA10 | cmd + 0x04 ack + 200ms×3 重发（§11.6） |

> **引脚无偏差**，全部按 §17 落值。S31 侧**不直接驱动**继电器/负载开关 GPIO（§17 执行端移交）。

## 3. 契约实现对照

| §契约 | 实现 | 单测验证 |
| --- | --- | --- |
| §3.5 继电器常开、上电默认断开 | `power_init()` relay_closed=0，不下发任何闭合命令 | 测 1 |
| §3.4 闭合需二次确认 | `POWER_ACT_ARM` + `confirmed=false` → `POWER_REJECTED_NO_CONFIRM` | 测 2 |
| §3.5 锁定态拒绝闭合 | `st->locked` → `POWER_REJECTED_LOCKED` | 测 4 |
| §3.5 复位后 ≥70 ℃ 拒闭 | `power_refuse_arm()`，NaN 哨兵不误拒 | 测 5 |
| §3.5 手动断开不锁定 | `POWER_ACT_DISARM` → locked 不变 | 测 6 |
| §3.5 报警断电进 CUTOFF 锁定 | `POWER_ACT_ALARM_CUTOFF` → locked=1 | 测 7 |
| **§3.5 断电顺序：先断被测板再切电机** | `cutoff_both()` seq 1=继电器、2=电机 | 测 7 `order: relay motor` |
| §3.5 急停任何状态有效 | `power_on_estop()` 不受 locked 限制 | 测 8（含锁定态） |
| §11.2 链路故障预防性断电 | `power_on_link_fault()` → CUTOFF | 测 9 |
| **§3.4/§3.5 自关机顺序** | 断被测板 → 切电机 → IO12 断总负载 → deep sleep | 测 10 `shutdown order: relay motor sleep` |
| §11.2 "已闭合"/"已断开" 幂等 | `POWER_OK_ALREADY` | 测 11 |
| §11.1 状态帧 relay/motor_pwr 位 | `power_fill_status_bits()` | 测 12 |
| §3.5 关闭移动不触发继电器 | 电机电源独立 | 测 13 |
| §11.6 ack 超时×3 → 链路故障 | `POWER_REJECTED_LINK` | 测 14 |
| §11.8 事件映射 | `power_action_to_event()` | 测 15 |

## 4. 自验证证据

### 4.1 主机单测（`docs/evidence/05/host-tests.log`）

```
=== 模块 05 断电保护单测 ===
2. 闭合继电器需二次确认
   arm without confirm -> 3 (expect REJECTED_NO_CONFIRM=3)
   arm with confirm -> 0
4. 锁定态拒绝闭合
   arm while locked -> 1 (expect REJECTED_LOCKED=1)
5. 复位后 >=70 ℃ 拒闭
   arm at 75 C -> 2 (expect REJECTED_HOT=2)
7. 报警断电：锁定 + 先断被测板再切电机
   order: relay motor
8. 急停任何状态有效（含锁定态）
   estop while locked -> 0
10. 自关机：需确认 + 断被测板→切电机→deep sleep
   shutdown order: relay motor sleep
11. 幂等
   arm twice -> 5 (expect OK_ALREADY=5)
12. 复位清锁定 + 状态帧位
   status bits after reset: relay=0 motor=0
14. 硬件下发失败 -> REJECTED_LINK
   arm with relay hw failure -> 4 (expect REJECTED_LINK=4)
=== 通过 71 / 失败 0 ===
HOST TESTS: ALL PASS（08:59 + 02:27 + 03:183 + 05:71 = 340 项）
```

### 4.2 真机单测（`docs/evidence/05/power-selftest-pass.log`）

```
I (836) SELFTEST05: === 模块 05 断电保护单测开始（真机运行）===
...（同上 15 组输出）
=== 通过 71 / 失败 0 ===
I (1046) SELFTEST05: SELFTEST05 RESULT=PASS
```

**主机与真机 71/71 一致。**

## 5. 已知问题与修复清单

| # | 问题 | 处理 |
| --- | --- | --- |
| 1 | **断电顺序易写反**（先切电机再断被测板会让被测板在断电窗口内继续发热） | `cutoff_both()` 显式 seq 1=继电器、2=电机；单测断言 `order: relay motor` |
| 2 | **自关机顺序**必须"断被测板→切电机→IO12→deep sleep"，否则 deep sleep 前电源未断干净 | 测 10 断言 `order: relay motor sleep` |
| 3 | **NaN/-273 无效温度被误判为"高温拒闭"**（`NaN >= 70` 恒 false 但 `-273 > -100` 检查仍需显式） | `power_refuse_arm()` 先判 `t_max > -100`，无有效温度不拒闭 |
| 4 | 急停若加 locked 门槛会违反"任何状态有效"（§3.5/§7.15） | `POWER_ACT_ESTOP` 不做 locked 检查；测 8.2 验证锁定态仍可急停 |
| 5 | 硬件 ack 失败时若只记日志会造成"状态以为已闭合、实际未闭合" | 失败即返回 `POWER_REJECTED_LINK` 且**不更新状态**（测 14） |

## 6. 对下游模块的接口约束

- **执行端不在 S31**：继电器/负载开关由 F103 落 PB5/PB6；S31 的 `power_hal_t` 回调须由模块 06 用 §11.1 链路实现（cmd + ack）。
- **§11.1 cmd 1–12 不含"继电器闭合/断开"命令**：本模块不新增 cmd 号（契约不得发明）。继电器动作经 F103 侧 `protect` 执行 + 状态帧 `relay` 位回读；若后续确需显式执行指令，须走 §11 契约变更流程（主机+从机+§11 同步）。
- S31 侧自关机 = 断总负载（IO12）+ `esp_deep_sleep_start()`，**软锁存硬件一期不装**（§17）。

## 7. 下一步

05 门禁通过（主机+真机 71/71）。进入 **04（语音）**。
