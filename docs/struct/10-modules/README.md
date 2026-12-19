# 10-modules — 逐模块代码地图

> 本目录按 **Gradle 模块**逐个说明 BlackBox 的模块划分：7 个真实模块 + 1 个插件概览。
> 每篇给出 `namespace` / `applicationId`、`build.gradle` 关键开关、依赖、`src/main/` 目录树、
> 关键类职责表，以及延伸阅读链接。
>
> 全局分层与进程模型见 [00-overview/README.md](../00-overview/README.md)；
> 逐行依赖总表见本文「真实依赖总表」；更深的实现根因见 [`../../../AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md)。

---

## 目录导航

| 文件 | 模块（Gradle 路径） | 一句话职责 | 源码规模（`src/main/` 文件数） |
|---|---|---|---|
| [app.md](./app.md) | `:app` | 宿主 App：UI + `Application` 入口，打包出唯一 APK | 79 |
| [Bcore.md](./Bcore.md) | `:Bcore` | 框架门面 `BlackBoxCore` + 服务端各 `BxxxManagerService` + `libbmlink.so` | 61（`Bcore/src`） |
| [android-mirror.md](./android-mirror.md) | `:Bcore:android-mirror` | 隐藏 API 反射镜像，让框架以「编译期可见」方式访问 `@hide` 类/方法 | 289 |
| [box-share.md](./box-share.md) | `:Bcore:box-share` | 共享层：AIDL 接口、跨进程实体、路径映射、进程/服务名常量 | 79（含 26 个 `.aidl`） |
| [box-client.md](./box-client.md) | `:Bcore:box-client` | 访客侧 Hook 主体：系统服务代理、Stub 组件、插件 ABI | 150 |
| [box-native.md](./box-native.md) | `:Bcore:box-native` | Native 层：`libvmpreload.so` + `libvmcore.so`（hook/io/hide/syscall/crc/link/lsplant） | 129 |
| [lib-lsplant.md](./lib-lsplant.md) | `:Bcore:lib-lsplant` | LSPlant AAR 封装（仅 AAR，无 `src`），仅供插件使用 | 0（AAR only） |
| [plugins.md](./plugins.md) | `:plugin-kirito` / `:plugin-boxdebug` / `:plugin-example` / `:plugin-xposed` | 插件模块概览（Gradle 层、三铁律、zip 产物） | kirito 15 / boxdebug 24 / example 8 / xposed 34 |

> 「源码规模」是对应 `src/main/` 目录下**全部文件**数（含 `.java` / `.aidl` / `.cpp` / `.h` /
> `res/` / `CMakeLists.txt` / `readme`），用 `find <module>/src/main -type f | wc -l` 得到，
> 用作模块体量的粗略参考，不是 Java 类数量。`lib-lsplant` 没有 `src/main`，只有
> `Bcore/lib-lsplant/lsplant-6.4-331-standalone.aar`。

---

## 真实依赖总表（以 `settings.gradle` + 各模块 `build.gradle` 为准）

```
:app                    -> :Bcore, :Bcore:box-share, :Bcore:box-client（+ androidx.*）
:Bcore                  -> :Bcore:android-mirror, :Bcore:box-share, :Bcore:box-client,
                           :Bcore:box-native, hiddenapibypass:6.2, androidx
:Bcore:box-client       -> :Bcore:android-mirror, :Bcore:box-share, :Bcore:box-native（+ androidx）
:Bcore:box-share        -> :Bcore:android-mirror（+ androidx）
:Bcore:android-mirror   -> （无项目内依赖，最底层；仅 androidx.appcompat）
:Bcore:box-native       -> androidx.annotation:1.7.0, xz:5.2.5(prefab),
                           :Bcore:lib-lsplant, api dexkit:2.2.0,
                           bytehook:1.1.2, shadowhook:2.0.1
:Bcore:lib-lsplant      -> （无项目依赖，仅发布 lsplant-6.4-331-standalone.aar）
:plugin-*               -> compileOnly :Bcore:box-share, :Bcore:box-client, :Bcore:box-native
```

依赖方向（箭头 = 「依赖于」，与 [`../../../Bcore/module.md`](../../../Bcore/module.md) 一致）：

| 模块 | 直接 `project()` 依赖 | 关键三方依赖 |
|---|---|---|
| `:app` | `:Bcore`、`:Bcore:box-share`、`:Bcore:box-client` | androidx appcompat / constraintlayout / recyclerview / viewpager2 / activity / fragment / preference |
| `:Bcore` | `:Bcore:android-mirror`、`:Bcore:box-share`、`:Bcore:box-client`、`:Bcore:box-native` | `org.lsposed.hiddenapibypass:hiddenapibypass:6.2`、androidx appcompat/core |
| `:Bcore:box-client` | `:Bcore:android-mirror`、`:Bcore:box-share`、`:Bcore:box-native` | androidx appcompat |
| `:Bcore:box-share` | `:Bcore:android-mirror` | androidx appcompat |
| `:Bcore:android-mirror` | —（叶子/最底层） | androidx appcompat |
| `:Bcore:box-native` | `:Bcore:lib-lsplant` | `androidx.annotation:1.7.0`、`xz:5.2.5`(prefab)、`api dexkit:2.2.0`、`bytehook:1.1.2`、`shadowhook:2.0.1` |
| `:Bcore:lib-lsplant` | — | 发布 `lsplant-6.4-331-standalone.aar` |
| `:plugin-*` | `compileOnly :Bcore:box-share`、`:Bcore:box-client`、`:Bcore:box-native` | 无（宿主提供运行期类） |

> 模块清单来自 [`../../../settings.gradle`](../../../settings.gradle)：`include ':Bcore' / ':Bcore:android-mirror' / ':Bcore:lib-lsplant' /
> ':Bcore:box-share' / ':Bcore:box-client' / ':Bcore:box-native' / ':app'` 以及四个扁平路径的
> `:plugin-*`（`kirito` / `boxdebug` / `example` / `xposed`，源码在 `box-plugins/plugin-*/`）。

---

## 陷阱 / 约定

- **`Bcore/bin/` 是被忽略的旧源码副本**：`.gitignore` 有 `bin/` 规则，该目录是历史遗留的
  `android-mirror` / `box-client` / `box-share` / `pine-core` 等源码与构建产物副本（含
  `build/intermediates/.../AndroidManifest.xml`）。`glob` / `grep` 全仓时会命中这里的重复文件，
  **一律忽略**，真实源码只认各模块 `src/main/` 下的文件。
- **仓库从来没有 `:main` 模块**：`settings.gradle` 里没有 `include ':main'`，
  [`../../../Bcore/module.md`](../../../Bcore/module.md) 里「`<-main<-share //待实现`」是历史上设想的
  分层，实际并不存在。入口类直接落在 `:app`（`App.java`）与 `:Bcore`（`BlackBoxCore.java`）里。
- **`buildConfig = false` / `aidl` 开关是按需关闭的**：`:app`、`:Bcore`、`:Bcore:box-share`
  关 `buildConfig`；`:Bcore`、`:Bcore:box-client` 关 `aidl`；只有 `:Bcore:android-mirror`、
  `:Bcore:box-share` 开 `aidl = true`。
- **混淆只在 `:app` 的 release 构建发生一次**（`minifyEnabled true` / R8），其余所有模块与
  `:app:debug` 均 `minifyEnabled false`；规则统一在 `gradle/consumer-rules.pro`。
- 主项目（`Bcore`）内**禁止**使用 LSPlant，仅供插件使用（见 [`../../../DEVELOPER.md`](../../../DEVELOPER.md)）。

---

## 延伸阅读

- 全局导航：[docs/struct/README.md](../README.md)
- 分层架构：[00-overview/02-architecture.md](../00-overview/02-architecture.md)
- 硬约束汇总：[50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md)
- 模块依赖分层原文：[`../../../Bcore/module.md`](../../../Bcore/module.md)、[`../../../settings.gradle`](../../../settings.gradle)
- 知识库：[`../../../AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md)（§1 路径表 / §2 构建 / §8 变更）
