cmake_minimum_required(VERSION 3.22.1)
project(cfxf_plugin)

# 纯自读内存的碰撞体快照读取，不需要 hook，因此不引入 Dobby。
add_library(cfxf SHARED
        jni_bridge.cpp
        snapshot_text.cpp
        collision_reader.cpp
        offsets.cpp)

target_include_directories(cfxf PRIVATE include ${CMAKE_CURRENT_SOURCE_DIR})

find_library(log_lib log)
target_link_libraries(cfxf PRIVATE ${log_lib})
