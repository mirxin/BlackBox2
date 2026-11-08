cmake_minimum_required(VERSION 3.22.1)
project("blackbox-link")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 宿主/service 侧的 native link 服务端：注册表 + 下发 + 反向调用。
#
# 按工作范围分两处放，不混在一起：
#   * 本目录 link/ —— 只属于服务进程，只编进 libbmlink.so
#       link/link_service.*   注册表 + 下发 + 反向调用
#       link/link_ancestry.*  native 子进程的祖先归属（只被 link_service 使用）
#   * Bcore/box-native/src/main/jni/link/ —— 两端共用，两个 .so 各编一份
#       link_protocol.h       事务码 / 定长结构 / 上限
#       link_wire.h           字节流编解码
#       link_socket.*         socket 通道（两端共用同一实现）
#       link_shm.*            共享内存数据面
#       link_registry.*       按 functionId 调对方函数
#     访客侧客户端（link_client.* / link_hidden.*）也在那个目录，只编进
#     libvmpreload.so，不进本库。
#
# 协议文件是纯 header，两个 .so 各编译一次，不存在 ABI 共享问题。

set(BOX_NATIVE_JNI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../../box-native/src/main/jni)

add_library(bmlink SHARED
        bmlink.cpp

        # service 侧源码（只编进本库）
        link/link_service.cpp
        link/link_ancestry.cpp

        # 两端共用的协议 / 传输 / 数据面 / 函数表，源码仍归 box-native
        ${BOX_NATIVE_JNI_DIR}/link/link_registry.cpp
        ${BOX_NATIVE_JNI_DIR}/link/link_socket.cpp
        ${BOX_NATIVE_JNI_DIR}/link/link_shm.cpp
)

target_include_directories(bmlink PRIVATE
        # 本目录：bmlink.cpp 的 "link/link_service.h"、service 文件之间的
        # "link/link_ancestry.h" 从这里解析
        ${CMAKE_CURRENT_SOURCE_DIR}
        # box-native 的 link/ 子目录：两端共用头按 "link_protocol.h" /
        # "link_wire.h" / "link_socket.h" 这样的裸名互相引用
        ${BOX_NATIVE_JNI_DIR}/link
        # box-native 的 jni 根目录：link/ 下的文件按 "log.h" 引用日志头
        ${BOX_NATIVE_JNI_DIR}
)

target_compile_definitions(bmlink PRIVATE _GNU_SOURCE)

find_library(log-lib log)
target_link_libraries(bmlink PRIVATE ${log-lib})

# 不依赖任何系统私有库：socket 与共享内存都是 bionic 的公开接口，minSdk 23 可用。
#
# -DANDROID_STL=c++_shared 由 Bcore/build.gradle 的 externalNativeBuild.arguments
# 传入，保证与 libvmpreload.so 用同一份 libc++_shared（两个 .so 会在同一进程里互相
# 传 std::vector）。
set_target_properties(bmlink PROPERTIES
        BUILD_RPATH "$ORIGIN"
        INSTALL_RPATH "$ORIGIN"
)

# box-native 的 libvmpreload.so 里编了同一份 link_registry / link_socket / link_shm
# （客户端侧），两边的 C++ 符号因此完全同名。正常情况这两个库不会出现在同一个进程里
# （:black 只加载 bmlink，访客进程只加载 vmpreload），但一旦同时存在，动态链接器的
# 全局符号解析会让一边的 register_handler 落到另一边的函数表上 —— 注册在 A、派发在 B，
# 表现为「函数找不到」这种极难排查的问题。
#
# -Bsymbolic 让本库内部引用绑定到自己的定义，彻底消除这种串味；对导出符号无影响。
target_link_options(bmlink PRIVATE -Wl,-Bsymbolic)
