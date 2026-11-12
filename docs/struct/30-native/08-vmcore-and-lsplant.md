# 08 · vmcore JNI 入口与 LSPlant 封装

> 本文讲 `Bcore/box-native/src/main/jni/vmcore.cpp`、`jni/lsplant/` 与 `Bcore/box-native/src/main/java/`：两个 so 为什么分开、JNI 入口暴露什么、以及 LSPlant 的使用边界。这是 Native 层与 Java 层唯一的正面接缝。

## 两个 so 为什么分开

`Bcore/box-native/src/main/jni/CMakeLists.txt` 产出两个访客侧 so：

| so | 编什么 | 怎么进进程 |
|---|---|---|
| **`libvmpreload.so`** | `hook + io + hide + syscall + crc + link + preload` **全量**（7 组 `BOX_*_SOURCES`），**不**链接 `lsplant` / `xz` | **`LD_PRELOAD` 注入访客原生进程**（包括纯原生 ELF 直接执行产生的进程 —— 它们**没有 ART / 没有 java space**） |
| **`libvmcore.so`** | **只编 `vmcore.cpp`（JNI 入口）+ `lsplant/{lsplant-loader,lsplant-helper,lsplant-bridge}.cpp`** | 只在**有 ART 的访客进程**里由 Java `System.loadLibrary("vmcore")` 加载；通过 **`DT_NEEDED` 依赖 `libvmpreload.so`** |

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
- `libvmcore.so` 的 `target_link_libraries(vmcore PRIVATE vmpreload dobby lsplant::lsplant xz::liblzma.so log)`；`find_package(lsplant REQUIRED CONFIG)` 只挂在 `vmcore` 一侧。
- 宿主进程自身也通过 `libvmcore.so` 的 `DT_NEEDED` 链把 `libvmpreload.so` 带进来（环境里没有 `LD_PRELOAD`），`native_initPreload()` 与访客 constructor 共用同一套模块回调、幂等。

## `vmcore.cpp`：JNI 入口（187 行）

| 位置 | 符号 | 职责 |
|---|---|---|
| `vmcore.cpp:18` | `#define VMCORE_CLASS "xin/micro/blackbox/client/VMCore"` | JNI `FindClass` 的**唯一两个类之一** |
| `vmcore.cpp:44` | `JNI_OnLoad` | 建 `InitLsplant` 链路；**不做动态注册**（`registerMethod` 已注释，全靠 `Java_*` 符号名匹配） |
| `vmcore.cpp:70` | `native_initPreload` | 触发 `preload::run()`（与 constructor 同一套回调，幂等） |
| `vmcore.cpp:86` | `native_fakeBuild` | 调 `hide/fake_build` 覆写 `android.os.Build` |
| `vmcore.cpp:115` | `native_setHideFeatures` | JNI → `hide_policy::set_hide_features()` + 重跑 `verify_map_view()` 自检 |
| `vmcore.cpp:130` | `native_getHideFeatures` | 读回当前 7 位掩码 |
| `vmcore.cpp:16` | `extern "C" bool InitLsplant(JNIEnv*)` | lsplant 初始化声明 |

> **JNI `FindClass` 只有两处**：`xin/micro/blackbox/client/VMCore`（`vmcore.cpp:72`/`:79`）与 `android/os/Build`（`hide/fake_build.cpp:37`，`SetStaticObjectField` 覆写 `static final` 字段，JNI 写 final 是合法的）。加新 JNI 类前先确认这个边界。

## Java 薄封装（`Bcore/box-native/src/main/java/xin/micro/blackbox/`）

| 文件 | 职责 |
|---|---|
| `client/VMCore.java` | `load()`（`System.loadLibrary("vmcore")` + `native_initPreload()`，`synchronized` + `volatile loaded` 幂等）；`native_initPreload` / `native_initIoRedirect` / `native_fakeBuild` / **`native_setVpid(int)`** / **`native_setHideFeatures(int)`** / **`native_getHideFeatures()`** 全部 native；`isLoaded()`；`:62-80` 七位掩码 javadoc |
| `client/native-README.md` | Native 侧使用说明 |
| `dexkit/DexKitCompat.java` | DexKit 兼容封装（插件扫描访客 dex 用，需显式 `System.loadLibrary("dexkit")`） |
| `lsplant/HookCallbackBridge.java` | LSPlant 回调桥 |
| `lsplant/HookCallback.java` | 回调接口 |
| `lsplant/HookHandle.java` | Hook 句柄 |
| `lsplant/LSPlantHook.java` | `hookMethod` / `hookConstructor` 等入口 |
| `lsplant/WARN.md` | **使用限制**：「lsplant 带领的 hook 方法仅可用于调试 不应该用于功能」+ 构造方法 hook 示例（`hookConstructor` / `HookCallback` / `invokeOriginal`，**一个 Constructor 只能 hook 一次，重复抛 `IllegalStateException`**） |

`VMCore.java:54-57` 的 `native_fakeBuild()` javadoc 列出实际覆写字段：`BRAND` / `MANUFACTURER` / `MODEL` / `PRODUCT` / `DEVICE` / `BOARD` / `HARDWARE`（`hide/fake_build.cpp:16-22` 给的是 samsung / SM-F9560 / q6q / qcom）。`native_setHideFeatures` 的 javadoc（`:62-80`）与 [04-hide.md](./04-hide.md) 的 7 位表一一对应，并明确「**已经安装的 hook 不会被卸载；关闭某一项只是让它在之后的回调里不再改写**」。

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

## 硬约束 / 陷阱（速查）

- 新增 JNI native 方法：`vmcore.cpp` 注册 + `VMCore.java` 声明同步改；`FindClass` 不要超出两个类。
- 新增 `jni/lsplant/*.cpp` 必须同步改 `CMakeLists.txt`（`vmcore` target 显式列举）；**绝不要**把 lsplant / xz 加进 `vmpreload` 的 `target_link_libraries`。
- `VMCore.load()` 必须保持幂等（`loaded` volatile + `synchronized`）；`native_initPreload()` 与 constructor 共用回调。
- `native_setHideFeatures(int)` 是**整体覆盖**，调用前先 `native_getHideFeatures()` 按位改（javadoc `:79`）；已装 hook 不卸载。
- `native_fakeBuild()` 必须在 ART 启动后、业务读 `Build` 字段之前调。
- 一个 `Constructor` 只能 hook 一次，重复 `IllegalStateException`（`WARN.md`）。
- **主项目禁止用 LSPlant**，插件才用；这条是 DEVELOPER.md 硬规则，不因 `libvmcore.so` 里编了桥而松动。

## 延伸阅读

- [../10-modules/lib-lsplant.md](../10-modules/lib-lsplant.md) — `:Bcore:lib-lsplant` 仅 AAR、prefab 配置、仅供插件
- [../40-plugins/README.md](../40-plugins/README.md) — 插件自带 lsplant / Dobby / DexKit 的使用边界
- [./01-overview.md](./01-overview.md) — 「有些进程没有 java space」、两平面分工、constructor 门控
- [../../../DEVELOPER.md](../../../DEVELOPER.md) — 「lsplant 仅供插件」「无 java space」原文
