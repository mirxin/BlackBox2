cmake_minimum_required(VERSION 3.22.1)
project("vm-core")

# 添加 Dobby 子项目
# 注意：Dobby 的主 CMakeLists.txt 在 ../../../Dobby 目录下
add_subdirectory(../../../Dobby-latest dobby_build)

# 声明我们自己的库
add_library(vmcore SHARED
        vmcore.cpp
        open_redirect.cpp
)


# 包含 Dobby 头文件目录
# Dobby 的头文件位于其项目的 include 目录
target_include_directories(vmcore PRIVATE
        ${CMAKE_SOURCE_DIR}/../../../Dobby-latest/include
)

# 查找并链接必要的库
find_library(log-lib log)

# 链接 Dobby 库和 Android log 库
# 现在 "dobby" 这个库目标通过 add_subdirectory 已经可用
target_link_libraries(vmcore
        dobby
        ${log-lib}
)
