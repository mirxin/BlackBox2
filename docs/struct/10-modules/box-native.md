# :Bcore:box-native — Native 层模块

> `com.android.library` 模块，`namespace xin.micro.blackbox.nativ`，`src/main/` 共 **90 个文件**
> （jni 81 + java 8 + `AndroidManifest.xml`）。
> 产出两个 `.so`：`libvmpreload.so`（全量访客侧 shim，`LD_PRELOAD` 注入）与
> `libvmcore.so`（只 `vmcore.cpp` JNI 入口 + lsplant，靠 `DT_NEEDED` 依赖 `vmpreload`）。
> 同时提供少量 Java 薄封装（VMCore / DexKitCompat / lsplant Java 桥）。

配置来源：[`../../../Bcore/box-native/build.gradle`](../../../Bcore/box-native/build.gradle)、
[`../../../Bcore/box-native/src/main/jni/CMakeLists.txt`](../../../Bcore/box-native/src/main/jni/CMakeLists.txt)。

---

## 职责 / 定位

- Native Hook 后端（Dobby / ShadowHook / ByteHook / LSPLT）、IO 路径重定向与 exec 注入、反检测（hide）、
  syscall 插桩、CRC 绕过、native link 访客侧/共用代码、LSPlant 加载，全在这一模块。
- 访客原生进程（含 `exec` 出来的 `sh` / `logcat` 等**没有 ART / Java space** 的进程）由
  `libvmpreload.so` 通过 `LD_PRELOAD` 注入接管（见 [`../../../DEVELOPER.md`](../../../DEVELOPER.md)）。

### 两个产物（CMakeLists.txt）

| 产物 | 内容 | 加载方式 |
|---|---|---|
| `libvmpreload.so` | `add_library(vmpreload SHARED ...)`：config + hook + common + io + exec + hide + syscall + crc + link + preload + Dobby；**全量**访客侧 shim，不拖入 lsplant/xz | 宿主 exec guest ELF 时注入 `LD_PRELOAD`；宿主进程自身也通过 `libvmcore.so` 的 `DT_NEEDED` 加载它 |
| `libvmcore.so` | `add_library(vmcore SHARED vmcore.cpp + lsplant/lsplant-{loader,helper,bridge,unhook-guard}.cpp)`：只 JNI 入口 + lsplant（**4 个 cpp**），`target_link_libraries(vmcore PRIVATE vmpreload dobby lsplant::lsplant xz::liblzma.so log)` | 访客/宿主 Java 侧 `VMCore.load()` 加载 |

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

> **重构后的总原则**：一个 `box` 命名空间 + 每模块一个类（全 static 成员），**每个子目录只有一个 `<模块>.h`**，`.cpp` 全部平铺（不再有 `hook/dobby/`、`syscall/hooks/` 这类子目录）。

