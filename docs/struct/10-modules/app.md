# :app — 宿主 App 模块

> BlackBox 唯一的 `com.android.application` 模块（插件不算独立安装 APK），负责宿主 UI、
> `Application` 入口与最终打包。它自身几乎不含框架逻辑，框架由 `:Bcore` 及其依赖链提供。

---

## 职责 / 定位

- 提供用户可见的宿主界面：欢迎页、应用列表、设置、插件管理、已注册进程查看。
- 在 `App.onCreate()` 里调用 `BlackBoxCore.get().doCreate()` 启动整个虚拟化框架。
- 通过 `android:name=".App"` 挂上自定义 `Application`，在 `attachBaseContext` 里注册
  `BlackBoxLoadCallback` 生命周期回调与性能监测。
- 是**唯一**开启 R8 / 混淆的模块，也是唯一指定 `applicationId` 与 `abiFilters` 的宿主包。

配置来源：[`../../../app/build.gradle`](../../../app/build.gradle)。

| 配置项 | 值 | 说明 |
|---|---|---|
| `namespace` | `xin.micro.blackboxa` | 代码/R 类包名 |
| `applicationId` | `xin.micro.blackboxa64` | 安装到系统的包名，与 namespace 不同 |
| `ndk.abiFilters` | `["arm64-v8a"]` | 仅 64 位，仓库不支持 32 位 |
| `viewBinding` | `true` | UI 使用 ViewBinding |
| `buildConfig` | `false` | 全仓无 `BuildConfig` 引用，关掉省 task |
| `debug.minifyEnabled` | `false` | debug 不混淆、不裁剪，方便插件对着 debug 包调试 |
| `release.minifyEnabled` | `true` | **全项目唯一**开启 R8 的地方；规则来自 `gradle/consumer-rules.pro` + `app/proguard-rules.pro` |

依赖（`app/build.gradle:79-91`）：`androidx.appcompat` / `constraintlayout` / `recyclerview` /
`viewpager2` / `activity` / `fragment` / `preference`，以及 `project(':Bcore')`、
`project(':Bcore:box-share')`、`project(':Bcore:box-client')`。

---

## 关键内容

### AndroidManifest（[`../../../app/src/main/AndroidManifest.xml`](../../../app/src/main/AndroidManifest.xml)）

- `<application android:name=".App" ...>`：`App.java` 作为全局入口。
- 权限：
  - `WRITE_EXTERNAL_STORAGE` / `READ_EXTERNAL_STORAGE`（外部存储读写），
  - `QUERY_ALL_PACKAGES`（Android 11+ 包可见性，扫描已安装应用），
  - `SYSTEM_ALERT_WINDOW`（性能监测悬浮窗）。
- Activity 清单（均在 `.view.*` 包下）：

| Activity | 声明 | 角色 |
|---|---|---|
| `WelcomeActivity` | `MAIN` + `LAUNCHER`、`singleTop`、`exported=true`、`@style/WelcomeTheme` | 启动页 / Launcher 入口 |
| `MainActivity` | `exported=true`、带 `MAIN` action | 主界面（ViewPager 容器） |
| `ListActivity` | — | 列表页 |
| `SettingActivity` | — | 设置页 |
| `PluginManagerActivity` | — | 插件管理 UI |
| `LinkProcessActivity` | — | 「已注册进程」查看 / 远程自杀入口 |

### Java 包职责表（根目录 `app/src/main/java/xin/micro/blackboxa/`）

