cmake_minimum_required(VERSION 3.22.1)
project("blackbox-link")

# 本库已 C 化（见 Bcore/box-native/src/main/jni/C_STYLE.md），全部是 C11。
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

# 宿主/service 侧的 native link 服务端：注册表 + 下发 + 反向调用。
#
# 按工作范围分两处放，不混在一起：
#   * 本目录 link/ —— 只属于服务进程，只编进 libbmlink.so
#       link/link_service.*   注册表 + 下发 + 反向调用
#       link/link_ancestry.*  native 子进程的祖先归属（只被 link_service 使用）
#   * Bcore/box-native/src/main/jni/link/ —— 两端共用，两个 .so 各编一份
#       link/link.h           协议 / socket 传输 / 共享内存数据面 / 函数表
#       link/link_socket.c    socket 通道（两端共用同一实现）
#       link/link_shm.c       共享内存数据面
#       link/link_registry.c  按 functionId 调对方函数
#     访客侧客户端（link_client.* / link_hidden.*）也在那个目录，只编进
#     libvmpreload.so，不进本库。
#
# link.h 是纯 header，两个 .so 各编译一次，不存在 ABI 共享问题。

set(BOX_NATIVE_JNI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../../../box-native/src/main/jni)

add_library(bmlink SHARED
        bmlink.c

        # service 侧源码（只编进本库）
        link/link_service.c
        link/link_ancestry.c

        # 配置与容器：宿主侧还用到 box_config_library_sets_* 与 box_name_list_*。
        #
        # 旧 C++ 版里 Config::LibrarySets 是纯 header（std::vector 模板 + inline 的
        # empty()），bmlink 只要包含头就能用，从来不链 config.cpp。C 化之后
        # box_config_library_sets_init / _free / _is_empty 都成了 config.c 里的
        # 普通函数，box_name_list_t 的实现也搬进了 containers.c，所以这两份必须
        # 编进本库。
        #
        # 这不产生「两份 Config 快照互相看不见」的问题：宿主进程（:black）只加载
        # libbmlink.so，从不加载 libvmpreload.so，进程里根本没有第二份。两个库
        # 里同名符号的串味风险由下面的 -Bsymbolic 一并挡住。
        ${BOX_NATIVE_JNI_DIR}/config/config.c
        ${BOX_NATIVE_JNI_DIR}/common/containers.c

        # 两端共用的协议 / 传输 / 数据面 / 函数表，源码仍归 box-native
        ${BOX_NATIVE_JNI_DIR}/link/link_registry.c
        ${BOX_NATIVE_JNI_DIR}/link/link_socket.c
        ${BOX_NATIVE_JNI_DIR}/link/link_shm.c
)

target_include_directories(bmlink PRIVATE
        # 本目录：bmlink.c 的 "link/link_service.h"、"link/link_ancestry.h" 从这里解析
        ${CMAKE_CURRENT_SOURCE_DIR}
        # box-native 的 jni 根目录：两端共用的 "link/link.h" / "config/config.h" /
        # "log.h" 都从这一层按带目录的名字引用
        ${BOX_NATIVE_JNI_DIR}
)

target_compile_definitions(bmlink PRIVATE _GNU_SOURCE)

find_library(log-lib log)
target_link_libraries(bmlink PRIVATE ${log-lib})

# 不依赖任何系统私有库：socket 与共享内存都是 bionic 的公开接口，minSdk 23 可用。
#
# C 化之后本库不再需要 libc++_shared：全部 TU 是 C11，没有任何 STL 类型跨 .so
# 传递（link.h 里的线格式全是 POD 结构体与定长缓冲，见其注释）。因此
# Bcore/build.gradle 里那条 -DANDROID_STL=c++_shared 对本库已无实际作用，保留它
# 只是为了让同一份 externalNativeBuild 配置同时服务 libvmpreload.so。
set_target_properties(bmlink PROPERTIES
        BUILD_RPATH "$ORIGIN"
        INSTALL_RPATH "$ORIGIN"
)

# box-native 的 libvmpreload.so 里编了同一份 link_registry / link_socket / link_shm
# （客户端侧），两边符号因此完全同名。正常情况这两个库不会出现在同一个进程里
# （:black 只加载 bmlink，访客进程只加载 vmpreload），但一旦同时存在，动态链接器的
# 全局符号解析会让一边的 register_handler 落到另一边的函数表上 —— 注册在 A、
# 派发在 B，表现为「函数找不到」这种极难排查的问题。
#
# -Bsymbolic 让本库内部引用绑定到自己的定义，彻底消除这种串味；对导出符号无影响。
target_link_options(bmlink PRIVATE -Wl,-Bsymbolic)
