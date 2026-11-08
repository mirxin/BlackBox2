# 插件模块概览（Gradle 层）

> 本文件讲**插件在构建系统里是什么、怎么被打成 zip、以及三条不能破的约定**。
> 插件运行期的加载机制、ABI、事件见 [40-plugins/README.md](../40-plugins/README.md) 与
> [20-java/06-plugin-system.md](../20-java/06-plugin-system.md)。

---

## 职责 / 定位

仓库有三个内置插件，源码在 `plugins/plugin-xxx/`，但 Gradle 路径是**扁平**的（不带
`:plugins:` 前缀）：

| Gradle 路径 | 源码目录 | `ext.pluginId` | `namespace` | native | `src/main/` 文件数 |
|---|---|---|---|---|---|
| `:plugin-kirito` | `plugins/plugin-kirito/` | `kirito` | `com.kirito.plugin` | 有 `src/main/cpp/CMakeLists.txt` | 15 |
| `:plugin-boxdebug` | `plugins/plugin-boxdebug/` | `boxdebug` | `com.boxdebug` | 无（纯 Java） | 24 |
| `:plugin-example` | `plugins/plugin-example/` | `example` | `com.example.plugin` | 有（模板带 `native-lib.cpp`） | 5 |

**FLAT 路径映射**（[`../../../settings.gradle`](../../../settings.gradle):18-24）：

```groovy
include ':plugin-kirito'
include ':plugin-boxdebug'
include ':plugin-example'

project(':plugin-kirito').projectDir   = new File(settingsDir, 'plugins/plugin-kirito')
project(':plugin-boxdebug').projectDir = new File(settingsDir, 'plugins/plugin-boxdebug')
project(':plugin-example').projectDir  = new File(settingsDir, 'plugins/plugin-example')
```

> 源码物理上在 `plugins/` 下，命令行/文档里仍写 `:plugin-kirito`，不写 `:plugins:plugin-kirito`。

---

## 关键内容

### 依赖规则（三铁律之一）

每个插件的 `build.gradle` 极简（`plugins{}` + `ext.pluginId` + `namespace` + `apply from`），
公共约定全部在 [`../../../gradle/plugin-common.gradle`](../../../gradle/plugin-common.gradle)：

```groovy
dependencies {
    compileOnly project(':Bcore:box-client')
    compileOnly project(':Bcore:box-native')
}
```

> **只能 `compileOnly`**：插件 dex 在宿主的 `DexClassLoader` 里运行，运行期所需类由宿主提供。
> 若用 `implementation`，`BlackBoxPlugin` 接口 / hook 类会被再打一份进插件 dex，宿主
> `PluginManager` 的 `instanceof` 判定直接失败（两份类不同 ClassLoader）。

### 构建脚本

| 脚本 | 职责 |
|---|---|
| [`../../../gradle/plugin-common.gradle`](../../../gradle/plugin-common.gradle) | SDK/Java 版本、`arm64-v8a`、按 `project.file('src/main/cpp/CMakeLists.txt').isFile()` 自动判断 native、`compileOnly` 依赖、`minifyEnabled` 双写死 false、pickFirsts，末尾 `apply from: package-plugin.gradle` 并 `registerPluginPackageTask([archiveName:"${pluginId}.zip", includeNativeLibraries:hasNative])` |
| [`../../../gradle/package-plugin.gradle`](../../../gradle/package-plugin.gradle) | `registerPluginPackageTask`：依赖 `assembleRelease`，`doLast` 里从 release APK 抽 `classes.dex`（可选 `lib/arm64-v8a/`）+ `src/main/plugin/boxplugin.json` 写成 zip（不用 `Zip` 的 `from{}`，避免配置期 APK 还没生成拿到 0 个） |

native 判定：`plugin-common.gradle:26` 的 `hasNative = project.file('src/main/cpp/CMakeLists.txt').isFile()`。
`kirito` / `example` 有该文件 → 编 Dobby、产物带 `.so`；`boxdebug` 没有 → 跳过 native，
`includeNativeLibraries=false`。

