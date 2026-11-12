# 06 / 插件系统（Java ABI 与加载）

> 讲 `Bcore/box-client/src/main/java/xin/micro/blackbox/client/plugins/` 下的**插件 Java ABI**：
> 四个类、硬性校验规则、目录与启用/禁用、加载流程、事件表与派发点。
> 插件只在两处出现：`:pN` 访客进程（加载 + 事件）与 `:app` 宿主主进程（管理 UI）。
>
> 行号以**当前源码**为准；知识库 `AGENTS_MEMORY.md` §3.6 里的 `:37 / :260 / :281 / :150 / :113`
> 等是旧版本行号，本文统一用当前 `PluginManager.java` 实读结果。

---

## 职责 / 定位

插件系统给「不改 BlackBox 本体、往访客进程里注入自定义逻辑」提供一条**极薄的 ABI**：
框架只负责把插件 zip 解压、用 `DexClassLoader` 加载、回调 `onLoad` 与 `onEvent`；**不提供**
任何读内存 / 下 hook 的宿主 API。插件要 hook 访客或系统，必须自己带 lsplant / Dobby
（`compileOnly` 引 `:Bcore:box-native`）。

全部 ABI 就是四个类（`box-client/.../client/plugins/`）：

| 类 | 关键符号 | 职责 |
|---|---|---|
| `BlackBoxPlugin` | `interface:5`；`boolean onLoad(File pluginDir):6`；`default void onEvent(PluginEvent, Object...):8` | 插件入口接口。`onLoad` 返回 `false` 表示放弃加载；`onEvent` 默认空实现 |
| `PluginDescriptor` | `class:3`；`final` 字段 `apiVersion / id / name / description / versionCode / dex / mainClass`（`:4-10`）+ `enabled`（`:18`） | `boxplugin.json` 解析结果；`enabled` 由**文件名**推导，不来自 json |
| `PluginEvent` | `enum:16`：`ON_CLIENT_INIT` / `ON_CLIENT_BIND_APPLICATION` / `AFTER_APPLICATION_CREATE` / `ON_PREPARE_PROXY` | 事件枚举；参数约定写在类 javadoc 里 |
| `PluginManager` | `class`（当前 562 行）；见下表 | 目录管理、同步、加载、启用/禁用、事件派发 |

---

## 关键内容

### `API_VERSION = 1` 硬校验

- `PluginManager.API_VERSION = 1`（`Bcore/box-client/src/main/java/xin/micro/blackbox/client/plugins/PluginManager.java:39`）；
  `CONFIG_FILE = "boxplugin.json"`（`:41`）。
- `readDescriptor():377` 里 `apiVersion != API_VERSION` 直接抛
  `IOException("Unsupported plugin API version: " + apiVersion)`（`:390`）。
- **api1 只有事件回调**：`BlackBoxPlugin` 仅 `onLoad` + `onEvent`，没有读内存 / 下 hook 的宿主 API。
  插件自己用 lsplant / Dobby（`compileOnly` 引 `:Bcore:box-native`），参见
  [gradle/plugin-common.gradle](../../../gradle/plugin-common.gradle) 与
  [doc/plugin_ai.md](../../../doc/plugin_ai.md)。

### 七必填字段（`readDescriptor():377`）

`boxplugin.json` 必须含以下 7 个字段，少一个或类型不对即抛 `IOException`，插件被**静默忽略**
（日志 `Ignoring invalid plugin archive <name>`，`:86`）：

| 字段 | 类型 | 校验 |
|---|---|---|
| `apiVersion` | `Integer` | `!= 1` 拒绝（`:390`） |
| `id` | `String` | 必须**等于 zip 文件名**（`:399` `expectedId.equals(id)`），且 `isValidId` |
| `name` | `String` | `requireString` |
| `description` | `String` | `requireString` |
| `versionCode` | `Integer` | `>= 0`（`:401`） |
| `dex` | `String` | 形如 `[A-Za-z0-9_.-]+\.dex`，且 zip 内存在该 entry |
| `mainClass` | `String` | 合法全限定类名；`loadClass` 后 `isAssignableFrom(BlackBoxPlugin)` |

`isValidId(String):506` = `[A-Za-z][A-Za-z0-9_.-]*`。**「id 必须等于 zip 文件名」是最常见的手工
错误**：改了 `boxplugin.json` 的 `id` 却忘了改产物名（`:399`）。

### 目录与同步（表格）

