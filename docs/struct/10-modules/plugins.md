# 插件模块概览（Gradle 层）

> 本文件讲**插件在构建系统里是什么、怎么被打成 zip、以及三条不能破的约定**。
> 插件运行期的加载机制、ABI、三进程入口、事件见 [40-plugins/README.md](../40-plugins/README.md)
> 与 [20-java/06-plugin-system.md](../20-java/06-plugin-system.md)。

---

## 职责 / 定位

插件已独立为 `box-plugins/` Gradle 工程，源码在 `box-plugins/plugin-xxx/`，Gradle 路径是**扁平**的（不带
`:plugins:` 前缀）。宿主工程不再 include 任何插件模块；`box-plugins/settings.gradle` 同时把
宿主库模块 `:Bcore:box-share` / `:Bcore:box-client` / `:Bcore:box-server` / `:Bcore:box-native`
按源码 include 进来供 `compileOnly` 使用：

| Gradle 路径 | 源码目录 | `ext.pluginId` | `namespace` | 入口 | native |
|---|---|---|---|---|---|
| `:plugin-kirito` | `box-plugins/plugin-kirito/` | `kirito` | `com.kirito.plugin` | `client` | 有 `src/main/cpp/CMakeLists.txt` |
| `:plugin-boxdebug` | `box-plugins/plugin-boxdebug/` | `boxdebug` | `com.boxdebug` | `client` | 无（纯 Java） |
| `:plugin-example` | `box-plugins/plugin-example/` | `example` | `com.example.plugin` | `client`+`main`+`service` | 有（模板带 `native-lib.cpp`） |
| `:plugin-xposed` | `box-plugins/plugin-xposed/` | `xposed` | `com.blackbox.plugin.xposed` | `client`+`main` | 无（纯 Java，走宿主 lsplant） |
| `:plugin-cfxf` | `box-plugins/plugin-cfxf/` | `cfxf` | `com.example.cfxf` | `client` | 有 `src/main/cpp/CMakeLists.txt` |
| `:plugin-mc` | `box-plugins/plugin-mc/` | `mc` | `com.kael.texinject` | `client` | 有 `src/main/cpp/CMakeLists.txt` |

**PATH 映射**（[`../../../box-plugins/settings.gradle`](../../../box-plugins/settings.gradle)，在 `box-plugins/` 目录下运行 wrapper）：

```groovy
include ':plugin-kirito'
include ':plugin-boxdebug'
include ':plugin-example'
include ':plugin-xposed'
include ':plugin-cfxf'
include ':plugin-mc'

project(':plugin-kirito').projectDir   = file('plugin-kirito')
project(':plugin-boxdebug').projectDir = file('plugin-boxdebug')
project(':plugin-example').projectDir  = file('plugin-example')
project(':plugin-xposed').projectDir   = file('plugin-xposed')
project(':plugin-cfxf').projectDir     = file('plugin-cfxf')
project(':plugin-mc').projectDir       = file('plugin-mc')

// 宿主库模块（源码在 ../Bcore/...）仅供插件 compileOnly 使用
include ':Bcore', ':Bcore:android-mirror', ':Bcore:lib-lsplant',
        ':Bcore:box-share', ':Bcore:box-client', ':Bcore:box-server', ':Bcore:box-native'
```

> 源码物理上在 `box-plugins/` 下，命令行/文档里仍写 `:plugin-kirito`；构建前先 `cd box-plugins`。

---

## 关键内容

### 依赖规则（三铁律之一）

每个插件的 `build.gradle` 极简（`plugins{}` + `ext.pluginId` + `namespace` + `apply from`），
公共约定全部在 [`../../../box-plugins/gradle/plugin-common.gradle`](../../../box-plugins/gradle/plugin-common.gradle)：

```groovy
dependencies {
    compileOnly project(':Bcore:box-share')
    compileOnly project(':Bcore:box-client')
    compileOnly project(':Bcore:box-native')
}
```

> **只能 `compileOnly`**：插件 dex 在宿主的 `DexClassLoader` 里运行，运行期所需类由宿主提供。
> 若用 `implementation`，`BlackBoxPlugin` / `PluginApi` 会被再打一份进插件 dex，宿主
> `PluginManager` 的 `instanceof` 判定直接失败（两份类不同 ClassLoader）。
>
> `box-share` 是插件 ABI 的家（`xin.micro.blackbox.share.plugins.*`），所以它是**必需的**；
> `box-client` / `box-native` 只在写虚拟进程逻辑或调 lsplant / Dobby 时才用得上。

### 构建脚本

| 脚本 | 职责 |
|---|---|
| [`../../../box-plugins/gradle/plugin-common.gradle`](../../../box-plugins/gradle/plugin-common.gradle) | SDK/Java 版本、`arm64-v8a`、按 `project.file('src/main/cpp/CMakeLists.txt').isFile()` 自动判断 native、`compileOnly` 依赖、`minifyEnabled` 双写死 false、pickFirsts，末尾 `apply from: package-plugin.gradle` 并 `registerPluginPackageTask([archiveName:"${pluginId}.zip", includeNativeLibraries:hasNative])` |
| [`../../../box-plugins/gradle/package-plugin.gradle`](../../../box-plugins/gradle/package-plugin.gradle) | `registerPluginPackageTask`：依赖 `assembleRelease`，`doLast` 里从 release APK 抽 `classes.dex`（可选 `lib/arm64-v8a/`）+ `src/main/plugin/boxplugin.json` 写成 zip（不用 `Zip` 的 `from{}`，避免配置期 APK 还没生成拿到 0 个） |

