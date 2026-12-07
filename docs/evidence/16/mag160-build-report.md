# MAG160（STM32F103）编译证据 — 提示词16 门禁 C

## 编译环境
- 工程：C:\Users\yyn\Desktop\MAG160\Project.uvprojx
- 编译器：ARMCC V5.06 update 5 (build 528)（本机实装版本）
- 器件：STM32F103C8（工程原有选型，未改动）
- 分散加载：C:\Users\yyn\Desktop\电路板过热保护器\02-slave-stm32f103\thermal_guard_f103.sct

## 编译结果（2026-12-07 09:04:44）
```
Program Size: Code=12100 RO-data=748 RW-data=120 ZI-data=15088
FromELF: creating hex file...
".\Objects\Project.axf" - 0 Error(s), 3 Warning(s).
```

## 产物（MAG160\Objects\）
| 文件 | 大小 | 时间 |
| --- | --- | --- |
| Project.hex | 36,530 B | 12/07/2026 09:04:35 |
| Project.axf | 532,076 B | 12/07/2026 09:04:35 |

## 3 个警告（均不影响功能）
1. User\main.c(44) s_travel_station set but never used —— 软到站变量，一期未启用运动调度
2. User\link\link_port.c(130) last line without newline —— 排版
3. User\display\display.c(118) lcd_data16 declared but never referenced —— 备用 16 位数据发送函数

## 与仓库的关系
- MAG160\User\ 为施工地，已从 02-slave-stm32f103\User\ 同步 21 个 .c/.h
- Library\ 与 Start\ 为 ST 标准库，未改动
- 工程文件仅新增源文件条目与 include 路径；器件选型/调试器配置未动