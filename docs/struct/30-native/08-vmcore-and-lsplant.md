# 08 · vmcore JNI 入口与 LSPlant 封装

> 本文讲 `Bcore/box-native/src/main/jni/vmcore.cpp`、`jni/lsplant/` 与 `Bcore/box-native/src/main/java/`：两个 so 为什么分开、JNI 入口暴露什么、以及 LSPlant 的使用边界。这是 Native 层与 Java 层唯一的正面接缝。

## 两个 so 为什么分开

`Bcore/box-native/src/main/jni/CMakeLists.txt` 产出两个访客侧 so：

| so | 编什么 | 怎么进进程 |
|---|---|---|
| **`libvmpreload.so`** | `config + hook + common + io + exec + hide + syscall + crc + link + preload` **全量**（10 组 `BOX_*_SOURCES`），**不**链接 `lsplant` / `xz` | **`LD_PRELOAD` 注入访客原生进程**（包括纯原生 ELF 直接执行产生的进程 —— 它们**没有 ART / 没有 java space**） |
| **`libvmcore.so`** | **只编 `vmcore.cpp`（JNI 入口）+ `lsplant/{lsplant-loader,lsplant-helper,lsplant-bridge,lsplant-unhook-guard}.cpp`（4 个）** | 只在**有 ART 的访客进程**里由 Java `System.loadLibrary("vmcore")` 加载；通过 **`DT_NEEDED` 依赖 `libvmpreload.so`** |

```
  纯原生 ELF 进程 (无 ART)          有 ART 的访客进程
  ┌────────────────────────┐       ┌──────────────────────────────────┐
  │ LD_PRELOAD             │       │ Java: VMCore.load()              │
  │   └ libvmpreload.so    │       │   └ System.loadLibrary("vmcore") │
  │      constructor 跑全套 │       │        └ libvmcore.so            │
  │      模块回调           │       │             DT_NEEDED ──────────┼──► libvmpreload.so
  │  （无 Java、无 JNI）    │       │   JNI: native_initPreload() 等   │
  └────────────────────────┘       └──────────────────────────────────┘
```

- **分开的根因**（呼应 DEVELOPER.md）：`vmpreload` 要靠 `LD_PRELOAD` 进**没有 java space** 的原生进程，因此它**不能**拖入任何需要 ART 符号的库（lsplant / xz 会解析 ART 符号，让这些进程 `exit 127`）。CMake 注释明确：`vmpreload` 是 `vmcore` 的依赖，**反向不成立**。
- `libvmcore.so` 的 `target_link_libraries(vmcore PRIVATE vmpreload dobby lsplant::lsplant xz::liblzma.so log)`；`find_package(lsplant REQUIRED CONFIG)` 只挂在 `vmcore` 一侧，另有 `target_compile_definitions(vmcore PRIVATE LSPLANT_HELPER_HAS_XZ)`。
- 宿主进程自身也通过 `libvmcore.so` 的 `DT_NEEDED` 链把 `libvmpreload.so` 带进来（环境里没有 `LD_PRELOAD`），`native_initPreload()` 与访客 constructor 共用同一套模块回调、幂等。

## `vmcore.cpp`：JNI 入口（约 101 行）

| 位置 | 符号 | 职责 |
|---|---|---|
| `vmcore.cpp:12` | `#define VMCORE_CLASS "xin/micro/blackbox/client/VMCore"` | JNI `FindClass` 的**唯一两个类之一** |
| `vmcore.cpp:38` | `JNI_OnLoad` | 调 `InitLsplant(env)`；**不做动态注册**（没有 `registerMethod`，全靠 `Java_*` 符号名匹配）。lsplant 失败只 `LOGE("LSPlant initialization failed; continuing without it")`，不影响其余功能 |
| `vmcore.cpp:63` | `native_initPreload` | `NewGlobalRef(FindClass(VMCORE_CLASS))` + `box::Preload::run()`（与 constructor 同一套回调，幂等） |
| `vmcore.cpp:70` | `native_initIoRedirect` | `NewGlobalRef(FindClass(VMCORE_CLASS))` + `box::Io::init_file_redirect_hooks()` |
| `vmcore.cpp:79` | `native_fakeBuild` | `box::Hide::apply_fake_build(env)`，失败 `LOGW("fakeBuild: some Build fields were not applied")` |
| `vmcore.cpp:92` | `native_setVpid(jint)` | `box::Link::set_vpid(vpid, /*wait_for_config=*/true)` —— **阻塞到 service 下发 clientconfig** |
| `vmcore.c` | `native_initBinderInterceptor` | `box_binder_java_attach(env)` + `box_binder_install()`；**必须在 Java 线程上调**（`FindClass` 用调用线程的 ClassLoader） |
| `vmcore.c` | `native_registerBinderInterface(jstring)` | `box_binder_register_interface()`；描述符即 AIDL 的 `DESCRIPTOR` |
| `vmcore.c` | `native_binderStats` | `long[4] = {transacts, parsed, matched, intercepted}`，未安装返回 NULL |
| `vmcore.c:10` | `extern "C" bool InitLsplant(JNIEnv*)` | lsplant 初始化声明（实现在 `lsplant/lsplant-helper.cpp`） |

