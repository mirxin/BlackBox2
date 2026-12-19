# 02 · 分层架构

> 把仓库的 10 个 Gradle 模块按职责分层，给出**以 `build.gradle` 为准**的真实依赖表，
> 并讲清 Java 与 Native 两大平面、三个 `.so` 产物的分工。
> 项目定位见 [01-project.md](./01-project.md)，逐模块代码地图见 [../10-modules/README.md](../10-modules/README.md)。

## 职责 / 定位

BlackBox 的架构可以横切为「Gradle 模块依赖」与「运行平面」两个视角：

- **模块视角**：宿主 UI（`:app`）→ 框架门面 / 服务端（`:Bcore`）→ 访客侧（`:box-client`）
  / 共享实体（`:box-share`）/ 隐藏 API 镜像（`:android-mirror`）/ native（`:box-native`）/ 插件（`:plugin-*`）。
- **平面视角**：**Java Hook 平面**负责系统服务代理与框架入口；**Native 注入平面**通过
  `LD_PRELOAD` / `DT_NEEDED` 把 `.so` 注入访客原生进程，做路径重定向、反检测与 native↔native 通道。

## 关键内容

### ASCII 分层图

```
┌─────────────────────────────────────────────────────────────────┐
│ 宿主 UI 层                                                          │
│   :app  (namespace xin.micro.blackboxa, applicationId ...a64)     │
│   应用列表 / 设置 / 插件管理 / LinkProcessActivity                    │
└───────────────┬─────────────────────────────────────────────────┘
                │ implementation project(':Bcore' / ':Bcore:box-share' / ':Bcore:box-client')
                ▼
┌─────────────────────────────────────────────────────────────────┐
│ 框架门面 / 服务端层                                                 │
│   :Bcore  BlackBoxCore 入口 + server/（AMS/PMS/Activity/广播/…）    │
│           + jni/ → libbmlink.so（宿主 :black 的 native link 服务端） │
└───────┬───────────────┬───────────────┬───────────────┬─────────┘
        │               │               │               │
        ▼               ▼               ▼               ▼
┌──────────────┐ ┌──────────────┐ ┌──────────────┐ ┌──────────────┐
│ :box-client  │ │ :box-share   │ │ :android-    │ │ :box-native  │
│ 访客侧主体    │ │ 共享实体     │ │ mirror       │ │ native 平面   │
│ hook/ env/   │ │ PathRedirect │ │ 隐藏 API     │ │ preload/io/  │
│ plugins/     │ │ ProcessCore  │ │ 反射镜像     │ │ hide/syscall/│
│ stub/ manager│ │ AIDL/实体     │ │ RefClass     │ │ crc/link/    │
└──────┬───────┘ └──────┬───────┘ └──────┬───────┘ └──────┬───────┘
       │                │                │                │
       └────────────────┴────────────────┴────────────────┘
              依赖方向见下表（叶子：android-mirror / box-native）

┌─────────────────────────────────────────────────────────────────┐
│ 插件层 :plugin-{kirito,boxdebug,example,xposed}                     │
│   compileOnly → :Bcore:box-share , :Bcore:box-client , :Bcore:box-native │
│   产物 zip（classes.dex + boxplugin.json [+ lib/arm64-v8a]）        │
│   加载点：ProcessCore.init() 按 ProcessType 选对应 *EntryClass       │
└─────────────────────────────────────────────────────────────────┘
```

### 每层职责