### 产物：zip 不是 APK

```
./gradlew :plugin-kirito:packagePlugin
   -> plugins/plugin-kirito/build/outputs/plugin/kirito.zip
        ├── boxplugin.json
        ├── classes.dex
        └── lib/arm64-v8a/*.so   （仅 hasNative=true 时）
```

> `package-plugin.gradle:56` 输出到 `build/outputs/plugin/<archiveName>`，
> `archiveName = "${pluginId}.zip"`。插件清单根本不参与运行，宿主只按
> `boxplugin.json` 的 `mainClass` 反射加载。

### `boxplugin.json` 七必填字段

来源：`plugins/plugin-example/src/main/plugin/boxplugin.json`（下面 `name` / `description`
用中文示意，真实文件里是英文；七字段名与类型与真实文件一致）；
校验在 `Bcore/box-client/src/main/java/xin/micro/blackbox/client/plugins/PluginManager.java:389-410`
的 `readDescriptor()`（`requireInteger/requireString` 逐个取）。

```json
{
  "apiVersion": 1,
  "id": "example",
  "name": "示例插件",
  "description": "...",
  "versionCode": 1,
  "dex": "classes.dex",
  "mainClass": "com.example.plugin.Entry"
}
```

| 字段 | 类型 | 校验 |
|---|---|---|
| `apiVersion` | int | 必须 `== PluginManager.API_VERSION`（当前 `1`） |
| `id` | String | 必须等于 zip 文件名（见三铁律 ③） |
| `name` | String | 必填 |
| `description` | String | 必填 |
| `versionCode` | int | `>= 0` |
| `dex` | String | 必须匹配 `[A-Za-z0-9_.-]+\.dex` |
| `mainClass` | String | 必须匹配全限定类名正则，宿主按字符串反射 `loadClass` |

---

## 三铁律（硬约束）

1. **依赖只能 `compileOnly`** 引 `:Bcore:box-client` / `:Bcore:box-native`
   （[`../../../gradle/plugin-common.gradle`](../../../gradle/plugin-common.gradle):105-109）。
   用 `implementation` 会把 `BlackBoxPlugin` 接口重复打包，宿主 `instanceof` 失败。
2. **不能开混淆**：公共脚本已把 debug/release 的 `minifyEnabled` 都钉死 `false`
   （`plugin-common.gradle:71-80`）。宿主按 `mainClass` 字符串反射加载入口类，混淆后必
   `ClassNotFoundException`。
3. **`boxplugin.json` 的 `id` 必须等于 zip 文件名**：`PluginManager` 加载时校验
   `id == zip 文件名（去 .zip）`，不一致直接拒绝加载（见
   [`../../../AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) §3.6 / §2）。
   `build.gradle` 顶部的 `ext.pluginId` 也必须与这两者一致。

> 附：禁用插件不是改 zip 内容，而是把 `<id>.zip` 改名成 `<id>.zip.disable`
> （`PluginManager.DISABLED_SUFFIX`，`loadPlugins` 只扫 `.zip`）。

---

## 延伸阅读

- 插件体系与三个内置插件：[40-plugins/README.md](../40-plugins/README.md)
- 插件 ABI / 加载机制：[20-java/06-plugin-system.md](../20-java/06-plugin-system.md)
- plugin-common 构建脚本：[`../../../gradle/plugin-common.gradle`](../../../gradle/plugin-common.gradle)
- 打包脚本：[`../../../gradle/package-plugin.gradle`](../../../gradle/package-plugin.gradle)
- 宿主侧消费方：[box-client.md](./box-client.md)、[lib-lsplant.md](./lib-lsplant.md)
- 需求与示例原文：[`../../../doc/plugin_ai.md`](../../../doc/plugin_ai.md)、[`../../../AGENTS_MEMORY.md`](../../../AGENTS_MEMORY.md) §2 / §3.6 / §8