> **JNI native 方法共 7 个**（原有 4 个 + binder 拦截 3 个；后者的完整说明见 [10-binder-interception.md](./10-binder-interception.md)）。曾经的 `native_setHideFeatures(int)` / `native_getHideFeatures()` **已彻底删除** —— hide 不再有任何运行期配置入口，能力集合是编译期常量（见 [04-hide.md](./04-hide.md)）。

> **JNI `FindClass` 只有两处**：`xin/micro/blackbox/client/VMCore`（`vmcore.cpp:65`/`:72`）与 `android/os/Build`（`hide/fake_build.cpp:33`，`SetStaticObjectField` 覆写 `static final` 字段，JNI 写 final 是合法的）。加新 JNI 类前先确认这个边界。

## Java 薄封装（`Bcore/box-native/src/main/java/xin/micro/blackbox/`）

| 文件 | 职责 |
|---|---|
| `client/VMCore.java` | `load()`（`System.loadLibrary("vmcore")` + `native_initPreload()`，`synchronized` + `volatile loaded` 幂等）；**7 个 native**：`native_setVpid(int)`、`native_initPreload()`、`native_initIoRedirect()`、`native_fakeBuild()`，以及 binder 拦截的 `native_initBinderInterceptor()` / `native_registerBinderInterface(String)` / `native_binderStats()`；`isLoaded()` |
| `client/native-README.md` | Native 侧使用说明 |
| `dexkit/DexKitCompat.java` | DexKit 兼容封装（插件扫描访客 dex 用，需显式 `System.loadLibrary("dexkit")`） |
| `lsplant/HookCallbackBridge.java` | LSPlant 回调桥 |
| `lsplant/HookCallback.java` | 回调接口 |
| `lsplant/HookHandle.java` | Hook 句柄 |
| `lsplant/LSPlantHook.java` | `hookMethod` / `hookConstructor` 等入口 |
| `lsplant/WARN.md` | **使用限制**：「lsplant 带领的 hook 方法仅可用于调试 不应该用于功能」+ 构造方法 hook 示例（`hookConstructor` / `HookCallback` / `invokeOriginal`，**一个 Constructor 只能 hook 一次，重复抛 `IllegalStateException`**） |

`VMCore.java:53-56` 的 `native_fakeBuild()` javadoc 列出实际覆写字段：`BRAND` / `MANUFACTURER` / `MODEL` / `PRODUCT` / `DEVICE` / `BOARD` / `HARDWARE`（`hide/fake_build.cpp` 的 `kBuildOverrides[]` 表给的是 samsung / SM-F9560 / q6q / qcom 一类值）。`VMCore.java` 里**没有七位掩码 javadoc 了** —— 那段（原 `:62-80`）随 `native_setHideFeatures` / `native_getHideFeatures` 一起删除。

## LSPlant 硬约束（DEVELOPER.md）

> **「lsplant 是供插件使用的，在主项目(Bcore)内极其不建议(禁止)使用（如果有调试需要可以临时使用）」** —— DEVELOPER.md 原文
> `lsplant/WARN.md`：「lsplant 带领的 hook 方法仅可用于调试 不应该用于功能」

| 边界 | 事实 |
|---|---|
| `:Bcore:lib-lsplant` 模块 | **只是 AAR 依赖封装**，无 `src/main`，仅 `lsplant-6.4-331-standalone.aar`（约 310KB），`artifacts.add("default", ...)` 发布，供 `find_package(lsplant)` 找到 |
| 主项目（Bcore） | **禁止使用**；主项目的 Hook 走 Java 层代理 + Native 后端（[02-hook-backend.md](./02-hook-backend.md)），不许直接用 LSPlant；调试可临时 |
| 插件 | **允许、且专门给插件用**：插件只能拿事件回调，要 hook 访客/系统必须**自己带 lsplant / Dobby / DexKit**（`compileOnly` 引 `:Bcore:lib-lsplant` / `:Bcore:box-native`），见 [../40-plugins/README.md](../40-plugins/README.md) |
| 为什么 `vmpreload` 不链 lsplant | 避免在没有 ART 的 guest 原生进程里解析 ART 符号（`exit 127`） |

