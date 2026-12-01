cmake_minimum_required(VERSION 3.22.1)
project("vm-core")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# _GNU_SOURCE 只加在 vmpreload / vmcore 上，不加给 Dobby 子目录（见下方
# target_compile_definitions 与 target_precompile_headers 两处的说明）。

add_subdirectory(../../../Dobby-latest dobby_build)

# 框架自有 native 制品的名单层（隐藏 / 解包 / 自识别 / 自有目录 / 探针模块）。
# 只编进 vmpreload：vmcore 通过 DT_NEEDED 从它取符号，不能再编一份 ——
# 同一进程里两份 Config 的全局快照会互相看不见对方的发布。
set(BOX_CONFIG_SOURCES
        config/config.cpp
)

# hook 机制层：符号解析、补丁空间检查、trampoline 发布、安装门闩，以及四个互相
# 独立的后端实现。只提供机制，不绑定具体业务符号；io / hide / syscall / crc 复用它。
#
# 四个后端都编进来，哪一个真的下 hook 由 hook/hook.h 的 constexpr 决定 ——
# 因此下面四个第三方库也必须无条件链接，不能按配置裁剪。
set(BOX_HOOK_SOURCES
        hook/hook_backend.cpp
        hook/dobby_backend.cpp
        hook/shadowhook_backend.cpp
        hook/bytehook_backend.cpp
        hook/lsplt_backend.cpp
        hook/libc_hook.cpp
)

# 通用工具：裸 syscall 降级与定长缓冲。io / exec 共用。
set(BOX_COMMON_SOURCES
        common/syscall_util.cpp
)

# IO 路径重定向模块：guest 路径映射、视图修正、libc 路径/元数据函数的整套 hook。
set(BOX_IO_SOURCES
        io/io_state.cpp
        io/path_util.cpp
        io/redirect.cpp
        io/redirect_map.cpp
        io/open_filter.cpp
        io/view_filter.cpp
        io/hooks_open.cpp
        io/hooks_stat.cpp
        io/hooks_dir.cpp
        io/hooks_link.cpp
        io/hooks_meta.cpp
        io/hooks_fs.cpp
        io/hooks_perm.cpp
        io/hooks_temp.cpp
        io/hooks_mnt.cpp
        io/hooks_cwd.cpp
        io/hooks_xattr.cpp
        io/io_install.cpp
)

# exec 模块：execve hook、LD_PRELOAD shim 定位、envp 组装、可执行文件格式探测。
set(BOX_EXEC_SOURCES
        exec/exec_util.cpp
        exec/exec_shim.cpp
        exec/exec_env.cpp
        exec/hooks_exec.cpp
)

# 隐藏模块：/proc/self/maps 行过滤、dl_iterate_phdr 伪装、属性与 Build 伪造。
set(BOX_HIDE_SOURCES
        hide/map_hider.cpp
        hide/fake_prop.cpp
        hide/fake_build.cpp
        hide/phdr_hider.cpp
        hide/hide_init.cpp
)

# syscall 模块：应用 so 加载监听 + 全量 svc 插桩 + 运行期分派。
#
# 分层（只允许单向依赖）：
#   BinarySyscallFinder  AArch64 机器码里的 svc #0 识别（独立 C API）
#   syscall_scan         机制层：maps 解析、路径判定、可执行区间、扫描编排、补丁串行化
#   hooks                具体 syscall 的语义（mprotect 转 r-xp 扫描）
#   syscall_hook         策略层：观察者分发、加载监听、全量插桩、preload 入口
set(BOX_SYSCALL_SOURCES
        syscall/BinarySyscallFinder.cpp
        syscall/syscall_scan.cpp
        syscall/hooks.cpp
        syscall/mprotect.cpp
        syscall/syscall_hook.cpp
)