native 判定：`plugin-common.gradle` 的
`hasNative = project.file('src/main/cpp/CMakeLists.txt').isFile()`。
`kirito` / `example` 有该文件 → 编 Dobby、产物带 `.so`；`boxdebug` / `xposed` 没有 →
跳过 native，`includeNativeLibraries=false`。

### 产物：zip 不是 APK

```
cd box-plugins
./gradlew :plugin-kirito:packagePlugin
   -> box-plugins/plugin-kirito/build/outputs/plugin/kirito.zip
        ├── boxplugin.json
        ├── classes.dex
        └── lib/arm64-v8a/*.so   （仅 hasNative=true 时）
```

> 输出目录是 `build/outputs/plugin/<archiveName>`，`archiveName = "${pluginId}.zip"`。
> 一次性「构建 + 推到设备并安装」用 `box-plugins/<id>-build-install.sh`（内部就是
> `box-plugins/gradlew :plugin-<id>:packagePlugin` + `adb push .../outputs/plugin/<id>.zip /sdcard` +
> `ControlApiReceiver` 的 `install` 广播）。
> 插件清单根本不参与运行，宿主只按 `boxplugin.json` 的 `clientEntryClass` /
> `mainEntryClass` / `serviceEntryClass` 反射加载入口。

### `boxplugin.json`：六必填 + 三可选入口

来源：`box-plugins/plugin-example/src/main/plugin/boxplugin.json`；
校验在 `Bcore/box-share/src/main/java/xin/micro/blackbox/share/plugins/PluginManager.java`
的 `readDescriptor(...)`（`requireInteger/requireString` 逐个取）。

```json
{
  "apiVersion": 2,
  "id": "example",
  "name": "Example",
  "description": "...",
  "versionCode": 2,
  "dex": "classes.dex",
  "clientEntryClass": "com.example.plugin.ClientEntry",
  "mainEntryClass": "com.example.plugin.MainEntry",
  "serviceEntryClass": "com.example.plugin.ServiceEntry"
}
```

| 字段 | 类型 | 校验 / 含义 |
|---|---|---|
| `apiVersion` | int | 必须 `== PluginManager.API_VERSION`（当前 `2`） |
| `id` | String | 必须等于 zip 文件名（见三铁律 ③） |
| `name` | String | 必填，显示名 |
| `description` | String | 必填 |
| `versionCode` | int | `>= 0` |
| `dex` | String | 必须匹配 `[A-Za-z0-9_.-]+\.dex` |
| `clientEntryClass` | String? | 虚拟应用进程（`BAppClient`）入口类名 |
| `mainEntryClass` | String? | 宿主主进程（`Main`）入口类名 |
| `serviceEntryClass` | String? | 服务进程（`Server`，`:black`）入口类名 |

三个 `*EntryClass` **都可空**（插件可能只做虚拟进程里的事），但**至少一个非空**；
宿主按当前进程类型只实例化对应的那一个。字段名必须匹配全限定类名正则，宿主按字符串
反射 `loadClass`。

---

## 三铁律（硬约束）

1. **依赖只能 `compileOnly`** 引 `:Bcore:box-share` / `:Bcore:box-client` /
   `:Bcore:box-native`（[`../../../box-plugins/gradle/plugin-common.gradle`](../../../box-plugins/gradle/plugin-common.gradle)）。
   用 `implementation` 会把 `BlackBoxPlugin` / `PluginApi` 重复打包，宿主 `instanceof` 失败。
2. **不能开混淆**：公共脚本已把 debug/release 的 `minifyEnabled` 都钉死 `false`。
   宿主按 `boxplugin.json` 的 `*EntryClass` 字符串反射加载入口类，混淆后必
   `ClassNotFoundException`。
3. **`boxplugin.json` 的 `id` 必须等于 zip 文件名**：`PluginManager` 加载时校验
   `id == zip 文件名（去 .zip）`，不一致直接拒绝加载。
   `build.gradle` 顶部的 `ext.pluginId` 也必须与这两者一致。

> 附：禁用插件不是改 zip 内容，而是把 `<id>.zip` 改名成 `<id>.zip.disable`
> （`PluginManager.DISABLED_SUFFIX`，`loadPluginsFor` 只扫 `.zip`）。
>
> 附：插件持久化数据要写 `PluginApi.getPluginDataDir()`（`<virtual>/cache/plugin-data/<id>/`），
> **不要**写 `getPluginDir()` —— 后者每次插件升级都会整个删掉重建。

---

## 延伸阅读

- 插件体系与四个内置插件：[40-plugins/README.md](../40-plugins/README.md)
- 插件 ABI / 加载机制：[20-java/06-plugin-system.md](../20-java/06-plugin-system.md)
- Xposed 插件：[40-plugins/04-plugin-xposed.md](../40-plugins/04-plugin-xposed.md)
- plugin-common 构建脚本：[`../../../box-plugins/gradle/plugin-common.gradle`](../../../box-plugins/gradle/plugin-common.gradle)
- 打包脚本：[`../../../box-plugins/gradle/package-plugin.gradle`](../../../box-plugins/gradle/package-plugin.gradle)
- 宿主侧消费方：[box-share.md](./box-share.md)（插件 ABI 所在模块）、[box-client.md](./box-client.md)
- 需求与示例原文：[`../../../doc/plugin_ai.md`](../../../doc/plugin_ai.md)、[`../../../AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) §2 / §3.6 / §3.7