| 层 / 模块 | 职责 |
|---|---|
| `:app`（宿主 UI） | 宿主 App，应用列表 / 设置 / 插件管理 UI；`BlackBoxCore.doCreate()` 由 `MainActivity.onCreate()` 调用；打包出宿主 APK。 |
| `:Bcore`（框架门面 + 服务端） | `BlackBoxCore` 入口（多进程单例）与 `server/` 下进程 / 包 / Activity / 广播 / Job / 账户 / 定位服务端；同时用 `jni/` 编译宿主侧 `libbmlink.so`（link service）。 |
| `:box-client`（访客侧） | Hook 主体：`hook/`（框架 + `proxies/` 各系统服务 + `delegate/` + `fixer/`）、`provider/`、`env/`、`stub/`、`managers/`；在访客进程里安装虚拟 AMS/PMS。插件 ABI 已搬到 `box-share`，这里只派发插件事件。 |
| `:box-share`（共享） | `BEnvironmentX`、`PathRedirect`、实体类、server 共享接口、`utils`（`ProcessCore`、`BuildCompat`）、**`share/plugins/` 插件 ABI**；唯一开 `aidl = true` 的模块。 |
| `:android-mirror`（镜像） | `android.*` 隐藏 API 的反射镜像（`mirror.xxx` + `RefClass` / `RefMethod` / `Singleton`），被上层依赖但不反向依赖别人。 |
| `:box-native`（native） | `src/main/jni/{preload,hook,io,hide,syscall,crc,lsplant,link}` + `vmcore.cpp`；产出访客侧 3 个 `.so` 中的两个，并以 prefab 暴露给插件 / 宿主编译。 |
| `:lib-lsplant` | LSPlant 依赖封装（AAR），仅供插件使用。 |
| `:plugin-*` | 插件源码（`kirito` / `boxdebug` / `example` / `xposed`），运行期由 `ProcessCore.init()` 触发 `PluginManager` 按进程类型反射加载；`compileOnly` 依赖宿主模块。**Xposed 支持也是插件**，宿主核心不含任何 xposed 包。 |

### 真实依赖表（以各模块 `build.gradle` 为准）

| 模块 | `implementation` / `api` / `compileOnly` 依赖 |
|---|---|
| `app` | `project(':Bcore')`、`project(':Bcore:box-share')`、`project(':Bcore:box-client')`（`app/build.gradle` 的 `dependencies`） |
| `Bcore` | `project(':Bcore:android-mirror')`、`project(':Bcore:box-share')`、`project(':Bcore:box-client')`、`project(':Bcore:box-native')`（`Bcore/build.gradle:66-73`） |
| `box-client` | `project(':Bcore:android-mirror')`、`project(':Bcore:box-share')`、`project(':Bcore:box-native')`（`Bcore/box-client/build.gradle:44-46`；`box-xposed` 依赖已删） |
| `box-share` | `project(':Bcore:android-mirror')`（`Bcore/box-share/build.gradle:37`） |
| `box-native` | `project(':Bcore:lib-lsplant')`、bytehook / shadowhook / dexkit / xz 的 Maven prefab 依赖 |
| `plugin-*` | `compileOnly project(':Bcore:box-share')`、`compileOnly project(':Bcore:box-client')`、`compileOnly project(':Bcore:box-native')`（`box-plugins/gradle/plugin-common.gradle` 的 `dependencies`） |

> 这张表与 [`Bcore/module.md`](../../../Bcore/module.md) 开头的「`core<-client<-share`」**理想分层方向**
> 不是一回事：那是当年设想的依赖方向，且文件里已注明「此处文档过时 待更新」并以
> `settings.gradle` / 各 `build.gradle` 为准。**仓库里从来没有 `:main` 这个 Gradle 模块**——
> `settings.gradle` 只声明了 `Bcore` / `android-mirror` / `lib-lsplant` / `box-share` /
> `box-client` / `box-native` / `app` / `plugin-kirito` / `plugin-boxdebug` / `plugin-example` / `plugin-xposed`，
> 当年设想的「`main` 只依赖 share」这一层并不存在，各类入口直接落在 `:app` 与 `:Bcore` 里。
> 新增模块请挂在叶子一侧，不要反向依赖 `box-client`。

### Java 层与 Native 层两大平面

| 平面 | 进入方式 | 负责什么 | 代表代码 |
|---|---|---|---|
| **Java Hook 平面** | 访客进程由 zygote fork，加载宿主 dex | Hook 系统服务、替换 `Instrumentation` / `ClassLoader` / `IBinder`、虚拟 AMS/PMS、插件 ABI、Stub 注入 | `Bcore/box-client/src/main/java/xin/micro/blackbox/client/hook/HookManager.java` 的 `injectAll()`；`Bcore/src/main/java/xin/micro/blackbox/BlackBoxCore.java` |
| **Native 注入平面** | `LD_PRELOAD` / `DT_NEEDED` 注入访客**原生**进程 | libc 路径重定向、maps/phdr 反检测、`svc #0` 观察点、CRC 对抗、native↔native link 通道 | `Bcore/box-native/src/main/jni/preload.cpp` 的 `vm_preload_init()`（constructor，`BOX_VPID` 门控）；`Bcore/box-native/src/main/jni/io/redirect.cpp` |

