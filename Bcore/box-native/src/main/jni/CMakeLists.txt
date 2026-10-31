cmake_minimum_required(VERSION 3.22.1)
project("vm-core")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 添加 Dobby 子项目
# 注意：Dobby 的主 CMakeLists.txt 在 ../../../Dobby 目录下
add_subdirectory(../../../Dobby-latest dobby_build)


# libc inline-hook 机制层：符号解析、补丁空间检查、trampoline 发布、安装一次门闩。
# 只提供机制，不绑定具体业务符号；IO / hide / syscall 等模块复用它（见 hook/）。
set(BOX_HOOK_SOURCES
        hook/libc/libc_hook.cpp
)

# IO 路径重定向模块（按职责拆分，见 io/）。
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

# 隐藏模块：/proc/self/maps 过滤 + 注入库内存映射替换（见 hide/）。
set(BOX_HIDE_SOURCES
        hide/memory_hider.cpp
        hide/map_hider.cpp
        hide/fake_prop.cpp
        hide/fake_build.cpp
        hide/hide_init.cpp
)

# syscall hook 模块：vApp SO 加载监听 + 全量 svc 插桩 + 运行期分派（见 syscall/）。
#
# 分层（只允许单向依赖）：
#   maps_util       /proc/self/maps 解析、路径判定、区间权限查询
#   exec_ranges     ELF PT_LOAD|PF_X ∩ maps r+x 的“当前可执行区间”
#   syscall_scan    svc #0 扫描编排、应用 so / main executable 判定
#   loader_watch    dlopen / android_dlopen_ext 入口 + 返回点观察
#   svc_dispatch    运行期“要不要处理这个号”的消费者位图 + 观察者分发
#   hooks/          具体 syscall 的语义（mprotect 转 r-xp 扫描、open 打印）
#   syscall_hook    安装策略（全量插桩）+ preload 入口
set(BOX_SYSCALL_SOURCES
        syscall/BinarySyscallFinder.c
        syscall/maps_util.cpp
        syscall/exec_ranges.cpp
        syscall/syscall_scan.cpp
        syscall/loader_watch.cpp
        syscall/svc_dispatch.cpp
        syscall/hooks/hooks.cpp
        syscall/hooks/mprotect.cpp
        syscall/hooks/open.cpp
        syscall/syscall_hook.cpp
)

# libc CRC 绕过模块：把进程内自读（/proc/<pid>/mem）还原成磁盘镜像（见 crc/），
# 并把“读磁盘目标模块文件”重定向到按活内存生成的镜像文件（crc_snapshot /
# crc_filehook）。不修改映射、link_map、DT_DEBUG，也不 hook dl_iterate_phdr/dladdr。
set(BOX_CRC_SOURCES
        crc/crc_image.cpp
        crc/crc_snapshot.cpp
        crc/crc_filehook.cpp
        crc/crc_memread.cpp
        crc/crc_init.cpp
)

# 通用 preload 入口：宿主与访客共用同一份实现，各功能模块通过
# box::preload::register_module 注册初始化回调。
# 该实现只编译进访客 shim libvmpreload.so，宿主 libvmcore.so 直接加载它，
# 不再把 IO / hide / syscall / preload 源码重复编译一份。
set(BOX_PRELOAD_SOURCES
        preload.cpp
)

# 访客原生进程的 LD_PRELOAD shim：IO hook + 隐藏 + syscall hook + preload 入口 + Dobby，
# 不拖入 lsplant/xz，避免在 guest 进程里解析 ART 符号。宿主 exec guest ELF 时
# 把它注入 LD_PRELOAD；宿主进程自身也通过 libvmcore.so 的 DT_NEEDED 加载同一份实现。
#
# 注意：本库是 vmcore 的依赖，反向不成立（vmpreload 不依赖 vmcore/lsplant/xz），
# 因此在 guest 进程里 LD_PRELOAD 它仍然是干净的最小依赖。
add_library(vmpreload SHARED
        ${BOX_HOOK_SOURCES}
        ${BOX_HIDE_SOURCES}
        ${BOX_SYSCALL_SOURCES}
        ${BOX_IO_SOURCES}
        ${BOX_CRC_SOURCES}
        ${BOX_PRELOAD_SOURCES}
)

# 宿主库：只保留宿主进程专属部分（JNI 入口 + lsplant）。
# IO 重定向 / hide / preload 框架全部复用 libvmpreload.so，vmcore 里对这些
# 符号的引用由链接期写下的 DT_NEEDED 在加载 libvmcore.so 时一并解析。
add_library(vmcore SHARED
        vmcore.cpp

        lsplant/lsplant-loader.cpp
        lsplant/lsplant-helper.cpp
        lsplant/lsplant-bridge.cpp
)


# 包含 Dobby 头文件目录
# Dobby 的头文件位于其项目的 include 目录
target_include_directories(vmcore PRIVATE
        ${CMAKE_SOURCE_DIR}/../../../Dobby-latest/include
        # 各子目录下的文件需要能直接 #include "log.h" / "vmcore.hpp"
        ${CMAKE_CURRENT_SOURCE_DIR}
)
target_include_directories(vmpreload PRIVATE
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
# vmcore 依赖 vmpreload：libvmpreload.so 随 libvmcore.so 一起加载，宿主进程的
# IO/hide/preload 实现全部来自它（lsplant 需要 Dobby，故 vmcore 也直连 dobby）。
target_link_libraries(vmcore
        PRIVATE
        vmpreload
        dobby
        lsplant::lsplant
        xz::liblzma.so
        ${log-lib}
)

# shim 只需要 Dobby 和系统库，保持最小依赖，方便 LD_PRELOAD 进 guest 进程。
target_link_libraries(vmpreload
        PRIVATE
        dobby
        ${log-lib}
)

# 兜底：shim 自身的 libc++_shared 优先从 guest 的 $PREFIX/lib（LD_LIBRARY_PATH）解析，
# 找不到时再回退到本库所在目录（APK 的 nativeLibraryDir）。
set_target_properties(vmpreload PROPERTIES
        BUILD_RPATH "$ORIGIN"
        INSTALL_RPATH "$ORIGIN"
)