| 子目录 / 文件 | 职责 |
|---|---|
| `CMakeLists.txt` | `project("vm-core")`、`CMAKE_CXX_STANDARD 20`，显式列举全部源文件（见下「硬约束」） |
| `preload.cpp/.h`、`prefix.h`、`prefix_vmcore.h`、`log.h`、`vm_vpid.h` | 通用 preload 入口（`class box::Preload`）：模块通过 `Preload::register_module(name, cb, priority)` 注册初始化回调；`vm_vpid.h` 定义 `kVpidEnvName = "BOX_VPID"`；PCH 头（`log.h` guard 是 `BOX_LOG_H`） |
| `config/config.{h,cpp}` | **框架自有 native 制品名单的唯一存放点**（`class box::Config`：hidden / self / shim / owned directories 四份定长快照）：宿主 `LinkEncapsulation` 下发时整份替换，查询无锁无分配，被 hide / io / hook / syscall 共用。**旧 `framework_config.{h,cpp}` 已改名** |
| `hook/`（`hook.h`、`backends.h`、`hook_backend.cpp`、`dobby_backend.cpp`、`shadowhook_backend.cpp`、`bytehook_backend.cpp`、`lsplt_backend.cpp`、`libc_hook.cpp`、`README.md`） | Hook 机制层（`class box::Hook`）：四个后端（Dobby inline / ShadowHook inline / ByteHook PLT-GOT / LSPLT PLT）+ 符号解析 + trampoline 发布 + `Hook::Once` 门闩；只提供机制不绑定业务符号。旧 `hook_slot.h` / `hook_backend.h` / `hook_config.h` / `hook_once.h` / `self_libraries.h` 与 `hook/{dobby,shadowhook,bytehook,lsplt,libc}/` 子目录**全部删除** |
| `common/util.h`、`common/syscall_util.{h,cpp}` | `class box::Util`（header-only：`format_decimal` / `base_name` / `normalize_path_in_place` / `pread_exact` + `FixedBuffer`）与 ~57 个裸 `sys_*` 系统调用包装。**旧路径 `io/io_util.h` / `io/syscall_util.*` 已搬到这里** |
| `io/`（`io.h` + 18 个 .cpp：`io_install`、`io_state`、`path_util`、`redirect`、`redirect_map`、`open_filter`、`view_filter`、`hooks_*.cpp` 11 个） | **IO 路径重定向**（`class box::Io`）：与 `box-share/PathRedirect.java` 一一对应；路径映射、各类 syscall hook。**10 个 io 头已并入 `io/io.h`；`path_trace` 特性整体删除；`exec_*` 已拆出到 `exec/`** |
| `exec/`（`exec.h` + `exec_util.cpp`、`exec_shim.cpp`、`exec_env.cpp`、`hooks_exec.cpp`） | **从 `io/` 拆出的 exec 子系统**（`class box::Exec`）：`Exec::build_exec_env()` 构造下发 envp、`Exec::resolve_guest_shim()` 定位/解包 shim、`Exec::inspect_exec_file()` 判脚本/ELF、`Io::hooked_execve()` 实现落在这里（声明仍在 `io/io.h`） |
| `hide/`（`hide.h` + `map_hider.cpp`、`phdr_hider.cpp`、`fake_prop.cpp`、`fake_build.cpp`、`hide_init.cpp`） | 反检测（`class box::Hide`）：`/proc/self/maps` 行过滤、`dl_iterate_phdr` 伪装、属性/Build 伪装。**`hide_policy.{h,cpp}` 与 `memory_hider.{h,cpp}` 已删除** —— 能力集合是编译期常量，没有运行期开关 |
| `syscall/`（`syscall.h`、`BinarySyscallFinder.{h,cpp}`、`syscall_scan.cpp`、`syscall_hook.cpp`、`hooks.cpp`、`mprotect.cpp`、`logic.md`） | AArch64 `svc #0` 识别、按消费者插桩、加载监听与运行期分派（`class box::Syscall` + 嵌套 `PatchGuard` / `Hooks`）。**`hooks/` 子目录已删**（`hooks.cpp` / `mprotect.cpp` 平铺；`syscall_scan.h` / `syscall_hook.h` 并入 `syscall.h`；`hooks/open.cpp` 整个删除） |
| `crc/`（`crc.h` + `crc_image.cpp`、`crc_snapshot.cpp`、`crc_filehook.cpp`、`crc_svcbridge.cpp`、`crc_memread.cpp`、`crc_viewhook.cpp`、`crc_init.cpp`、`README.md`） | libc/模块 CRC 完整性检测绕过（把进程自读还原成磁盘镜像）。**7 个 `crc_*.h` 已合并成单个 `crc/crc.h`**（269 行，`class box::Crc`） |
| `link/`（`link.h` + `link_client.cpp`、`link_hidden.cpp`、`link_registry.cpp`、`link_socket.cpp`、`link_shm.cpp`） | **只放访客侧 + 两端共用**的 native link 源码（`class box::Link` + 嵌套 `Wire` / `Shm` / `Sock`）。7 个 `link_*.h` 已合并成单个 `link/link.h`；service 侧 `link_service.*` / `link_ancestry.*` 在 `Bcore/src/main/jni/link/`（见 [`../../../AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) §8 / [Bcore.md](./Bcore.md)） |
| `lsplant/`（`lsplant-helper.h`、`lsplant-unhook-guard.h`、`lsplant-loader.cpp`、`lsplant-helper.cpp`、`lsplant-bridge.cpp`、`lsplant-unhook-guard.cpp`） | LSPlant 加载/封装（`class box::LsplantHelper` / `class box::LsplantUnhookGuard`，**仅供插件**）。`lsplant-helper.cpp` 1493 → 787 行 |
| `vmcore.cpp` | `libvmcore.so` 的 JNI 入口（**4 个 native**）。`vmcore.hpp` 是空文件，已删除 |

### Java 侧薄封装（根目录 `Bcore/box-native/src/main/java/xin/micro/blackbox/`）

| 文件 | 职责 |
|---|---|
| `client/VMCore.java` | `VMCore.load()` 与 **4 个 native**（`native_setVpid` / `native_initPreload` / `native_initIoRedirect` / `native_fakeBuild`）的 JNI 锚点（`ClientMain.init()` 调用）。**`native_setHideFeatures` / `native_getHideFeatures` 已删除** |
| `client/native-README.md` | native 层说明 |
| `dexkit/DexKitCompat.java` | DexKit 兼容封装（静态 dex 分析/反混淆） |
| `lsplant/HookCallbackBridge.java`、`HookCallback.java`、`HookHandle.java`、`LSPlantHook.java`、`WARN.md` | LSPlant Java Hook 桥（给插件用；`WARN.md` 记录使用限制） |

### CMake 源文件列表（显式列举）

`CMakeLists.txt` 用 `set(BOX_*_SOURCES ...)` 分组，`add_library` 里展开：

```
BOX_CONFIG_SOURCES    config/config.cpp
BOX_HOOK_SOURCES      hook/hook_backend.cpp + dobby_backend + shadowhook_backend
                      + bytehook_backend + lsplt_backend + libc_hook.cpp        （6 个，平铺）
BOX_COMMON_SOURCES    common/syscall_util.cpp                                   （util.h 是 header-only）
BOX_IO_SOURCES        io/io_state.cpp + path_util + redirect + redirect_map + open_filter
                      + view_filter + hooks_{open,stat,dir,link,meta,fs,perm,temp,mnt,cwd,xattr}
                      + io_install.cpp                                          （18 个）
BOX_EXEC_SOURCES      exec/exec_util.cpp + exec_shim + exec_env + hooks_exec.cpp（4 个）
BOX_HIDE_SOURCES      hide/map_hider.cpp + fake_prop + fake_build + phdr_hider
                      + hide_init.cpp                                           （5 个，无 hide_policy / memory_hider）
BOX_SYSCALL_SOURCES   syscall/BinarySyscallFinder.cpp + syscall_scan + hooks
                      + mprotect + syscall_hook.cpp                             （5 个，无 hooks/ 子目录）
BOX_CRC_SOURCES       crc/crc_image.cpp + crc_snapshot + crc_filehook + crc_svcbridge
                      + crc_memread + crc_viewhook + crc_init.cpp               （7 个）
BOX_LINK_SOURCES      link/link_registry.cpp + link_hidden + link_client
                      + link_socket + link_shm.cpp                              （5 个）
BOX_PRELOAD_SOURCES   preload.cpp
```

---

## 硬约束 / 陷阱

- **CMake 源文件显式列举**（`BOX_CONFIG_SOURCES` / `BOX_HOOK_SOURCES` / `BOX_COMMON_SOURCES` /
  `BOX_IO_SOURCES` / `BOX_EXEC_SOURCES` / `BOX_HIDE_SOURCES` / `BOX_SYSCALL_SOURCES` /
  `BOX_CRC_SOURCES` / `BOX_LINK_SOURCES` / `BOX_PRELOAD_SOURCES`，**共 10 组**）:
  新增 `.cpp` **必须同步改 `CMakeLists.txt`**，否则该文件不参与编译，链接期报
  `undefined reference` / 符号找不到。
- **一个模块一个头**：`config/config.h`、`hook/hook.h`(+`backends.h`)、`common/util.h`(+`syscall_util.h`)、
  `io/io.h`、`exec/exec.h`、`hide/hide.h`、`syscall/syscall.h`、`crc/crc.h`、`link/link.h`、
  `lsplant/lsplant-helper.h`(+`lsplant-unhook-guard.h`)。**不要再拆出 `<模块>_xxx.h`**。
- **单一 `namespace box` + 类静态成员**：`box::Config/Hook/Util/Io/Exec/Hide/Syscall/Crc/Link/Preload/LsplantHelper/LsplantUnhookGuard`。
  不要再写 `namespace box::io` / `namespace box::hook::config` 这类内层命名空间。
- **没有运行期开关**：hide 的 7 位掩码与 `set_map_hider_enabled`、`Syscall::set_all_executive_mem_syscall_hook`、
  `Crc::file_redirect_enabled`、`Io::set_path_trace_enabled` 全部删除；行为由编译期常量决定
  （`Hook::kInlineFramework` / `kPltFramework` / `Syscall::kAllExecutiveMemSyscallHook`）。
- **C 风格约束**：零 lambda、零 `std::function`、零变参模板、零 `std::unique_ptr`（3 处改裸指针 + 显式 delete）。
- **lsplant 仅供插件使用，主项目（`Bcore`）内禁止使用**（[`../../../DEVELOPER.md`](../../../DEVELOPER.md) / §5）：
  调试可临时。`find_package(lsplant REQUIRED CONFIG)` 只挂在 `vmcore` 一侧，
  `vmpreload` 刻意不拖入 lsplant/xz，避免在 guest 进程解析 ART 符号。
- **`PathRedirect.java`（box-share）与 `io/redirect.cpp` / `io/redirect_map.cpp` 逻辑必须同步**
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