# libc CRC 绕过模块：把进程内自读（/proc/<pid>/mem）还原成磁盘镜像，并把“读磁盘
# 目标模块文件”重定向到按活内存生成的镜像文件。不修改映射、link_map、DT_DEBUG；
# dl_iterate_phdr 的过滤在 hide/phdr_hider.cpp（crc 自身不 hook 它）。
set(BOX_CRC_SOURCES
        crc/crc_image.cpp
        crc/crc_snapshot.cpp
        crc/crc_filehook.cpp
        crc/crc_svcbridge.cpp
        crc/crc_memread.cpp
        crc/crc_viewhook.cpp
        crc/crc_init.cpp
)

# Native link 模块：访客进程与宿主进程之间的一条纯 native 通道。
# 本目录 link/ 是访客侧端点 + 两端共用的协议/传输/数据面/函数表。
# 宿主专属的 service / ancestry 在 Bcore/src/main/jni/link/，只编进 libbmlink.so：
# 注册表与祖先归属只存在于宿主进程，不随 shim 进入访客进程。
#
# 没有 binder：native 侧要当服务端得先有一个 AIBinder*，它只能来自
# AIBinder_fromJavaBinder（需要 ART）或向 servicemanager 注册（应用域没有那个
# SELinux 权限）；binder 句柄又不能经 SCM_RIGHTS 传递，fork 继承的 /dev/binder 也
# 因 binder_proc 是 per-open 而不可复用。所以这里只有自己的 socket。
set(BOX_LINK_SOURCES
        link/link_registry.cpp
        link/link_hidden.cpp
        link/link_client.cpp
        link/link_socket.cpp
        link/link_shm.cpp
)

# 通用 preload 入口：宿主与访客共用同一份实现，各功能模块通过
# Preload::register_module 注册初始化回调。
# 只编译进访客 shim libvmpreload.so，宿主 libvmcore.so 通过 DT_NEEDED 加载它，
# 不再把 io / hide / syscall / preload 源码重复编译一份。
set(BOX_PRELOAD_SOURCES
        preload.cpp
)

# 访客原生进程的 LD_PRELOAD shim：io hook + exec + 隐藏 + syscall hook + crc + preload，
# 不拖入 lsplant/xz，避免在 guest 进程里解析 ART 符号。
#
# 注意：本库是 vmcore 的依赖，反向不成立（vmpreload 不依赖 vmcore/lsplant/xz），
# 因此在 guest 进程里 LD_PRELOAD 它仍然是干净的最小依赖。PLT 后端开启时
# libbytehook.so / libshadowhook.so 会作为 DT_NEEDED 一起进来，它们同样是纯 C、
# 不依赖 STL，对 guest 进程没有额外负担。
add_library(vmpreload SHARED
        ${BOX_CONFIG_SOURCES}
        ${BOX_HOOK_SOURCES}
        ${BOX_COMMON_SOURCES}
        ${BOX_IO_SOURCES}
        ${BOX_EXEC_SOURCES}
        ${BOX_HIDE_SOURCES}
        ${BOX_SYSCALL_SOURCES}
        ${BOX_CRC_SOURCES}
        ${BOX_LINK_SOURCES}
        ${BOX_PRELOAD_SOURCES}
)

# 宿主库：只保留宿主进程专属部分（JNI 入口 + lsplant）。
# io / exec / hide / preload 全部复用 libvmpreload.so，vmcore 里对这些符号的引用
# 由链接期写下的 DT_NEEDED 在加载 libvmcore.so 时一并解析。
add_library(vmcore SHARED
        vmcore.cpp

        lsplant/lsplant-loader.cpp
        lsplant/lsplant-helper.cpp
        lsplant/lsplant-bridge.cpp
        lsplant/lsplant-unhook-guard.cpp
)

target_include_directories(vmcore PRIVATE
        ${CMAKE_SOURCE_DIR}/../../../Dobby-latest/include
        ${CMAKE_CURRENT_SOURCE_DIR}
)
target_include_directories(vmpreload PRIVATE
        ${CMAKE_SOURCE_DIR}/../../../Dobby-latest/include
        ${CMAKE_CURRENT_SOURCE_DIR}
)

