# :Bcore:box-native — Native 层模块

> `com.android.library` 模块，`namespace xin.micro.blackbox.nativ`，`src/main/` 共 129 个文件。
> 产出两个 `.so`：`libvmpreload.so`（全量访客侧 shim，`LD_PRELOAD` 注入）与
> `libvmcore.so`（只 `vmcore.cpp` JNI 入口 + lsplant，靠 `DT_NEEDED` 依赖 `vmpreload`）。
> 同时提供少量 Java 薄封装（VMCore / DexKitCompat / lsplant Java 桥）。

配置来源：[`../../../Bcore/box-native/build.gradle`](../../../Bcore/box-native/build.gradle)、
[`../../../Bcore/box-native/src/main/jni/CMakeLists.txt`](../../../Bcore/box-native/src/main/jni/CMakeLists.txt)。

---

## 职责 / 定位

- Native Hook 后端（Dobby / ShadowHook / ByteHook）、IO 路径重定向、反检测（hide）、
  syscall 插桩、CRC 绕过、native link 访客侧/共用代码、LSPlant 加载，全在这一模块。
- 访客原生进程（含 `exec` 出来的 `sh` / `logcat` 等**没有 ART / Java space** 的进程）由
  `libvmpreload.so` 通过 `LD_PRELOAD` 注入接管（见 [`../../../DEVELOPER.md`](../../../DEVELOPER.md)）。

### 两个产物（CMakeLists.txt）

| 产物 | 内容 | 加载方式 |
|---|---|---|
| `libvmpreload.so` | `add_library(vmpreload SHARED ...)`：config + hook + io + hide + syscall + crc + link + preload + Dobby；**全量**访客侧 shim，不拖入 lsplant/xz | 宿主 exec guest ELF 时注入 `LD_PRELOAD`；宿主进程自身也通过 `libvmcore.so` 的 `DT_NEEDED` 加载它 |
| `libvmcore.so` | `add_library(vmcore SHARED vmcore.cpp + lsplant/lsplant-{loader,helper,bridge}.cpp)`：只 JNI 入口 + lsplant，`target_link_libraries(vmcore PRIVATE vmpreload dobby lsplant::lsplant xz::liblzma.so log)` | 访客/宿主 Java 侧 `VMCore.load()` 加载 |

> 注释明确：`vmpreload` 是 `vmcore` 的依赖，反向不成立（`vmpreload` 不依赖 `vmcore`/lsplant/xz），
> 所以在 guest 进程里 `LD_PRELOAD` 它仍是干净的最小依赖。

### build.gradle 依赖

| 依赖 | 说明 |
|---|---|
| `androidx.annotation:annotation:1.7.0` | Java 注解 |
| `com.fpliu.ndk.pkg.prefab.android.21:xz:5.2.5`（prefab） | lzma 解压（lsplant helper） |
| `project(':Bcore:lib-lsplant')` | LSPlant AAR 封装 |
| `api('org.luckypray:dexkit:2.2.0')`（`exclude dev.rikka.ndk.thirdparty:cxx`） | **必须 `api` 而非 `implementation`**：插件 `compileOnly :box-native` 编译时需要在类路径看到 `org.luckypray.dexkit.*` |
| `com.bytedance:bytehook:1.1.2` | PLT/GOT Hook 后端（prefab: bytehook::bytehook） |
| `com.bytedance.android:shadowhook:2.0.1` | inline Hook 后端（prefab: shadowhook::shadowhook） |
| Dobby（`add_subdirectory(../../../Dobby-latest)`） | inline Hook，vendored 源码，非 Gradle 依赖 |

`externalNativeBuild.cmake path = "src/main/jni/CMakeLists.txt"`，`version = "3.22.1"`；
`buildFeatures.prefab = true`；debug/release 均 `minifyEnabled = false`。

---

## 关键内容

### `src/main/jni/` 子目录表