> 注意区分两件事：**`libvmcore.so` 里编了 `jni/lsplant/*` 的 C++ 胶水**、且 `find_package(lsplant)` 挂在这一侧，这是「封装/桥」的存在；但「主项目功能代码直接调用 LSPlant 下 ART Hook」仍被禁止，这些桥只给插件（和临时调试）用。见 [../10-modules/lib-lsplant.md](../10-modules/lib-lsplant.md)。

### `jni/lsplant/` 的 C 化现状

本次重构把 lsplant 胶水也 C 化了，四个 `.cpp` + 两个头：

| 文件 | 内容 |
|---|---|
| `lsplant/lsplant-helper.h` | `class box::LsplantHelper`：`typedef void *(*InlineHooker)(void *, void *)`、`typedef bool (*InlineUnhooker)(void *)`、`static bool Init(JNIEnv *, InlineHooker, InlineUnhooker, ...)` |
| `lsplant/lsplant-unhook-guard.h` | `class box::LsplantUnhookGuard`：`struct Redirect`、`Record(JNIEnv*, jobject, jobject)`、`BeforeUnhook`、`AfterUnhook` |
| `lsplant/lsplant-loader.cpp` | `InitLsplant(JNIEnv*)` 的装配 |
| `lsplant/lsplant-helper.cpp` | ELF/dynsym 解析、`InlineHooker` 实现（1493 → 787 行，**显式重排过格式**：4 空格缩进、0 tab、同行大括号、0 行超 110 列） |
| `lsplant/lsplant-bridge.cpp` | JNI 桥 |
| `lsplant/lsplant-unhook-guard.cpp` | unhook 守卫 |

约束（本次重构的不变量，改这里前必读）：

- **`std::string_view` 只剩 3 处，全部在 `lsplant/lsplant-helper.cpp`** —— 因为那是 lsplant AAR 头文件固定的 `lsplant::InitInfo` resolver **签名**，改不了。其余全部改用模块内的 `struct Slice { const char *data; size_t size; }`。
- **零 `std::unique_ptr`**：`ElfImage *g_cache_image` 是裸指针 + 显式 `delete`。
- **unhook guard 的 `std::unordered_map` 改成 malloc/realloc 增长的数组 + 线性扫描**（表很小，线性扫比哈希更快也更省）。

## 硬约束 / 陷阱（速查）

- 新增 JNI native 方法：`vmcore.cpp` 写 `Java_*` 符号 + `VMCore.java` 声明同步改；`FindClass` 不要超出两个类。
- 新增 `jni/lsplant/*.cpp` 必须同步改 `CMakeLists.txt`（`vmcore` target 显式列举）；**绝不要**把 lsplant / xz 加进 `vmpreload` 的 `target_link_libraries`。
- `VMCore.load()` 必须保持幂等（`loaded` volatile + `synchronized`）；`native_initPreload()` 与 constructor 共用回调。
- **hide 没有 JNI 入口**：`native_setHideFeatures` / `native_getHideFeatures` 已删除，不要加回来。要改隐藏行为只能改 `hide/` 里的源码常量。
- `native_fakeBuild()` 必须在 ART 启动后、业务读 `Build` 字段之前调。
- 一个 `Constructor` 只能 hook 一次，重复 `IllegalStateException`（`WARN.md`）。
- **主项目禁止用 LSPlant**，插件才用；这条是 DEVELOPER.md 硬规则，不因 `libvmcore.so` 里编了桥而松动。
- `lsplant-helper.cpp` 里那 3 处 `std::string_view` 是**唯一豁免**；新代码一律用 `Slice`。

## 延伸阅读

- [../10-modules/lib-lsplant.md](../10-modules/lib-lsplant.md) — `:Bcore:lib-lsplant` 仅 AAR、prefab 配置、仅供插件
- [../40-plugins/README.md](../40-plugins/README.md) — 插件自带 lsplant / Dobby / DexKit 的使用边界
- [./01-overview.md](./01-overview.md) — 「有些进程没有 java space」、两平面分工、constructor 门控
- [../../../DEVELOPER.md](../../../DEVELOPER.md) — 「lsplant 仅供插件」「无 java space」原文
