# 模块 09 · 标定工具 —— 交付说明

> 模块号：**09**；大纲章节：§11.3 坐标与匹配规则 / §11.4 NVS 键；提示词：`docs/提示词/09-标定工具.md`
> 交付日期：Final-2026-12-05

## 1. 交付物清单

| 文件 | 说明 |
| --- | --- |
| `01-host-esp32s31/tools/calib/calibrate.h` | 标定点/仿射/质量报告/会话/多工位 bank 接口 |
| `01-host-esp32s31/tools/calib/calibrate.c` | **4 点仿射最小二乘**（8×8 正规方程 + Gauss-Jordan 部分选主元）、几何质量评估、NVS 存取、串口标定会话、多工位 |
| `00-shared/test/test_calibrate.c` | 单测（9 组 66 项断言） |
| `09-build/selftest-09/` | 真机自测固件 |
| `docs/evidence/09/` | 主机 + 真机日志 |

**本模块无 GPIO**：纯算法 + NVS（HAL 注入）。

## 2. 契约实现对照（§11.3 / §11.4）

| 契约 | 实现 | 证据 |
| --- | --- | --- |
| §11.3 4 点对（热像像素 ↔ OV2640 像素） | `calib_point_t`、`calib_session_add_point()` | 测 8 |
| §11.3 **最小二乘解仿射 H**（3×3） | `calib_solve_affine()`：8 未知量正规方程 | 测 1（精确解 `[0.25 0 5 \| 0 0.25 3 \| 0 0 1]`） |
| §11.3 坐标统一为热像 160×120 | `calib_apply()`：VGA → 热像 | 测 1 `apply(320,240)->(85.00,63.00)` |
| §11.3 串口叠加十字丝 + 人工确认 + 采满 4 对 | `calib_session_*`（COLLECTING→READY→DONE） | 测 8 |
| §11.4 NVS `map/affine_<工位号>`（9 float 行优先） | `calib_save()/calib_load()/calib_nvs_key()` | 测 6（键名 `affine_3`） |
| §11.3 多工位独立标定 | `calib_bank_t`（每工位独立 H） | 测 7 |
| 退化/非法拒绝 | 共线/重合点集、<4 点、坐标越界 | 测 4/5/9 |

## 3. 自验证证据

### 3.1 主机单测（`docs/evidence/09/host-tests.log`，8 个测试文件全过）

```
test_app_state     : === 通过 123 / 失败 0 ===
test_audio         : === 通过  69 / 失败 0 ===
test_calibrate     : === 通过  66 / 失败 0 ===
test_element_map   : === 通过  69 / 失败 0 ===
test_judge         : === 通过 183 / 失败 0 ===
test_link_proto    : === 通过  59 / 失败 0 ===
test_power_manager : === 通过  71 / 失败 0 ===
test_thermal_optics: === 通过  27 / 失败 0 ===
HOST TESTS: ALL PASS        （合计 667 项断言）
```

### 3.2 真机（`docs/evidence/09/calib-selftest-pass.log`）

```
1. 已知仿射 4 点 -> 精确解
   h = [0.2500 -0.0000 5.0000 | 0.0000 0.2500 3.0000 | 0.0000 0.0000 1.0000]
   coverage=39.06% minDist=300 px ok=1
   apply(320,240) -> (85.00, 63.00)
2. 超定 6 点最小二乘   coverage=46.76% minDist=161 px ok=1
6. NVS  key(station=3) = affine_3
7. 多工位 valid_count=2
8. 会话 finish: state=DONE coverage=39.1%
=== 通过 66 / 失败 0 ===
SELFTEST09 RESULT=PASS
```

## 4. 已知问题与修复清单（重要）

| # | 问题 | 处理 |
| --- | --- | --- |
| **1** | **4 点解 8 个未知量 → 自由度恰为 0，重投影残差恒为 0**：实测给点加 **30 px** 噪声后 RMS 仍为 `0.000`，**残差完全无法反映标定质量** | 明确写入注释与报告：4 点标定**不能**用残差判质量 |
| **2** | 曾尝试**留一交叉验证（LOOCV）**修正上条：但 3 点解 8 未知量是**欠定**（6 方程 vs 8 未知量），解不稳定，实测 LOOCV 误差高达 **94.72 px**，完全不可用 | 废弃 LOOCV，改回"解算正确性 + 几何分布质量"双轨 |
| **3** | 质量判据应基于**采样点几何分布** | 改为：①任意两点最小间距 ≥60 px（避免重复采点）②4 点围成面积覆盖画面 ≥2%（避免点挤在一处导致外推不稳）③VGA 四角映射回热像不越界。单测：角点覆盖 39.1%/minDist 300 px 通过；点挤在一起被拒 |
| **4** | 质量不达标时若仍写 NVS 会用坏标定污染匹配 | `calib_session_finish()` 质量不过 → `CALIB_FAILED` 且**不写 NVS**（测 8 验证） |
| **5** | `snprintf` 拼接三段原因触发 `-Werror=format-truncation` | 改为先拼接短串再格式化，msg 缓冲放大到 96 |
| **6** | 未使用变量 `i` 触发 `-Werror=unused-variable` | 删除 |

> **对 13 网站的提示**：网站展示标定质量时应显示 `coverage_pct` 与 `min_dist_px`，**不要显示 RMS**（4 点恒为 0，会误导用户）。

## 5. 标定操作流程（接板后）

1. 装置到工位 → 热像与摄像头对准同一块板
2. 串口发 `calib begin <station>` → 屏幕叠加十字丝
3. 人工在热像与 VGA 图上各点同一物理点 → `calib add <tx> <ty> <ix> <iy>`
4. 采满 4 点（分布尽量覆盖画面四角）→ `calib finish`
5. 质量报告：`coverage_pct` / `min_dist_px` / ok → 通过则自动写 NVS `map/affine_<station>`
6. 核对不符 `calib undo` 重采

## 6. 下一步

09 门禁通过（主机 66/66 + 真机 66/66）。进入 **13（一期配套检验网站）**。
