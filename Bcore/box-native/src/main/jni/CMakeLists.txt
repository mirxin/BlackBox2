cmake_minimum_required(VERSION 3.22.1)
project("vm-core")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# _GNU_SOURCE 只加在 vmpreload / vmcore 上，不加给 Dobby 子目录（见下方
# target_compile_definitions 与 target_precompile_headers 两处的说明）。

# 添加 Dobby 子项目
add_subdirectory(../../../Dobby-latest dobby_build)


# 框架自有 native 制品的名单层（隐藏 / 解包 / 自识别 / 自有目录 / 探针模块）。
# hide / io / hook / syscall / link 全部从这里查，运行时由宿主 link service 下发覆盖，
# 见 config/framework_config.h。只编进 vmpreload：vmcore 通过 DT_NEEDED 从它取符号
# （与 hide_policy 等模块同样的做法），不能再编一份 —— 同一进程里两份 box::config
# （与 hide_policy 等模块同样的做法），不能再编一份 —— 同一进程里两份 box::config
# 的全局快照会互相看不见对方的发布。
set(BOX_CONFIG_SOURCES
        config/framework_config.cpp
)

# hook 机制层：符号解析、补丁空间检查、trampoline 发布、安装一次门闩，以及四个
# 互相独立的后端实现（见 hook/hook_config.h）：
#   * hook/dobby/      inline，DobbyHook
#   * hook/shadowhook/ inline，ShadowHook（multi 模式）
#   * hook/bytehook/   PLT/GOT，ByteHook（MANUAL 模式）
#   * hook/lsplt/      PLT/GOT，LSPlt（按 inode 显式提交）
# 只提供机制，不绑定具体业务符号；IO / hide / syscall 等模块复用它（见 hook/）。
#
# 四个后端都编进来，哪个真的下 hook 由 hook/hook_config.h 的 constexpr 决定 ——
# 因此下面四个第三方库也必须无条件链接，不能按配置裁剪。
set(BOX_HOOK_SOURCES
        hook/hook_backend.cpp
        hook/dobby/dobby_backend.cpp
        hook/shadowhook/shadowhook_backend.cpp
        hook/bytehook/bytehook_backend.cpp
        hook/lsplt/lsplt_backend.cpp
        hook/libc/libc_hook.cpp
)

# IO 路径重定向模块（按职责拆分，见 io/）。
set(BOX_IO_SOURCES
        io/io_state.cpp
        io/path_util.cpp
        io/redirect.cpp
        io/redirect_map.cpp
        io/syscall_util.cpp
        io/exec_util.cpp
        io/exec_shim.cpp
        io/exec_env.cpp
        io/open_filter.cpp
        io/view_filter.cpp
        io/path_trace.cpp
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
        io/hooks_exec.cpp
        io/hooks_xattr.cpp
        io/io_install.cpp
)

# 隐藏模块：/proc/self/maps 过滤 + 注入库内存映射替换（见 hide/）。
#
# hide_policy 是这一组的总开关，必须排在最前：其余文件都在运行期查询它。
set(BOX_HIDE_SOURCES
        hide/hide_policy.cpp
        hide/memory_hider.cpp
        hide/map_hider.cpp
        hide/fake_prop.cpp
        hide/fake_build.cpp
        hide/hide_init.cpp
        hide/phdr_hider.cpp
)

# syscall hook 模块：vApp SO 加载监听 + 全量 svc 插桩 + 运行期分派（见 syscall/）。
#
# 分层（只允许单向依赖）：
#   BinarySyscallFinder  AArch64 机器码里的 svc #0 识别（独立 C API）
#   syscall_scan         机制层：maps 解析、路径判定、当前可执行区间、扫描编排、
#                        Dobby 补丁串行化（PatchGuard）
#   hooks/               具体 syscall 的语义（mprotect 转 r-xp 扫描、open 打印）
#   syscall_hook         策略层：消费者位图 / 观察者分发、加载监听、全量插桩、
#                        preload 入口
set(BOX_SYSCALL_SOURCES
        syscall/BinarySyscallFinder.cpp
        syscall/syscall_scan.cpp
        syscall/hooks/hooks.cpp
        syscall/hooks/mprotect.cpp
        syscall/syscall_hook.cpp
)

