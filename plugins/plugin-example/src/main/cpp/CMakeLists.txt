cmake_minimum_required(VERSION 3.22.1)
project(example_plugin)

# 模板只编一个最小 so，用来验证「zip 里的 native 库能被 onLoad 加载」这条链路。
# 需要 Dobby 做 inline hook 时，把 plugin-kirito 的这段抄过来：
#
#   get_filename_component(DOBBY_SOURCE_DIR
#           "${CMAKE_CURRENT_SOURCE_DIR}/../../../../Bcore/box-native/Dobby-latest"
#           ABSOLUTE)
#   add_subdirectory("${DOBBY_SOURCE_DIR}" dobby_build)
#   target_link_libraries(example PRIVATE dobby ${log_lib})
#
# 注意 ../../../../ 的层数：src/main/cpp → 插件模块 → plugins → 仓库根。

add_library(example SHARED native-lib.cpp)

find_library(log_lib log)
target_link_libraries(example PRIVATE ${log_lib})