| 位置 | 路径 | 由谁产生 |
|---|---|---|
| 安装包目录 | `context.getFilesDir()/plugins/<id>.zip` | `getPluginFilesDir(Context):59`；`importPlugin():138` 写入 |
| 临时文件 | `<id>.zip.importing`（`:152`） | `importPlugin` 先写临时名、校验通过再改名（`:162-167`），避免半个 zip 被当合法插件 |
| 禁用后缀 | `<id>.zip.disable` | `setPluginEnabled():101` 改名（`DISABLED_SUFFIX=".disable":51`） |
| 运行期缓存 | `BEnvironmentX.PrivateRoot.Cache.getDir()/plugins/*.zip` | `syncInstalledPlugins(Context):185` 从 files 同步过来 |
| 解压目录 | `<cache>/<id>` | `loadPlugins(File cacheDir):231` 解压（`:250` 附近） |
| 优化输出 | `<pluginDir>/odex` | `DexClassLoader` 的 `optimizedDirectory`（`:268`） |
| native 库 | `<pluginDir>/lib/**.so` | `makePluginNativeLibrariesReadOnly()`（`:255`、`:366`） |

`syncInstalledPlugins(Context):185` 负责 **files → cache 的同步与孤儿清理**，要点：
- 只把 `.zip`（启用态）同步进 cache，**不把 `.zip.disable` 同步进去**；
- 清理循环会删掉禁用插件残留的 cache 副本与 `<cache>/<id>` 解压目录 —— 这是「禁用后重启虚拟
  应用即不生效」的实现点；
- 它由 `BlackBoxCore.doAttachBaseContext()` 的 Main 分支（`:158`）调用。

### 加载流程（`loadPlugins():231`）

```
loadPlugins(BEnvironmentX.PrivateRoot.Cache.getDir())
   （调用点 ClientMain.init():25，见 01-core-entry.md）
└─ 只扫 cache/plugins/*.zip（:234，禁用态 .zip.disable 天然不加载）
     for each archive:
       ├─ 解压到 <cache>/<id>（:250 附近）
       ├─ makePluginNativeLibrariesReadOnly(<pluginDir>/lib)        :255 / :366
       │    dex 与 lib/**.so 在加载前 chmod 成「只读」
       │    （:261 FileUtils.chmod(dexFile, MODE_IRUSR|MODE_IRGRP|MODE_IROTH)）
       ├─ optimizedDir = <pluginDir>/odex                          :268
       ├─ nativePath = <pluginDir> : <pluginDir>/lib/arm64-v8a      :270-271
       ├─ new DexClassLoader(dex, odex, nativePath,
       │        BlackBoxPlugin.class.getClassLoader())              :272
       ├─ entryClass = classLoader.loadClass(descriptor.mainClass)  :273
       ├─ if (!BlackBoxPlugin.class.isAssignableFrom(entryClass))
       │        throw IOException("Plugin entry must implement BlackBoxPlugin")  :275-276
       ├─ plugin = entryClass.getDeclaredConstructor().newInstance()
       └─ if (plugin.onLoad(pluginDir))                            :279
              LOADED_PLUGINS.add(new LoadedPlugin(id, plugin))     :280
           else
              Log.i(TAG, "Plugin declined loading: " + id)         :283  ★ 返回 false 放弃，无重试
      catch (Throwable e) → 只记日志，继续下一个插件
```

`LOADED_PLUGINS`（`:54`）是 `List<LoadedPlugin>`，**只增不减**：插件**没有 unload**，
`removePlugin` 只删磁盘文件，已加载的类留在进程里直到退出，插件静态状态要自己保证幂等。

### 启用 / 禁用 = 改文件名

- `setPluginEnabled(Context, String id, boolean enabled):101`：启用 `<id>.zip.disable → <id>.zip`，
  禁用反向改名；改完调 `syncInstalledPlugins(context)`（`:120`）。
- **没有状态文件**：启用状态一律由文件名推导（`resolveId():315` 附近 / `isEnabledArchive()`）。
- `getInstalledPlugins(Context):63` **两种后缀都扫**（`:66`），`PluginDescriptor.enabled` 由文件名决定，
  所以宿主 UI 能列出被禁用的插件；`loadPlugins():231` **只扫 `.zip`**，禁用插件天然不加载。
- 禁用前**已经在运行的进程不会卸载**（no unload），要重启虚拟应用才生效。

### 宿主 UI

