cmake_minimum_required(VERSION 3.22.1)
project("vm-core")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 添加 Dobby 子项目
# 注意：Dobby 的主 CMakeLists.txt 在 ../../../Dobby 目录下
add_subdirectory(../../../Dobby-latest dobby_build)


# IO 路径重定向模块（按职责拆分，见 io/）。
# 宿主 libvmcore.so 与访客 shim libboxio.so 共用同一份实现。
set(BOX_IO_SOURCES
        io/io_state.cpp
        io/path_util.cpp
        io/redirect.cpp
        io/syscall_util.cpp
        io/exec_util.cpp
        io/hooks_open.cpp
        io/hooks_stat.cpp
        io/hooks_dir.cpp
        io/hooks_link.cpp
        io/hooks_meta.cpp
        io/hooks_fs.cpp
        io/hooks_perm.cpp
        io/hooks_cwd.cpp
        io/hooks_exec.cpp
        io/hooks_xattr.cpp
        io/io_install.cpp
)

# 声明我们自己的库
add_library(vmcore SHARED
        vmcore.cpp
        hide/memory_hider.cpp
        hide/map_hider.cpp
        syscall/BinarySyscallFinder.cpp
        syscall/mprotect-hook.cpp

        ${BOX_IO_SOURCES}

        lsplant-loader.cpp
        lsplant-helper.cpp
        lsplant_bridge.cpp
)

# 访客原生进程的 LD_PRELOAD shim：只包含 IO hook + Dobby，不拖入 lsplant/xz，
# 避免在 guest 进程里解析 ART 符号。宿主 exec guest ELF 时把它注入 LD_PRELOAD。
add_library(boxio SHARED
        io/io_preload.cpp

        ${BOX_IO_SOURCES}
)


# 包含 Dobby 头文件目录
# Dobby 的头文件位于其项目的 include 目录
target_include_directories(vmcore PRIVATE
        ${CMAKE_SOURCE_DIR}/../../../Dobby-latest/include
        # io/ 下的文件需要能直接 #include "log.h" / "vmcore.hpp"
        ${CMAKE_CURRENT_SOURCE_DIR}
)
target_include_directories(boxio PRIVATE
        ${CMAKE_SOURCE_DIR}/../../../Dobby-latest/include
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# 查找并链接必要的库
find_library(log-lib log)
find_package(lsplant REQUIRED CONFIG)
find_package(xz REQUIRED CONFIG)

message(STATUS "xz_FOUND = ${xz_FOUND}")
message(STATUS "xz_DIR = ${xz_DIR}")
message(STATUS "xz_TARGETS = ${xz_TARGETS}")
target_compile_definitions(vmcore PRIVATE LSPLANT_HELPER_HAS_XZ)
# 链接 Dobby 库和 Android log 库
# 现在 "dobby" 这个库目标通过 add_subdirectory 已经可用
target_link_libraries(vmcore
        PRIVATE
        dobby
        lsplant::lsplant
        xz::liblzma.so
        ${log-lib}
)

# shim 只需要 Dobby 和系统库，保持最小依赖，方便 LD_PRELOAD 进 guest 进程。
target_link_libraries(boxio
        PRIVATE
        dobby
        ${log-lib}
)

# 兜底：shim 自身的 libc++_shared 优先从 guest 的 $PREFIX/lib（LD_LIBRARY_PATH）解析，
# 找不到时再回退到本库所在目录（APK 的 nativeLibraryDir）。
set_target_properties(boxio PROPERTIES
        BUILD_RPATH "$ORIGIN"
        INSTALL_RPATH "$ORIGIN"
)