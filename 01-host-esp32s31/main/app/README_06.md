# 模块 06 · 3.6 主状态机 —— 交付说明

> 模块号：**06**；大纲章节：§11.2 状态机分支表 / §11.8 事件总线 / §10；提示词：`docs/提示词/06-3.6-主状态机.md`
> 交付日期：Final-2026-12-05

## 1. 交付物清单

| 文件 | 说明 |
| --- | --- |
| `01-host-esp32s31/main/app/app_state.h` | 主状态机接口：9 状态、`app_ctx_t`、`app_hal_t`（动作注入）、`app_evt_queue_t`（§11.8） |
| `01-host-esp32s31/main/app/app_state.c` | **§11.2 全 13 条分支实现** + §11.8 事件队列 + 主循环超时检查 |
| `00-shared/test/test_app_state.c` | 分支表单测（15 组 123 项断言，B1–B13 每条独立） |
| `09-build/selftest-06/` | 真机自测固件 |
| `docs/evidence/06/` | 主机 + 真机日志 |

**本模块无 GPIO**：所有执行动作经 `app_hal_t` 注入（由集成层经 §11.1 链路下发 F103）。

## 2. §11.2 分支表逐条实现对照

| 编号 | §11.2 原文要点 | 实现 | 单测证据 |
| --- | --- | --- | --- |
| **B1** | CUTOFF 复位后留当前工位进 WAIT_ARM，不重新 MOVE；MOVE 仅 IDLE/WAIT_ARM 触发 | `app_on_reset()` / `app_cmd_move_to_station()` | `state=WAIT_ARM station=3 locked=0`，无 cmd1 发出 |
| **B2** | MOVE 超时 10 s → 停电机、回前态、播"到站失败" | `app_tick()` + `app_on_dock_fail(TIMEOUT)` | `state=IDLE speak=到站失败`，STOP 已发 |
| **B3** | 基准帧比对失败 → 停电机、回前态、屏显+语音"停靠偏移请核对"，**不自动进 MONITOR** | `app_on_dock_fail(BASEFRAME_MISMATCH)` | `state=IDLE speak=停靠偏移请核对`，迁移日志无 MONITOR |
| **B4** | pending 超时 10 s 清除并播"确认超时"；无 pending 说确认播"无待确认项" | `app_tick()` + `app_on_confirm()` | 9999ms 不超时 / 10000ms 清除；`speak=无待确认项` |
| **B5** | 识别失败重试 2 次 → 有缓存用缓存 / 无缓存降级，不阻塞保护链 | `app_on_recog_result()` | `recog_req=3`（精确 2 次重试）→ `degrade=1` → 回 IDLE |
| **B6** | 测温链路故障 → ALARM（播"测温链路故障"）→ CUTOFF | `app_on_link_fault()` | `state=CUTOFF locked=1 speak=测温链路故障`，ALARM 先于 CUTOFF |
| **B7** | MONITOR 说闭合播"已闭合"；WAIT_ARM 说断开播"已断开" | `app_apply_voice_command()` | `relay_calls=0`，播报正确 |
| **B8** | 手动 MOVE 中新运动命令覆盖旧的（最新优先），停止清空 | `app_apply_voice_command()` 运动分支 | `cmds: 4 6 5`（最后 BACKWARD=5 生效） |
| **B9** | MOVE 期间屏蔽非停止命令；急停任何状态有效 → CUTOFF | `app_apply_voice_command()` + `app_on_key(ESTOP)` | MOVE 中 forward 被拦；锁定态急停仍断继电器+电机 |
| **B10** | 重启回 IDLE；NVS locked 置位则直接 CUTOFF | `app_init()` | `locked boot: state=CUTOFF locked=1` |
| **B11** | 长按 → F103 本地重初始化；锁定态同时清锁定回 WAIT_ARM | `app_on_key(LONG)` | `reinit=1 state=WAIT_ARM locked=0` |
| **B12** | 复位后 ≥70 ℃ 拒闭，降温后自动恢复 | 06 侧保证"确认→MONITOR"路径；高温拒绝由 05 `power_apply` 判定 | 状态正确 + relay=1；05 侧测 5 覆盖拒闭 |
| **B13** | 报警瞬间存多帧快照（前 1–2 + 后 1–2），TF 失败不阻塞 | `do_snapshot(before/after)` | `before=2 after=2 state=CUTOFF` |