# ---------------------------------------------------------------------------
# 预编译头（PCH）
#
# 本目录 60 多个 TU 的编译时间几乎全花在反复解析 libc / NDK / STL 头上。PCH 把这批
# 头的解析结果缓存一次，之后每个 TU 只剩映射。
#
# target_precompile_headers 会自动处理语言/标志差异：PCH 用与 TU 相同的编译参数
# 构建，不一致时 clang 会自行放弃复用而不是报错。
#
# 只给 vmpreload / vmcore 加，不给 Dobby：Dobby 是 vendored 代码，-std=c++11 且
# 只有 10 个 .c + 92 个近乎空的 arch 分支 TU，加 PCH 反而多一次 PCH 构建。
# ---------------------------------------------------------------------------
target_precompile_headers(vmpreload PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/prefix.h
)

target_precompile_headers(vmcore PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/prefix_vmcore.h
)

# _GNU_SOURCE 必须定义在 CMake 层、而不是只写进 prefix.h：clang 要求「PCH 的宏状态」
# 与「TU 的宏状态」一致才复用。若命令行上没有 -D_GNU_SOURCE，那些自己在文件第一行
# #define 它的 TU 会进入与 PCH 不符的状态，clang 会静默丢弃 PCH —— 编译照常成功，
# 只是完全没加速。
target_compile_definitions(vmpreload PRIVATE _GNU_SOURCE)
target_compile_definitions(vmcore PRIVATE _GNU_SOURCE)

find_library(log-lib log)
find_package(lsplant REQUIRED CONFIG)
find_package(xz REQUIRED CONFIG)
find_package(shadowhook REQUIRED CONFIG)
find_package(bytehook REQUIRED CONFIG)
find_package(lsplt REQUIRED CONFIG)

target_compile_definitions(vmcore PRIVATE LSPLANT_HELPER_HAS_XZ)

# vmcore 依赖 vmpreload：libvmpreload.so 随 libvmcore.so 一起加载，宿主进程的
# io / hide / preload 实现全部来自它（lsplant 需要 Dobby，故 vmcore 也直连 dobby）。
target_link_libraries(vmcore
        PRIVATE
        vmpreload
        dobby
        lsplant::lsplant
        xz::liblzma.so
        ${log-lib}
)

# bytehook / shadowhook / lsplt 走 AAR 里发布的 prefab 包（见
# Bcore/box-native/build.gradle），不在源码树里 add_subdirectory：
#   - bytehook、shadowhook 的 CMakeLists 都要求 cmake_minimum_required(VERSION 4.0.2)，
#     本项目用 3.22.1，直接引入会配置失败；
#   - bytehook、shadowhook 都用 -Weverything -Werror 编译，跟着 NDK 升级容易炸；
#   - lsplt 的 CMakeLists 在 LSPLT_STANDALONE=ON 时要 find_package(cxx)，而本项目
#     已经 exclude 了 dev.rikka.ndk.thirdparty:cxx，只能用它发布出来的 prefab 库。
#
# 依赖关系必须显式写出来：三个 AAR 的 prefab.json 里 dependencies 都是空的，
# find_package(bytehook) 不会自动带出 shadowhook。libbytehook.so 的 DT_NEEDED 里有
# libshadowhook.so，链接期不需要它的符号，但运行期必须能在同一目录找到。
#
# shim 只需要这几个库和系统库，保持最小依赖，方便 LD_PRELOAD 进 guest 进程。
target_link_libraries(vmpreload
        PRIVATE
        dobby
        shadowhook::shadowhook
        bytehook::bytehook
        lsplt::lsplt
        ${log-lib}
)

# 访客进程是 LD_PRELOAD 进 libvmpreload.so 的，DT_NEEDED 里的 libbytehook.so /
# libshadowhook.so / liblsplt.so 必须和它落在同一目录：
#   - exec/exec_shim.cpp 负责把这些库一起解包到 .shim；
#   - $ORIGIN 让链接器优先在 libvmpreload.so 自己的目录里找，同时也是
#     libc++_shared 的兜底（优先从 guest 的 $PREFIX/lib 解析，见 exec/exec_env.cpp
#     的 LD_LIBRARY_PATH）。
set_target_properties(vmpreload PROPERTIES
        BUILD_RPATH "$ORIGIN"
        INSTALL_RPATH "$ORIGIN"
)
