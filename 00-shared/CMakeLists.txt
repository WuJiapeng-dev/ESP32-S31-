# 00-shared 契约组件（S31 侧以组件方式并入；F103 侧直接 include 头文件）
#
# IDF 组件名取目录名，"00-shared" 不是合法 CMake 目标名，故本目录作为
# EXTRA_COMPONENT_DIRS 的父目录："00-shared" 本身不注册为组件，
# 由 02-shared-cmake/ 里的 shared 组件包装。
#
# F103 (Keil) 不经过 CMake：直接把 include/ 加到头文件搜索路径即可。
include_guard(GLOBAL)

# 若被当作组件目录直接使用，注册为空组件（避免 "unknown component" 误报）
idf_component_register()