两者互补：Java 平面只在有 ART 的 Android 应用进程里生效；Native 平面覆盖**访客应用及其所有 exec/fork
出去的原生子进程**（其中很多没有 Java space，见 [03-process-model.md](./03-process-model.md)）。

### 三个 native 产物 `.so`

| 产物 | 内容 | 注入 / 加载方式 | 所属模块 |
|---|---|---|---|
| `libvmpreload.so` | hook + io + hide + syscall + crc + link + preload **全量**（`BOX_HOOK_SOURCES` / `BOX_IO_SOURCES` / `BOX_HIDE_SOURCES` / `BOX_SYSCALL_SOURCES` / `BOX_CRC_SOURCES` / `BOX_LINK_SOURCES` / `BOX_PRELOAD_SOURCES`） | `LD_PRELOAD` 进访客原生进程；`execve` 包装里给 guest 子进程补 `LD_PRELOAD` | `Bcore/box-native/src/main/jni/CMakeLists.txt` |
| `libvmcore.so` | 只有 `vmcore.cpp`（JNI 入口）+ lsplant | 通过 `DT_NEEDED` 依赖 `libvmpreload.so`；由 `System.loadLibrary` 的 `DT_NEEDED` 链带进 zygote fork 的 vapp（环境里没有 `LD_PRELOAD`） | 同上 |
| `libbmlink.so` | `bmlink.cpp` + `link/link_service.cpp` + `link/link_ancestry.cpp`（service 专属）+ 两端共用的 `link_registry/link_socket/link_shm` | 宿主 `:black` 服务进程 JNI 加载（`LinkNative` 的 `System.loadLibrary("bmlink")`），提供 native link 服务端 | `Bcore/src/main/jni/CMakeLists.txt`（`Bcore/build.gradle` 的 `externalNativeBuild`） |

> 事实锚点：`AGENTS_MEMORY.md` §4「产物」与 §4.7 的构建说明。
> `libbmlink.so` 的 service 侧源码放在 `Bcore/src/main/jni/link/`（**不在 box-native**），
> 访客侧 / 两端共用源码放在 `Bcore/box-native/src/main/jni/link/`。

## 硬约束 / 陷阱

- **依赖以 `build.gradle` 为准**，不要拿 `Bcore/module.md` 的理想分层当事实；仓库无 `:main` 模块。
- **插件依赖只能 `compileOnly`**，否则宿主 `instanceof` / 类加载判定会因两份同名类失败（见
  [../50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md)）。
- **新增模块挂叶子侧**，不要反向依赖 `box-client`。
- **native 新增 `.cpp` 必须同步 CMake 显式源文件列表**（`BOX_*_SOURCES`），否则链接期 undefined
  （见 [04-build-and-deps.md](./04-build-and-deps.md)）。

## 延伸阅读

| 链接 | 内容 |
|---|---|
| [./01-project.md](./01-project.md) | 项目定位与技术栈 |
| [./03-process-model.md](./03-process-model.md) | 三类进程与初始化顺序 |
| [./04-build-and-deps.md](./04-build-and-deps.md) | 模块清单、prefab 依赖、产物形态 |
| [../10-modules/README.md](../10-modules/README.md) | 逐模块代码地图 |
| [../20-java/README.md](../20-java/README.md) | Java Hook 平面细节 |
| [../30-native/README.md](../30-native/README.md) | Native 注入平面细节 |
| [../30-native/07-link-channel.md](../30-native/07-link-channel.md) | native link 通道 |
| [../../../Bcore/module.md](../../../Bcore/module.md) | 模块依赖分层原始说明 |
| [../../../AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) | §1 路径表 / §4 native 产物 / §4.7 link 构建 |