# libc CRC 绕过模块：把进程内自读（/proc/<pid>/mem）还原成磁盘镜像（见 crc/），
# 并把“读磁盘目标模块文件”重定向到按活内存生成的镜像文件（crc_snapshot /
# crc_filehook）。不修改映射、link_map、DT_DEBUG；dl_iterate_phdr 的过滤放在
# hide/phdr_hider.cpp（crc 自身不 hook 它）。crc_svcbridge 负责接管检测方在
# 匿名可执行页里的 raw svc 跳板。
set(BOX_CRC_SOURCES
        crc/crc_image.cpp
        crc/crc_snapshot.cpp
        crc/crc_filehook.cpp
        crc/crc_svcbridge.cpp
        crc/crc_memread.cpp
        crc/crc_viewhook.cpp
        crc/crc_init.cpp
)

# Native link 模块：访客进程与宿主进程之间的一条纯 native 通道（见 link/）。
# 按工作范围分两处放：
#   * 本目录 link/ —— 访客侧端点 + 两端共用的协议/传输/数据面/函数表
#       link_protocol   线上格式：事务码 / 定长结构 / 上限（纯 header）
#       link_wire       socket 通道的字节流编解码（纯 header）
#       link_socket     AF_UNIX/SOCK_SEQPACKET 抽象命名空间上的 request/reply + SCM_RIGHTS
#       link_shm        共享内存数据面（大载荷的函数调用走它）
#       link_registry   「按 functionId 调对方函数」的函数表
#       link_hidden     运行期下发的 /proc/self/maps 过滤列表（访客侧专属）
#       link_client     访客侧端点：注册到宿主、接收宿主下发、被宿主反向调用
#   * Bcore/src/main/jni/link/ —— service 侧专属，只编进宿主 libbmlink.so
#       link_service    注册表 + 下发 + 反向调用
#       link_ancestry   沿 /proc/<pid>/stat 的 ppid 链给 native 子进程归属虚拟应用
#
# 没有 binder：native 侧要当服务端得先有一个 AIBinder*，它只能来自
# AIBinder_fromJavaBinder（需要 ART）或向 servicemanager 注册（应用域没有那个
# SELinux 权限）；binder 句柄又不能经 SCM_RIGHTS 传递，fork 继承的 /dev/binder 也
# 因 binder_proc 是 per-open 而不可复用。所以这里只有自己的 socket。
#
# 地址只由 getuid() 推导，不需要任何环境变量 —— exec 出来的 ls / sh 也能注册。
#
# link_service / link_ancestry 故意不在这里：注册表与祖先归属只存在于宿主进程，
# 编译进 libbmlink.so（见 Bcore/src/main/jni/CMakeLists.txt），不随 shim 进入访客进程。
set(BOX_LINK_SOURCES
        link/link_registry.cpp
        link/link_hidden.cpp
        link/link_client.cpp
        link/link_socket.cpp
        link/link_shm.cpp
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
# 因此在 guest 进程里 LD_PRELOAD 它仍然是干净的最小依赖。PLT 后端开启时
# libbytehook.so / libshadowhook.so 会作为 DT_NEEDED 一起进来，它们同样是纯 C、
# 不依赖 STL，对 guest 进程没有额外负担。
add_library(vmpreload SHARED
        ${BOX_CONFIG_SOURCES}
        ${BOX_HOOK_SOURCES}
        ${BOX_HIDE_SOURCES}
        ${BOX_SYSCALL_SOURCES}
        ${BOX_IO_SOURCES}
        ${BOX_CRC_SOURCES}
        ${BOX_LINK_SOURCES}
        ${BOX_PRELOAD_SOURCES}
)

# link 模块不依赖任何系统私有库：socket 与共享内存全是 bionic 的公开接口
# （memfd_create 在 API 30 才有包装，所以走 syscall；取不到就退回 /dev/ashmem，
# 再不行全部走内联消息）。minSdk 23 上功能完整可用。

# 宿主库：只保留宿主进程专属部分（JNI 入口 + lsplant）。
# IO 重定向 / hide / preload 框架全部复用 libvmpreload.so，vmcore 里对这些
# 符号的引用由链接期写下的 DT_NEEDED 在加载 libvmcore.so 时一并解析。
add_library(vmcore SHARED
        vmcore.cpp

        lsplant/lsplant-loader.cpp
        lsplant/lsplant-helper.cpp
        lsplant/lsplant-bridge.cpp
        lsplant/lsplant-unhook-guard.cpp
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

# ---------------------------------------------------------------------------
# 预编译头（PCH）
#
# 本目录 59 个 TU 的编译时间几乎全花在反复解析 libc / NDK / STL 头上：ninja 日志里
# 连 map_hider.cpp 这种几百行的文件单次都要 8~9s，而这个模块是整次构建里最贵的一段
# （buildCMakeDebug 44.7s）。PCH 把这批头的解析结果缓存一次，之后每个 TU 只剩映射。
#
# target_precompile_headers 会自动处理语言/标志差异：PCH 用与 TU 相同的编译参数
# 构建（-std=c++20、-fexceptions -frtti、-D_GNU_SOURCE），不一致时 clang 会自行
# 放弃复用而不是报错。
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

# _GNU_SOURCE 全局定义（只给这两个 target，Dobby 不受影响）。
#
# 15 个 TU 在文件第一行自己 #define 它，且都带 #ifndef 守卫 —— 这里再定义一次只是
# 把那些 #define 变成空操作，不会重复定义。
#
# 必须定义在 CMake 层、而不是只写进 prefix.h：clang 要求「PCH 的宏状态」与「TU 的
# 宏状态」一致才复用。若命令行上没有 -D_GNU_SOURCE，那些 TU 会在自己 #define 之后
# 进入 GNU 模式，与 PCH 记录的状态不符，clang 会静默丢弃 PCH —— 编译照常成功，
# 只是完全没加速，这种问题很难发现。
target_compile_definitions(vmpreload PRIVATE _GNU_SOURCE)
target_compile_definitions(vmcore PRIVATE _GNU_SOURCE)

# 查找并链接必要的库
find_library(log-lib log)
find_package(lsplant REQUIRED CONFIG)
find_package(xz REQUIRED CONFIG)

message(STATUS "xz_FOUND = ${xz_FOUND}")
message(STATUS "xz_DIR = ${xz_DIR}")
message(STATUS "xz_TARGETS = ${xz_TARGETS}")
target_compile_definitions(vmcore PRIVATE LSPLANT_HELPER_HAS_XZ)

# vmcore 目前不 include hook/ 下的后端头文件（lsplant 自己直接调 DobbyHook，
# 按 DEVELOPER.md 不纳入后端切换），也不需要那套常量 —— 留着这行只是提醒：
# 如果以后 vmcore 要用 hook/ 的头文件，从这里加。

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

# bytehook / shadowhook / lsplt 走 AAR 里发布的 prefab 包（见
# Bcore/box-native/build.gradle），不在源码树里 add_subdirectory：
#   - bytehook、shadowhook 的 CMakeLists 都要求 cmake_minimum_required(VERSION
#     4.0.2)，本项目用的是 3.22.1，直接引入会配置失败；
#   - bytehook、shadowhook 都用 -Weverything -Werror 编译，跟着 NDK 升级容易炸；
#   - lsplt 的 CMakeLists 在 LSPLT_STANDALONE=ON 时要 find_package(cxx)，而本项目
#     已经 exclude 了 dev.rikka.ndk.thirdparty:cxx，只能用它发布出来的 prefab 库。
#
# 依赖关系必须显式写出来：三个 AAR 的 prefab.json 里 dependencies 都是空的，
# find_package(bytehook) 不会自动带出 shadowhook。libbytehook.so 的
# DT_NEEDED 里有 libshadowhook.so，链接期不需要它的符号，但运行期必须能
# 在同一目录（或 search path）里找到，因此 shadowhook 也必须被链接进来，
# 由 Gradle 打包进 APK 的 jni 目录。
find_package(shadowhook REQUIRED CONFIG)
find_package(bytehook REQUIRED CONFIG)
find_package(lsplt REQUIRED CONFIG)

# shim 只需要这几个库和系统库，保持最小依赖，方便 LD_PRELOAD 进 guest 进程。
#
# ByteHook 本身不调用 shadowhook_init()（Java 层的 ByteHook.init() 才会），
# 纯 native 场景由 hook/bytehook/bytehook_backend.cpp 负责调用；inline 后端选了
# ShadowHook 时也走同一个 box::hook::shadowhook_prepare()（幂等），见那里的注释。
target_link_libraries(vmpreload
        PRIVATE
        dobby
        shadowhook::shadowhook
        bytehook::bytehook
        lsplt::lsplt
        ${log-lib}
)

# 访客进程是 LD_PRELOAD 进 libvmpreload.so 的，DT_NEEDED 里的
# libbytehook.so / libshadowhook.so / liblsplt.so 必须和它落在同一目录：
#   - io/exec_shim.cpp 的 kShimLibraries 负责把这些库一起解包到 .shim；
#   - $ORIGIN 让链接器优先在 libvmpreload.so 自己的目录里找，同时也是
#     libc++_shared 的兜底（优先从 guest 的 $PREFIX/lib 解析，见
#     io/exec_env.cpp 的 LD_LIBRARY_PATH）。
set_target_properties(vmpreload PROPERTIES
        BUILD_RPATH "$ORIGIN"
        INSTALL_RPATH "$ORIGIN"
)