**另**：§11.8 事件队列"满时只丢最旧 EVT_FRAME_RX，其余事件不丢"单测断言 `dropped_other=0`。

## 3. 自验证证据

### 3.1 主机单测（`docs/evidence/06/host-tests.log`）

```
===== SUMMARY =====
  test_app_state     : === 通过 123 / 失败 0 ===
  test_audio         : === 通过  69 / 失败 0 ===
  test_element_map   : === 通过  69 / 失败 0 ===
  test_judge         : === 通过 183 / 失败 0 ===
  test_link_proto    : === 通过  59 / 失败 0 ===
  test_power_manager : === 通过  71 / 失败 0 ===
  test_thermal_optics: === 通过  27 / 失败 0 ===
HOST TESTS: ALL PASS        （合计 601 项断言）
```

### 3.2 真机（`docs/evidence/06/appstate-selftest-pass.log`）

```
I (836) SELFTEST06: === 模块 06 主状态机全分支表（真机）===
B1  after reset: state=WAIT_ARM station=3 locked=0
B2  after timeout: state=IDLE speak=到站失败
B3  state=IDLE speak=停靠偏移请核对
B4  after timeout: pending=0 ; confirm without pending: speak_len=15
B5  after 3 failures: state=IDLE degrade=1 recog_req=3
B6  state=CUTOFF locked=1 speak=测温链路故障
B8  cmds: 4 6 5
B10 locked boot: state=CUTOFF locked=1
B11 after long press: reinit=1 state=WAIT_ARM locked=0
B13 before=2 (alarm) speak_has_ref=1 ; after=2 state=CUTOFF
=== 通过 123 / 失败 0 ===
I (1076) SELFTEST06: SELFTEST06 RESULT=PASS
```

## 4. 已知问题与修复清单

| # | 问题 | 处理 |
| --- | --- | --- |
| 1 | 状态迁移若散落各处会导致分支表无法验证 | 统一 `app_transition()` 入口，记录 `transition_log[]` 供单测断言"MONITOR 从未进入"（B3） |
| 2 | pending 用 `start_ms==0` 判"未开始"不可靠（`now_ms` 可为 0） | 与 03 一致，用独立 `pending != PENDING_NONE` 判定 |
| 3 | B5 重试若无上限会无限请求 | `recog_retry < 2` 精确控制为 2 次（单测断言 `recog_req=3`：1 次初始 + 2 次重试） |
| 4 | 急停若走"先检查 locked"逻辑会违反"任何状态有效" | `KEY_EVT_ESTOP` 分支无任何前置检查，直接断电 |
| 5 | 事件队列满时若直接拒收新关键事件会丢告警 | 关键事件优先，只丢 EVT_FRAME_RX（单测 `dropped_other=0`） |
| 6 | `DISP_MODE_*` 常量定义在 F103 头，S31 侧不应依赖 | 在 S31 侧本地定义同名常量并注明与 F103 `display_mode_t` 数值一致 |

## 5. 集成说明（如何把 01–08 接起来）

本模块的 `app_hal_t` 就是集成点，由 `main.c`（集成层，未在自测固件中启用）绑定到真实实现：

| HAL 回调 | 绑定到 |
| --- | --- |
| `relay_set` / `motor_power_set` | 05 `power_manager`（内部经 §11.1 链路发令 F103 落 PB5/PB6） |
| `send_cmd` | 08 `GpioLink::SendCommand()`（cmd 1–12，seq+ack 200ms×3） |
| `speak` | 04 `audio_speak()` |
| `display` | 08 链路状态帧 + F103 `display_draw_status()` |
| `camera_preview` / `recog_request` | 01 `recog_*` |
| `snapshot_alarm` | 01 快照落盘（TF 优先，失败回退 flash，不阻塞） |
| `nvs_set_locked` / `nvs_get_locked` | NVS `lock/locked`（§11.4 键名固定） |
| `f103_reinit` | 08 链路重启 + 07 显示重初始化 |

## 6. 下一步

06 门禁通过（§11.2 全 13 条分支，主机+真机 123/123）。进入 **09（标定工具）**。
