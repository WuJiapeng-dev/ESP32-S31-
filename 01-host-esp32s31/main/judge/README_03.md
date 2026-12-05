# 模块 03 · 3.3 异常判定 —— 交付说明

> 模块号：**03**；大纲章节：§3.3 / §11.1 / §11.2 / §11.3 / §6；提示词：`docs/提示词/03-3.3-异常判定.md`
> 交付日期：Final-2026-12-05

## 1. 交付物清单

| 文件 | 说明 |
| --- | --- |
| `01-host-esp32s31/main/judge/judge.h` | 判定接口：`judge_config_t`（全部阈值集中，NVS 可调）、`judge_state_t`、`judge_hit_t`、`judge_affine_t` |
| `01-host-esp32s31/main/judge/judge.c` | **判定实现**：双阈值 + 单帧尖峰 + 坐标匹配（外扩/面积最小/最近/兜底）+ 仿射 + 链路故障 + 高温拒闭 |
| `00-shared/test/test_judge.c` | 单测（10 组 183 项断言），主机与真机双跑 |
| `09-build/selftest-03/` | 真机自测固件 |
| `docs/evidence/03/` | 主机单测日志 + 真机单测日志 |

**本模块无 GPIO 引脚**（纯算法 + 状态机），不涉及 §17 落值。

## 2. 契约实现对照

| §契约 | 实现位置 | 说明 |
| --- | --- | --- |
| §3.3 ≥70 ℃ 持续 ≥3 s → 报警 | `judge_feed()` 第 3 段 | `warn_active` 标志计时（不用 time==0 判定，避免 t=0 误判） |
| §3.3 ≥90 ℃ 连续 2 帧 | `judge_feed()` 第 1 段 | `cut_streak >= cut_consecutive` |
| §3.3 "3 帧中 2 帧" 变体 | `judge_feed()` 第 1 段 | `cut_hist[3]` 滑动窗口求和 ≥2 |
| §3.3 单帧 ≥90 ℃ 尖峰只记日志 | `judge_feed()` 第 2 段 | 返回 `JUDGE_SPIKE_LOGGED`，`spike_count` 累加，不脱扣 |
| §11.3 统一中间坐标系 160×120 | `judge_affine_apply()` | 3×3 仿射 H 把 VGA 坐标变换到热像坐标 |
| §11.3 bbox 外扩 2 px 命中 | `judge_match_hotspot()` 判据 1 | `expand_px` 可配 |
| §11.3 多命中取面积最小 | `judge_match_hotspot()` 判据 1 | 逐项比较 `area` |
| §11.3 无落入取最近 ≤8 px | `judge_match_hotspot()` 判据 2 | `nearest_max_px` 可配 |
| §11.3 否则兜底播报 | `judge_match_hotspot()` 返回 false | `hit->matched=0` |
| §11.2 link_fault → ALARM→CUTOFF | `judge_link_fault()` + `judge_result_to_event()` | 与超温同路径映射到 `EVT_ALARM` |
| §6 阈值 NVS 可调（cfg/thr_warn/thr_cut） | `judge_set_config()` | 改阈值后重置计时，即时生效 |
| §3.5 复位后 ≥70 ℃ 拒闭 | `judge_refuse_arm()` | 内联判定 |
| §11.8 事件总线 | `judge_result_to_event()` | WARN/CUT/LINK_FAULT → `EVT_ALARM`；SPIKE → `EVT_LOG_REC` |

## 3. 自验证证据

### 3.1 主机单测（x86_64 clang，`docs/evidence/03/host-tests.log`）

```
=== 模块 03 异常判定单测 ===
1. ≥70 ℃ 持续 ≥3 s -> WARN
   t=3000ms t_max=75.0 -> 2 (expect WARN=2)
3. ≥90 ℃ 连续 2 帧 -> CUT
   frame1=1 frame2=3 (expect SPIKE then CUT)
4. 3 帧中 2 帧 ≥90 ℃ -> CUT
   r= 1 0 3
5. 单帧 ≥90 ℃ 尖峰只记日志不脱扣
   spike=1 next=0 spike_count=1
6. 坐标匹配（§11.3 判据逐条）
   affine: VGA(140,140) -> thermal(35.00,35.00)
   6.2 hit at thermal(35,35) -> HIT R2
   6.3 hit at thermal(42,35) expand=2 -> HIT R2
   6.4 hit at thermal(43,35) -> HIT U1
   6.5 hit at thermal(142,107) -> HIT C3
   6.6 hit at thermal(5,5) -> MISS (expect MISS)
=== 通过 183 / 失败 0 ===
HOST TESTS: ALL PASS   （08: 59 项 + 02: 27 项 + 03: 183 项）
```

### 3.2 真机单测（ESP32-S31，`docs/evidence/03/judge-selftest-pass.log`）

```
I (835) SELFTEST03: === 模块 03 异常判定单测开始（真机运行）===
...
=== 通过 183 / 失败 0 ===
I (1005) SELFTEST03: SELFTEST03 RESULT=PASS
```

**主机与真机结果一致（183/183），证明判定逻辑在 RISC-V 与 x86 上行为相同。**

## 4. 已知问题与修复清单

| # | 问题 | 处理 |
| --- | --- | --- |
| 1 | **判定顺序错误**：原实现先判 ≥70 ℃ 持续路径、后判单帧尖峰，导致首帧 ≥90 ℃ 被持续路径吞掉、`spike_count` 永不累加 | 调整为"≥90 ℃ 连续 → 3帧中2帧 → 单帧尖峰 → ≥70 ℃ 持续"；单测 `frame1=1`、`spike_count=1` 验证 |
| 2 | **`warn_start_ms==0` 当"未开始"标志不可靠**：`now_ms` 本身可为 0（开机首帧），导致 3 s 计时永不达成 | 新增独立 `warn_active` 标志，不再用时间戳 0 表示未开始 |
| 3 | **`element_map_t` 约 11 KB 放在栈上**（`element_map_t m = make_map()` 按值返回 + 局部变量）→ 真机 `Stack protection fault` | 单测改为静态 `g_map` + `make_map_inplace()`；**生产代码同样约束**：Application 须用 PSRAM/静态持有 element_map，禁止栈分配 |
| 4 | 阈值变更后沿用旧计时（可能立即误报） | `judge_set_config()` 中重置 `warn_active`/`cut_streak`/`cut_hist` |

## 5. 对下游模块的接口约束（重要）

- **`element_map_t`（约 11 KB）禁止栈分配**：模块 01（识别）与 06（主状态机）必须用 PSRAM 或静态存储持有地图实例。
- 判定使用**热像 160×120 坐标**；若 bbox 尚未转坐标，必须先经 `judge_affine_apply()`。
- `judge_feed()` 每帧调用一次（15 fps），`now_ms` 用开机毫秒（无 RTC 不依赖网络对时，§11.1）。

## 6. 下一步

03 门禁通过（主机+真机 183/183）。进入 **05（断电保护）**。