`app/src/main/java/xin/micro/blackboxa/view/plugins/PluginManagerActivity.java` +
`PluginAdapter.java` + `app/src/main/res/layout/item_plugin.xml`：
`RecyclerView` + `PluginAdapter`，每行右侧 `SwitchCompat`；滑动开关调
`PluginManager.setPluginEnabled(...)`，切换失败 `refreshPlugins()` 把开关拨回真实状态。
全部文件仍在 `app/` 模块（宿主侧），不进 `box-client`。

### 事件表（`PluginEvent`，参数约定见类 javadoc）

| 事件 | `args` | 派发点 |
|---|---|---|
| `ON_CLIENT_INIT` | `[0]` `ClientConfig` | `BClient.java:176`（`BClient.initProcess` 早期） |
| `ON_CLIENT_BIND_APPLICATION` | `[0]` packageName、`[1]` processName | `BClient.java:273` |
| `AFTER_APPLICATION_CREATE` | `[0]` packageName、`[1]` processName、`[2]` guest `Application` | `BClient.java:528`（`application` 由 `:529-530` 传入） |
| `ON_PREPARE_PROXY` | `[0]` 代理 Class、`[1]` 真实 Class | `ClassInvocationStub.java:84`；binder 级 `BinderInvocationStubX.java:69` 与 `:70` **连发两次**（proxyBinder / proxyIInterface 各一次） |

`AFTER_APPLICATION_CREATE` 的第三参数（guest `Application`）是**插件能 hook 访客类的唯一钥匙**：
插件 `DexClassLoader` 的父加载器是宿主（`box-client`）的，看不到访客 APK 里的类；
要 `Class.forName("com.tencent.mobileqq.*")` 必须用 `application.getClassLoader()`。
`PluginEvent` 的 javadoc 注明该参数「尚未 onCreate 之后可能仍为 null」，插件要做空判。

### 派发语义（`dispatchEvent():292`）

- `onEvent` **不在主线程**（随 hook 点走），插件自己做线程切换；
- `dispatchEvent()` 遍历 `new ArrayList<>(LOADED_PLUGINS)` 快照，**单个插件抛异常只被 catch 记日志**，
  不影响其它插件与框架；
- 加载时机 `ClientMain.init():20` → `loadPlugins(...):25`，在 `VMCore.load():23` /
  `VMCore.native_fakeBuild():24` 之后。所以 `onLoad` 时 native 侧已可用（`VMCore` 已 load），
  但**还没到 `AFTER_APPLICATION_CREATE`**，此时拿不到 guest Application，要等事件。

---

## 硬约束 / 陷阱（速查）

- **`API_VERSION != 1` 直接拒绝**；api1 **没有**读内存 / 下 hook 的宿主 API，插件自己带 lsplant/Dobby。
- **七字段缺一或类型错就静默忽略**（日志 `Ignoring invalid plugin archive`）；`id` 必须等于
  zip 文件名，`isValidId = [A-Za-z][A-Za-z0-9_.-]*`。
- **`importPlugin` 必须先写 `.zip.importing` 再改名**，别直接写 `<id>.zip`。
- **dex 与 `lib/**.so` 加载前 chmod 只读**（Android 14+ 拒绝加载可写 dex）。
- **`onLoad` 返回 false 放弃、无重试**；插件**没有 unload**，`LOADED_PLUGINS` 只增不减。
- **启用/禁用靠改文件名**，不存状态文件；`loadPlugins` 只扫 `.zip`。
- **`onEvent` 不在主线程**，单插件异常只 catch；hook 访客类必须用
  `AFTER_APPLICATION_CREATE` 传下来的 guest `Application.getClassLoader()`。
- `ON_PREPARE_PROXY` 在 `BinderInvocationStubX` 路径下**会连发两次**，插件事件处理要幂等。
- 行号锚点：用符号名 grep（`readDescriptor`、`syncInstalledPlugins`、`loadPlugins`、
  `dispatchEvent`、`isValidId`），别依赖旧版行号。

---

## 相关文件

- 插件体系总览：[40-plugins/README.md](../40-plugins/README.md)
- 插件模块与构建：[10-modules/plugins.md](../10-modules/plugins.md)、[gradle/plugin-common.gradle](../../../gradle/plugin-common.gradle)
- 插件作者指引：[doc/plugin_ai.md](../../../doc/plugin_ai.md)
- 同目录：[01-core-entry.md](./01-core-entry.md)（`ClientMain.init()` 加载时机）、[03-hook-framework.md](./03-hook-framework.md)（`ON_PREPARE_PROXY` 派发）、[07-share-layer.md](./07-share-layer.md)（`BEnvironmentX.PrivateRoot.Cache`）
- 知识库：[AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) §3.6「插件系统」