| 子包 / 文件 | 职责 |
|---|---|
| `App.java` | 自定义 `Application`：`attachBaseContext` 注册 `BlackBoxLoadCallback`，`onCreate` 调 `BlackBoxCore.get().doCreate()` 并恢复 `PerfMonitor` |
| `bean/AppInfo.java` | 宿主 UI 用的「应用信息」数据模型 |
| `data/AppsRepository.java` | 已安装/虚拟应用列表的数据仓库（供 `Apps*`/`List*` ViewModel 取数） |
| `data/LinkProcess.java` | 「已注册进程」条目数据模型（native link 注册表的 UI 投影） |
| `data/LinkRepository.java` | 通过 `ProviderCall` 跨进程读取 `:black` 里的 native link 注册表，并提供远程自杀调用 |
| `util/InjectionUtil.java`、`LoadingUtil.java`、`LogFileHelper.java`、`PerfMonitor.java`、`RequestPermissions.java`、`ToastEx.java`、`ViewBindingEx.java` | 注入/加载/日志/性能悬浮窗/权限请求/Toast/ViewBinding 等 UI 工具 |
| `view/apps/`（`AppsAdapter` / `AppsFactory` / `AppsFragment` / `AppsViewModel`） | 「应用」页：列表、适配器、Fragment、ViewModel |
| `view/base/`（`BaseActivity` / `BaseAdapter` / `BaseViewModel`） | UI 基类 |
| `view/link/`（`LinkProcessActivity` / `LinkProcessAdapter`） | 已注册进程页与适配器 |
| `view/list/`（`ListActivity` / `ListAdapter` / `ListFactory` / `ListViewModel`） | 列表页 MVC/MVVM 四件套 |
| `view/main/`（`WelcomeActivity` / `MainActivity` / `MainViewModel` / `ViewPagerAdapter` / `BlackBoxLoadCallback`） | 欢迎页、主容器页、启动加载回调 |
| `view/plugins/`（`PluginManagerActivity` / `PluginAdapter`） | 插件管理界面与列表适配器 |
| `view/setting/`（`SettingActivity` / `SettingFragment`） | 设置页 |
| `widget/`（`DotsIndicator` / `SearchView` / `StateView`） | 自定义控件 |

### 两个特别 Activity

- **`PluginManagerActivity`**（`app/src/main/java/xin/micro/blackboxa/view/plugins/PluginManagerActivity.java`）：
  插件管理 UI，列出/启用/禁用插件归档（`*.zip` / `*.zip.disable`），底层走
  `PluginManager.getInstalledPlugins()` / `setEnabled()`。详见
  [20-java/06-plugin-system.md](../20-java/06-plugin-system.md)。
- **`LinkProcessActivity`**（`app/src/main/java/xin/micro/blackboxa/view/link/LinkProcessActivity.java:29` 起类 Javadoc，类声明 `:41`）：
  主菜单「已注册进程」页。数据来自宿主 `:black` 进程里 native link 注册表
  （`Bcore/src/main/jni/link/link_service.cpp`），经 `LinkRepository` 的跨进程调用拿到，
  可对单个/全部进程发**远程自杀**请求。注册走 native socket 通道，因此有 ART 的访客进程、
  `exec` 出来的 `sh` / `logcat`、fork 的子进程都会出现在这里。所有跨进程调用在后台线程执行
  （`ProviderCall` 最坏重试 5 次，放主线程会 ANR）。详见
  [30-native/07-link-channel.md](../30-native/07-link-channel.md)。

---

## 硬约束 / 陷阱

- `applicationId` 是 `xin.micro.blackboxa64`，而代码 `namespace` / R 类 / `android:name=".App"`
  用的是 `xin.micro.blackboxa`——写路径反射、`BuildConfig`、content authorities 时要分清。
- 只有 `:app:release` 跑 R8；库模块的 keep 规则通过 `consumerProguardFiles` 合并进来
  （统一维护在 `gradle/consumer-rules.pro`）。改混淆规则不要在各库模块各写一份。
- 插件按 `boxplugin.json` 的 `*EntryClass` 字符串反射加载（入口类在插件 dex 里，插件自身不混淆），
  但插件用到的宿主类若被 R8 改名，插件侧的反射 / 符号引用会失效，调试插件相关功能请用 `:app:debug`。
- Xposed 管理界面不在 `app` 里：它是 `:plugin-xposed` 插件用 `PluginApi.registerUi(...)` 注册的
  `PluginUiPage`，由 `app/.../view/plugins/PluginUiActivity` 承载。

---

## 延伸阅读

- 插件系统：[20-java/06-plugin-system.md](../20-java/06-plugin-system.md)、[40-plugins/README.md](../40-plugins/README.md)
- Native link 通道：[30-native/07-link-channel.md](../30-native/07-link-channel.md)（完整版 [`../../link.md`](../../link.md)）
- 框架入口：[20-java/01-core-entry.md](../20-java/01-core-entry.md)
- 全局硬规则：[50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md)