| 子目录 / 文件 | 职责 |
|---|---|
| `CMakeLists.txt` | `project("vm-core")`、`CMAKE_CXX_STANDARD 20`，显式列举全部源文件（见下「硬约束」） |
| `preload.cpp/.h`、`prefix.h`、`prefix_vmcore.h`、`log.h` | 通用 preload 入口：模块通过 `box::preload::register_module` 注册初始化回调；PCH 头 |
| `config/framework_config.{h,cpp}` | **框架自有 native 制品名单的唯一存放点**（hidden / self / shim / owned directories 四份定长快照）：宿主 `LinkEncapsulation` 下发时整份替换，编译期兜底表只在 service 未连上时生效；查询无锁无分配，被 hide / io / hook / syscall 共用 |
| `hook/`（`hook_backend.*`、`hook_config.h`、`hook_slot.h`、`hook_once.h`、`dobby/`、`shadowhook/`、`bytehook/`、`libc/`、`self_libraries.h`、`README.md`、`docs.md`） | Hook 机制层：三后端（Dobby inline / ShadowHook inline / ByteHook PLT-GOT）+ 符号解析 + trampoline 发布 + 一次门闩；只提供机制不绑定业务符号 |
| `io/`（`redirect.cpp/.h`、`redirect_map.cpp`、`io_state.cpp`、`path_util.cpp`、`open_filter.cpp`、`view_filter.cpp`、`exec_env.cpp`、`exec_shim.cpp`、`hooks_*.cpp` 等） | **IO 路径重定向**：与 `box-share/PathRedirect.java` 一一对应；exec 环境注入、路径映射、各类 syscall hook |
| `hide/`（`hide_policy.cpp`（总开关）、`map_hider.cpp`、`memory_hider.cpp`、`phdr_hider.cpp`、`fake_prop.cpp`、`fake_build.cpp`、`hide_init.cpp`） | 反检测：`/proc/self/maps` 过滤、注入库内存映射替换、属性/Build 伪装 |
| `syscall/`（`BinarySyscallFinder.cpp`、`syscall_scan.cpp`、`syscall_hook.cpp`、`hooks/`、`logic.md`） | AArch64 `svc #0` 识别、全量/按消费者插桩、加载监听与运行期分派 |
| `crc/`（`crc_image.cpp`、`crc_snapshot.cpp`、`crc_filehook.cpp`、`crc_svcbridge.cpp`、`crc_memread.cpp`、`crc_viewhook.cpp`、`crc_init.cpp`、`README.md`） | libc/模块 CRC 完整性检测绕过（把进程自读还原成磁盘镜像） |
| `link/`（`link_client.*`、`link_hidden.*`、`link_protocol.h`、`link_wire.h`、`link_socket.*`、`link_shm.*`、`link_registry.*`） | **只放访客侧 + 两端共用**的 native link 源码；service 侧 `link_service.*` / `link_ancestry.*` 已移到 `Bcore/src/main/jni/link/`（见 [`../../../AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) §8 / [Bcore.md](./Bcore.md)） |
| `lsplant/`（`lsplant-bridge.cpp`、`lsplant-helper.cpp`、`lsplant-loader.cpp`） | LSPlant 加载/封装（**仅供插件**） |
| `vmcore.cpp/.hpp` | `libvmcore.so` 的 JNI 入口 |

### Java 侧薄封装（根目录 `Bcore/box-native/src/main/java/xin/micro/blackbox/`）

| 文件 | 职责 |
|---|---|
| `client/VMCore.java` | `VMCore.load()` / `native_fakeBuild()` 的 JNI 锚点（`ClientMain.init()` 调用） |
| `client/native-README.md` | native 层说明 |
| `dexkit/DexKitCompat.java` | DexKit 兼容封装（静态 dex 分析/反混淆） |
| `lsplant/HookCallbackBridge.java`、`HookCallback.java`、`HookHandle.java`、`LSPlantHook.java`、`WARN.md` | LSPlant Java Hook 桥（给插件用；`WARN.md` 记录使用限制） |

### CMake 源文件列表（显式列举）

`CMakeLists.txt` 用 `set(BOX_*_SOURCES ...)` 分组，`add_library` 里展开：

```
BOX_HOOK_SOURCES      hook/hook_backend.cpp + 三后端 + libc_hook.cpp
BOX_IO_SOURCES        io/*.cpp（redirect / redirect_map / hooks_* / exec_* / filters ...）
BOX_HIDE_SOURCES      hide/hide_policy.cpp 起（总开关必须最前）+ 其余 hide_*.cpp
BOX_SYSCALL_SOURCES   syscall/BinarySyscallFinder.cpp + syscall_scan + hooks/ + syscall_hook
BOX_CRC_SOURCES       crc/crc_image.cpp + crc_snapshot + crc_filehook + ... + crc_init
BOX_LINK_SOURCES      link/link_registry + link_hidden + link_client + link_socket + link_shm
BOX_PRELOAD_SOURCES   preload.cpp
```

---

## 硬约束 / 陷阱

- **CMake 源文件显式列举**（`BOX_HOOK_SOURCES` / `BOX_IO_SOURCES` / `BOX_HIDE_SOURCES` /
  `BOX_SYSCALL_SOURCES` / `BOX_CRC_SOURCES` / `BOX_LINK_SOURCES` / `BOX_PRELOAD_SOURCES`）:
  新增 `.cpp` **必须同步改 `CMakeLists.txt`**，否则该文件不参与编译，链接期报
  `undefined reference` / 符号找不到。
- **lsplant 仅供插件使用，主项目（`Bcore`）内禁止使用**（[`../../../DEVELOPER.md`](../../../DEVELOPER.md) / §5）：
  调试可临时。`find_package(lsplant REQUIRED CONFIG)` 只挂在 `vmcore`/`lsplant` 一侧，
  `vmpreload` 刻意不拖入 lsplant/xz，避免在 guest 进程解析 ART 符号。
- **`PathRedirect.java`（box-share）与 `io/redirect.cpp` / `redirect_map.cpp` 逻辑必须同步**
  （[`../../../DEVELOPER.md`](../../../DEVELOPER.md)）。
- native link 按工作范围分目录：service 侧在 `Bcore/src/main/jni/link/`，不要移回本模块
  （[`../../../AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) §8 0.8.21+ / §5-14）。
- `dexkit` 必须 `api` 而非 `implementation`，否则插件 `compileOnly :box-native` 看不到
  `org.luckypray.dexkit.*`。
- `bmlink` 与 `vmpreload` 编了同一份 `link_registry/socket/shm`，故 `bmlink` 加
  `-Wl,-Bsymbolic` 防同进程符号串味（见 [Bcore.md](./Bcore.md)）。

---

## 延伸阅读

- Native 全系列：[30-native/README.md](../30-native/README.md)、[30-native/01-overview.md](../30-native/01-overview.md)
- Native link 通道：[30-native/07-link-channel.md](../30-native/07-link-channel.md)（完整版 [`../../link.md`](../../link.md)）
- vmcore / lsplant：[30-native/08-vmcore-and-lsplant.md](../30-native/08-vmcore-and-lsplant.md)
- 共享层路径映射：[box-share.md](./box-share.md)
- 硬规则：[50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md)
- 知识库：[`../../../AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) §4 / §5 / §8
