cmake_minimum_required(VERSION 3.22.1)
project("blackbox-link")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 宿主/service 侧的 native link 服务端：注册表 + 下发 + 反向调用。
#
# 只有本模块（libbmlink.so）持有注册表，访客进程用 libvmpreload.so 里的
# link_client（见 Bcore/box-native/src/main/jni/link/）。两边共用同一份线上格式与
# 事务码，源码分别是：
#
#   box-native/src/main/jni/link/link_protocol.h   事务码 / 定长结构 / 上限
#   box-native/src/main/jni/link/link_wire.h       字节流编解码
#   box-native/src/main/jni/link/link_socket.*     socket 通道（两端共用同一实现）
#   box-native/src/main/jni/link/link_shm.*        共享内存数据面
#   box-native/src/main/jni/link/link_registry.*   按 functionId 调对方函数
#   box-native/src/main/jni/link/link_ancestry.*   native 子进程的祖先归属
#   box-native/src/main/jni/link/link_service.*    注册表 + 下发（仅此处编译）
#
# 协议文件是纯 header，两个 .so 各编译一次，不存在 ABI 共享问题。

set(BOX_NATIVE_JNI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../../box-native/src/main/jni)

add_library(bmlink SHARED
        bmlink.cpp

        ${BOX_NATIVE_JNI_DIR}/link/link_service.cpp
        ${BOX_NATIVE_JNI_DIR}/link/link_registry.cpp
        ${BOX_NATIVE_JNI_DIR}/link/link_socket.cpp
        ${BOX_NATIVE_JNI_DIR}/link/link_shm.cpp
        ${BOX_NATIVE_JNI_DIR}/link/link_ancestry.cpp
)

target_include_directories(bmlink PRIVATE
        # 子目录里的文件按 "link/link_service.h"、"log.h" 这样的路径互相引用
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
