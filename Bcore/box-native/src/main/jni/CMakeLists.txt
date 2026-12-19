cmake_minimum_required(VERSION 3.22.1)
project("vm-core")

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_subdirectory(../../../Dobby-latest dobby_build)

# ---------------------------------------------------------------------------
# xDL：dlopen/dlsym/dl_iterate_phdr 的增强实现（绕开 linker 命名空间，能查
# hidden 符号）。vendored 在 Bcore/box-native/xDL，未做任何修改。
#
# 单独编成 STATIC 再链进 vmpreload / vmcore：xDL 自己带一份 xdl_lzma.c（从系统
# liblzma.so 动态取符号，不是编译期依赖），与 box-native 链接的 xz::liblzma.so
# 没有冲突。
# ---------------------------------------------------------------------------
set(XDL_SOURCE_DIR ${CMAKE_SOURCE_DIR}/../../../xDL)
file(GLOB XDL_SOURCES CONFIGURE_DEPENDS "${XDL_SOURCE_DIR}/*.c")
add_library(box_xdl STATIC ${XDL_SOURCES})
target_include_directories(box_xdl PUBLIC
        ${XDL_SOURCE_DIR}
        ${XDL_SOURCE_DIR}/include
)
# xDL 上游用 -Weverything -Werror 自测；本仓库只要求编译通过，不接管它的告警级别。
target_compile_options(box_xdl PRIVATE -Wall)

# ---------------------------------------------------------------------------
# 源码收集：按模块目录扫描，增删文件自动生效（CONFIGURE_DEPENDS）。
# 注意：GLOB 不递归子目录，模块目录下若还有子目录需显式再 GLOB。
# ---------------------------------------------------------------------------
set(VM_C_SOURCE_DIRS
        config
        common
        hook
        io
        exec
        hide
        syscall
        crc
        link
)

set(VM_C_SOURCES "")
foreach(dir IN LISTS VM_C_SOURCE_DIRS)
    file(GLOB dir_sources CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/${dir}/*.c"
    )
    list(APPEND VM_C_SOURCES ${dir_sources})
endforeach()

# 根目录的 C 入口（不属于任何模块目录），手动显式列出。
set(VM_ROOT_C_SOURCES
        preload.c
)

# ---------------------------------------------------------------------------
# binder/：IPCThreadState::transact 拦截（取代 Java 层的 java.lang.reflect.Proxy）。
#
# **刻意不进 VM_C_SOURCE_DIRS**：那一组源文件全部编进 libvmpreload.so，而后者被
# LD_PRELOAD 进访客进程 —— 包括大量没有 ART 的 fork 子进程。binder 拦截需要 JNI
# （binder_java.c 直接 include <jni.h>）与 Java 侧的编解码器，只对 libvmcore.so 有意义，
# 在 shim 里既加载不了也没用。
#
# 依赖方向：binder 调用 hook/ 与 common/ 的符号，这些由 vmcore 通过 DT_NEEDED 从
# libvmpreload.so 拿到（见下面 target_link_libraries(vmcore ... vmpreload)），不重复编译。
# ---------------------------------------------------------------------------
file(GLOB VM_BINDER_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/binder/*.c"
)

# lsplt 桥接的 C++ TU 单独列出（它是独立 STATIC 库的源）。
set(VM_LSPLT_BRIDGE_SOURCE
        hook/lsplt_bridge.cpp
)

# lsplant 的三个 C++ TU 属于 vmcore。
set(VM_LSPLANT_BRIDGE_SOURCES
        lsplant/lsplant-bridge.cpp
        lsplant/lsplant-helper.cpp
        lsplant/lsplant-unhook-guard.cpp
)

# 访客进程 LD_PRELOAD shim。
add_library(vmpreload SHARED
        ${VM_C_SOURCES}
        ${VM_ROOT_C_SOURCES}
)

# 宿主库：JNI 入口 + binder 拦截 + lsplant 三个 C++ TU；
# io/exec/hide/preload/hook/common 复用 libvmpreload.so。
add_library(vmcore SHARED
        vmcore.c
        ${VM_BINDER_SOURCES}
        ${VM_LSPLANT_BRIDGE_SOURCES}
)

# LSPlt 2.1 源码 vendored 到 jni/lsplt/：上游 CommitHook 会 mremap 被 hook 的
# file mapping 到 backup 地址，破坏 /proc/self/maps 布局（访客 libc 完整性校验算错
# load bias 后读 PROT_NONE 页），且与 ART JIT 线程并发时存在竞态。这里改用原地
# mprotect 写 GOT 槽，不再搬移任何 mapping。
add_library(box_lsplt STATIC
        ${CMAKE_CURRENT_SOURCE_DIR}/lsplt/lsplt.cc
        ${CMAKE_CURRENT_SOURCE_DIR}/lsplt/elf_util.cc
)
target_include_directories(box_lsplt PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/lsplt)
target_compile_definitions(box_lsplt PRIVATE _GNU_SOURCE)
target_link_libraries(box_lsplt PRIVATE log)

# lsplt 桥接单独 STATIC，避免给 vmpreload 开 C++ 语义。
add_library(box_lsplt_bridge STATIC ${VM_LSPLT_BRIDGE_SOURCE})
target_include_directories(box_lsplt_bridge PRIVATE
        ${CMAKE_SOURCE_DIR}/../../../Dobby-latest/include
        ${CMAKE_CURRENT_SOURCE_DIR}
)
target_compile_definitions(box_lsplt_bridge PRIVATE _GNU_SOURCE)
target_link_libraries(box_lsplt_bridge PRIVATE box_lsplt)

target_include_directories(vmpreload PRIVATE
        ${CMAKE_SOURCE_DIR}/../../../Dobby-latest/include
        ${XDL_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}
)
target_include_directories(vmcore PRIVATE
        ${CMAKE_SOURCE_DIR}/../../../Dobby-latest/include
        ${XDL_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}
)

target_precompile_headers(vmpreload PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/prefix.h)
target_precompile_headers(vmcore PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/prefix_vmcore.h)

# _GNU_SOURCE 必须在 CMake 层定义，否则 PCH 宏状态不一致会被 clang 静默丢弃。
target_compile_definitions(vmpreload PRIVATE _GNU_SOURCE)
target_compile_definitions(vmcore PRIVATE _GNU_SOURCE LSPLANT_HELPER_HAS_XZ)

find_library(log-lib log)
find_package(lsplant REQUIRED CONFIG)
find_package(xz REQUIRED CONFIG)
find_package(shadowhook REQUIRED CONFIG)
find_package(bytehook REQUIRED CONFIG)

target_link_libraries(vmpreload
        PRIVATE
        box_xdl
        box_lsplt_bridge
        # Hook Framework
        dobby
        shadowhook::shadowhook
        bytehook::bytehook
        ${log-lib}
)

# vmcore 依赖 vmpreload（DT_NEEDED），并直连 dobby。
target_link_libraries(vmcore
        PRIVATE
        box_xdl
        vmpreload

        # Lsplant Support
        dobby
        lsplant::lsplant
        xz::liblzma.so
        ${log-lib}
)

# $ORIGIN 让 DT_NEEDED 的第三方库与 libvmpreload.so 同目录解析（exec_shim 负责解包）。
set_target_properties(vmpreload PROPERTIES
        BUILD_RPATH "$ORIGIN"
        INSTALL_RPATH "$ORIGIN"
)

# 强制 C++ 驱动链接，否则漏掉 libc++_shared/libc++abi。
set_target_properties(vmpreload PROPERTIES LINKER_LANGUAGE CXX)
