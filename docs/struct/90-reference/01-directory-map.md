# 01-directory-map — 完整目录地图

> 一张图看清仓库有哪些目录、各Gradle模块的源码在哪、产物是什么，以及哪些目录是
> **构建产物 / 历史副本**（glob/grep 命中要一律忽略）。路径一律相对仓库根。
>
> 逐模块细节见 [10-modules/README.md](../10-modules/README.md)；
> 依赖分层与路径表的权威来源见仓库根 [`AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md)（§1）。

---

## 1. 仓库主要目录树

只画到「有语义」的层级；`build/`、`.cxx/`、`.gradle/`、`.tmp/`、`logs/`、`Bcore/bin/` 等
产物/历史副本不在树里展开（见第 4 节忽略清单）。

```
BlackBox-Main/                         # 仓库根
├── app/                               # 宿主 App 源码（唯一 APK 模块）
│   ├── src/main/java/                 # App.java / UI / 应用列表 / 设置 / 插件管理 / 性能浮窗
│   ├── src/main/res/                  # 宿主界面资源
│   ├── src/main/AndroidManifest.xml   # 宿主清单（声明 :black 与 :pN 等进程）
│   ├── proguard-rules.pro             # 宿主 UI 规则 + -dontwarn **（仅 8 行）
│   └── build.gradle                   # applicationId xin.micro.blackboxa64；唯一开 R8 的模块
│
├── Bcore/                             # 框架主体（多个 Gradle 模块的父目录，自身也是 :Bcore 模块）
│   ├── src/                           # :Bcore 模块源码（门面 + 服务端 + 宿主侧 native）
│   │   ├── main/java/                 # BlackBoxCore 入口 + server/（进程/包/Activity/Job/账户/定位/Link 服务端）
│   │   ├── main/jni/                  # 宿主侧 native：bmlink.cpp + link/link_service.* + link_ancestry.*
│   │   └── main/AndroidManifest.xml  # 框架 AIDL / 服务声明
│   ├── android-mirror/                # :Bcore:android-mirror —— android.* 隐藏 API 反射镜像
│   │   └── src/main/java/             # mirror.android.* + RefClass/RefMethod/Singleton
│   ├── lib-lsplant/                   # :Bcore:lib-lsplant —— LSPlant 依赖封装（仅 AAR，无 src/main）
│   │   ├── lsplant-6.4-331-standalone.aar
│   │   └── README.md
│   ├── box-share/                     # :Bcore:box-share —— 共享层（AIDL / 实体 / 路径映射 / 常量）
│   │   └── src/main/                  # PathRedirect.java、BEnvironmentX、entity/、share/（含 plugins/ 插件 ABI）、*.aidl
│   ├── box-client/                    # :Bcore:box-client —— 访客侧 Hook 主体（框架代码最多的一层）
│   │   └── src/main/java/             # hook/（含 proxies/ delegate/ fixer/ base/ env/ provider/）、
│   │                                  # stub/ managers/ record/ arthook/ config/ utils/ + BClient / ClientMain
│   ├── box-native/                    # :Bcore:box-native —— Native 层（.so 来源）
│   │   ├── src/main/java/             # VMCore.java（JNI 入口）等极少量 Java
│   │   ├── src/main/jni/              # preload/hook/io/hide/syscall/crc/link/lsplant + vmcore.cpp + CMakeLists.txt
│   │   └── Dobby-latest/              # 内置 Dobby inline hook 引擎源码（第三方）
│   ├── bin/                           # 【忽略】被 .gitignore 的 bin/ 规则吃掉的旧源码副本（含已删的 pine-core）
│   ├── build.gradle                    # :Bcore 构建脚本（含 bmlink 的 externalNativeBuild）
│   ├── module.md                       # 模块依赖分层说明（已标注「以 build.gradle 为准」）
│   └── .gitignore                      # 第一行是 patch 残留（见第 4 节）
│
├── plugins/                           # 全部插件源码（每个子目录一个平铺 Gradle 模块）
│   ├── plugin-kirito-build-push.sh    # 构建 :plugin-kirito 并 adb push 到 /sdcard
│   ├── plugin-boxdebug-build-push.sh  # 构建 :plugin-boxdebug 并 adb push 到 /sdcard
│   ├── plugin-xposed-build-push.sh    # 构建 :plugin-xposed 并 adb push 到 /sdcard
│   ├── plugin-kirito/                 # :plugin-kirito —— QQ 检测修补（含 native）
│   ├── plugin-boxdebug/               # :plugin-boxdebug —— 调试浮窗（纯 Java）
│   ├── plugin-example/                # :plugin-example —— 插件模板（三入口 + 最小 native + README.md）
│   └── plugin-xposed/                 # :plugin-xposed —— Xposed 支持（原 Bcore/box-xposed 模块）
│
├── gradle/                            # 构建脚本 / 规则（非Gradle Wrapper 本体）
│   ├── consumer-rules.pro             # 唯一框架 R8 规则（经 5 个库模块 consumerProguardFiles 打进 AAR）
│   ├── package-plugin.gradle          # 打插件 zip（classes.dex + boxplugin.json [+ lib]）的公共任务
│   ├── plugin-common.gradle           # 插件模块公共构建脚本（compileOnly / arm64 / 统一 zip 产物）
│   └── wrapper/                       # Gradle Wrapper 配置
│
├── doc/                               # 早期设计/排查笔记（单数目录）
│   ├── AboutLaunchApk2.md             # 启动访客 App 的完整调用栈
│   ├── AboutLaunchApk.md              # App 启动流程（ActivityStack 视角）
│   ├── Hooks_About.md                 # Hook 框架笔记
│   ├── Hooks_AboutBinder.md           # Binder 代理 / PackageManager native 签名问题
│   ├── proxyX-readme.md               # proxyX（BinderInvocationStubX）说明（已删类，仅存档）
│   ├── plugin_ai.md                   # 插件系统需求与 boxplugin.json 示例
│   ├── Server_manager-readme.md       # 服务端 manager 设计（mermaid 图）
│   └── README_UESLESS.md              # 自述「没用的 readme」
│
├── docs/                              # 面向使用者的完整设计文档（复数目录）
│   ├── link.md                        # Native link service 完整设计（架构/协议/身份/共享内存/排查）
│   └── struct/                        # 【本套】按架构分层的文档（见下方展开）
│       ├── README.md                  # 全局导航 hub（父 agent 写好）
│       ├── 00-overview/               # 全局概览：定位/分层/进程模型/构建与依赖
│       ├── 10-modules/                # 逐 Gradle 模块代码地图
│       ├── 20-java/                   # Java 层：入口/服务端/Hook 框架/代理/Stub/插件 ABI/共享层
│       ├── 30-native/                 # Native 层：概览/Hook 后端/IO 重定向/反检测/syscall/CRC/link/vmcore
│       ├── 40-plugins/                # 插件体系与四个内置插件
│       ├── 50-guides/                 # 跨层专题：启动链路/硬约束/配置与环境变量
│       └── 90-reference/              # 【本目录】目录地图 / 术语表 / 文档索引
│           ├── README.md
│           ├── 01-directory-map.md
│           ├── 02-glossary.md
│           └── 03-doc-index.md
│
├── script/                            # 仓库内辅助脚本目录
├── .gitignore                         # 根忽略规则（第一行是 patch 残留，见第 4 节）
├── settings.gradle                    # 模块清单 + 插件 projectDir 重定向 + 仓库镜像配置
├── build.gradle                       # 根构建：AGP/compileSdk/NDK/CMake/versionName 等 ext
├── gradle.properties                  # JVM 内存、并行、配置缓存等开关
├── gradlew / gradlew.bat              # Gradle Wrapper 启动脚本
├── AGENTS.md                          # 协作硬约束（只交付代码，不编译/运行/测试）
├── AGENTS_MEMORY.md                   # 知识库：§1 路径 / §2 构建 / §3 Java / §4 native / §5 风险 / §7 参考 / §8 变更
├── DEVELOPER.md                       # 两条必须遵守：PathRedirect 与 redirect.cpp 同步；lsplant 只给插件用
├── README.md                          # 项目简介（黑盒 · BlackBox，免安装运行虚拟应用）
└── binst.sh                           # 开发者本地脚本（构建并安装宿主 APK），默认不要动
```

> `docs/struct/` 下每个 `NN-xxx/` 目录都有一篇 `README.md` 作该层导航，文件清单见
> [03-doc-index.md](./03-doc-index.md)。

---

## 2. 源码规模表

数值为对应 `src/main/` 下**全部文件**数（含 `.java` / `.aidl` / `.cpp` / `.h` / `res/` /
`CMakeLists.txt` / readme），用作模块体量的粗略参考，不是 Java 类数量。
与 [10-modules/README.md](../10-modules/README.md)「源码规模」列一致。

| 模块 / 目录 | 源码目录 | 文件数 | 备注 |
|---|---|---|---|
| `:app` | `app/src/main/` | 80 | 宿主 UI（含通用插件界面容器 `PluginUiActivity`） |
| `:Bcore:android-mirror` | `Bcore/android-mirror/src/main/` | 289 | 隐藏 API 镜像，体量最大 |
| `:Bcore:box-client` | `Bcore/box-client/src/main/` | 154 | Hook 主体（插件 ABI 已搬出） |
| `:Bcore:box-share` | `Bcore/box-share/src/main/` | 86 | 含 26 个 `.aidl` 与 `share/plugins/` 插件 ABI（7 个类） |
| `:Bcore:box-native` | `Bcore/box-native/src/main/` | 129 | native C++20 + 极少量 Java |
| `:Bcore:lib-lsplant` | —（无 `src/main`） | 0（AAR only） | 仅 `lsplant-6.4-331-standalone.aar` |
| `:Bcore` | `Bcore/src/` | 61 | 门面 + 服务端 + 宿主侧 `jni/` |
| `:plugin-kirito` | `box-plugins/plugin-kirito/src/main/` | 15 | 含 native |
| `:plugin-boxdebug` | `box-plugins/plugin-boxdebug/src/main/` | 24 | 纯 Java |
| `:plugin-example` | `box-plugins/plugin-example/src/main/` | 8 | 模板（三入口 + native + 示例界面） |
| `:plugin-xposed` | `box-plugins/plugin-xposed/src/main/` | 34 | 纯 Java，含 `de.robv.android.xposed.*` 模块 ABI |

---

## 3. Gradle 模块 → 源码目录 → 产物

模块名来自 `settings.gradle`；插件模块路径是**平铺的** `:plugin-xxx`，源码落在 `box-plugins/plugin-xxx/`，
插件源码在独立工程 `box-plugins/`；模块路径保持扁平 `:plugin-xxx`（不是 `:plugins:plugin-xxx`）。

| Gradle 模块 | 源码目录 | 主要产物 | 说明 |
|---|---|---|---|
| `:app` | `app/` | **APK**（`xin.micro.blackboxa64`） | 仓库唯一可安装 APK；release 唯一开 R8 |
| `:Bcore` | `Bcore/src/` | AAR + `libbmlink.so` | 框架门面 + 服务端；`Bcore/src/main/jni/` 编宿主侧 native link 库 |
| `:Bcore:android-mirror` | `Bcore/android-mirror/` | AAR | 编译期可见的 `android.*` 隐藏 API 镜像，最底层 |
| `:Bcore:box-share` | `Bcore/box-share/` | AAR | 共享实体 / AIDL / `PathRedirect.java` / 插件 ABI |
| `:Bcore:box-client` | `Bcore/box-client/` | AAR | 访客侧 Hook 框架 / Stub（插件 ABI 已搬到 box-share） |
| `:Bcore:box-native` | `Bcore/box-native/` | AAR + `libvmpreload.so` + `libvmcore.so` | `libvmpreload.so` 由 `LD_PRELOAD` / `DT_NEEDED` 进访客进程 |
| `:Bcore:lib-lsplant` | `Bcore/lib-lsplant/` | 发布 AAR（`lsplant-6.4-331-standalone.aar`） | 仅供插件使用，主项目禁止 |
| `:plugin-kirito` | `box-plugins/plugin-kirito/` | **`kirito.zip`** | 插件产物是 zip，**不是 APK** |
| `:plugin-boxdebug` | `box-plugins/plugin-boxdebug/` | `boxdebug.zip` | 同上 |
| `:plugin-example` | `box-plugins/plugin-example/` | `example.zip` | 同上 |
| `:plugin-xposed` | `box-plugins/plugin-xposed/` | `xposed.zip` | 同上；宿主里不再有 xposed 包 |

插件 zip 由 `box-plugins/gradle/package-plugin.gradle` 从 `assembleRelease` 的 APK 里抽出
`classes.dex` + `boxplugin.json` [+ `lib/arm64-v8a/*.so`] 重新打包，产物名 `<id>.zip`
（`id` 必须等于 `boxplugin.json` 的 `"id"` 与文件名，见 [02-glossary.md](./02-glossary.md)）。

真实依赖方向（以 `settings.gradle` + 各模块 `build.gradle` 为准，
[`Bcore/module.md`](../../../Bcore/module.md) 记的是理想分层方向）：

```
:app                  -> :Bcore, :Bcore:box-share, :Bcore:box-client
:Bcore                -> :Bcore:android-mirror, :Bcore:box-share, :Bcore:box-client, :Bcore:box-native
:Bcore:box-client     -> :Bcore:android-mirror, :Bcore:box-share, :Bcore:box-native
:Bcore:box-share      -> :Bcore:android-mirror
:Bcore:box-native     -> :Bcore:lib-lsplant（+ prefab: bytehook / shadowhook / lsplt / dexkit / xz）
:plugin-*             -> compileOnly :Bcore:box-share, :Bcore:box-client, :Bcore:box-native
```

---

## 4. 产物 / 历史副本：一律忽略

| 目录 | 性质 | 为什么忽略 |
|---|---|---|
| 各模块 `build/`（含根 `build/`） | 构建产物 | 编译中间物，会与 `src/` 同名文件混淆 |
| `Bcore/bin/` | **被 `bin/` 规则忽略的旧源码副本** | 含早已不存在的 `pine-core` 模块、老版 `consumer-rules.pro`，`grep`/`glob` 很容易命中；真源码在同名的 `Bcore/<模块>/src/main/` 下 |
| 各模块 `.cxx/` | CMake/Gradle native 产物 | 构建中间物 |
| 根 `.gradle/` | Gradle 缓存 | 构建中间物 |
| `.tmp/` | 临时查资料（AOSP 摘录、SDK、AGP 解包等） | gitignored；注意 `.tmp/status.md` 属**另一个项目**，与本仓库无关 |
| `logs/` | 开发者手动抓的日志（`kuwo.log` 等） | gitignored，非源码 |

---

## 5. 硬约束 / 陷阱

- **两个 `.gitignore` 第一行是 patch 残留**：根 `.gitignore` 与 `Bcore/.gitignore` 第一行都是
  `@@ -0,0 +1,84 @@`（一次 diff/patch 应用时被当成文件内容提交）。它只是条无意义的忽略模式，
  不影响构建，**不要删、不要顺手重构**，编辑这两个文件时改动越少越好。见
  [`AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) §7。
- **`Bcore/bin/` 是噪音源不是源码**：凡命中 `Bcore/bin/...` 的路径一律当历史副本忽略。
- **产物与源码不要混读**：本文「源码」一律指各模块 `src/main/`；`build/`、`.cxx/`、`.gradle/`、
  `.tmp/`、`logs/` 不参与架构说明。
- **插件产物是 zip 不是 APK**：`<id>.zip`（dex + boxplugin.json [+ so]），由
  `box-plugins/gradle/package-plugin.gradle` 生成；`id` ≠ 文件名会加载失败。
- **插件 Gradle 路径平铺**：命令行是 `./gradlew :plugin-kirito:packagePlugin`，不存在
  `:plugins:plugin-kirito`。
- **`binst.sh` 是开发者本地脚本**，默认不动；插件侧的构建+push 脚本在
  `box-plugins/<id>-build-install.sh`（每个插件一份，自行切换到仓库根目录再调用 `./gradlew`）。

---

## 相关文件

- 逐模块代码地图：[10-modules/README.md](../10-modules/README.md)
- 全局导航：[docs/struct/README.md](../README.md)
- 术语表：[02-glossary.md](./02-glossary.md)；文档总索引：[03-doc-index.md](./03-doc-index.md)
- 权威路径表 / 参考 / 变更：[`AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md)（§1 / §7 / §8）
- 模块依赖分层原文：[`Bcore/module.md`](../../../Bcore/module.md)、[`settings.gradle`](../../../settings.gradle)
