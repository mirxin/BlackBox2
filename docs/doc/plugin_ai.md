完成一个插件系统（**apiVersion = 2**）

1. 插件格式 zip，包含 `boxplugin.json`：
   - `apiVersion`：插件 API 版本，**必须等于 2**（`PluginManager.API_VERSION`），否则直接拒绝加载；
   - `id`：插件 ID，必须与 zip 文件名一致（去掉 `.zip`），且匹配 `[A-Za-z][A-Za-z0-9_.-]*`；
   - `name` / `description` / `versionCode`：展示用的名字、描述、版本号（非负整数）；
   - `dex`：需要加载的 dex 文件名（如 `classes.dex`）；
   - 三个**入口类**（全限定类名，**都可空，但至少一个非空**）：
     - `clientEntryClass`：虚拟应用进程（`ProcessType.BAppClient`，`:pN`）入口；
     - `mainEntryClass`：宿主主进程（`ProcessType.Main`）入口；
     - `serviceEntryClass`：服务进程（`ProcessType.Server`，`:black`）入口。

2. 插件加载点收敛到 `ProcessCore.init(Context)`：它是主进程 / 服务进程 / 虚拟应用进程唯一的
   共同点，按当前 `ProcessType` 只实例化**对应的那一个**入口类，其余入口在本进程里根本不会被
   解析。因此同一个插件在不同进程里是不同对象，静态状态不共享，跨进程共享只能落盘。
   - `Main`：先 `syncInstalledPlugins(context)` 把 `files/plugins/*.zip` 同步到 `cache/plugins/`，
     再加载；
   - `Server`：直接加载；
   - `BAppClient`：只记下 `Context`，等第一次 `dispatchEvent` 时才加载
     （`ProcessCore.init` 早于 `ClientMain.init` 的 `VMCore.load()`）。

3. 管理界面在 `app`：`app/.../view/plugins/PluginManagerActivity` 增加 / 删除 / 启停插件
   （文件存在内部 `files/plugins/` 下），应用启动时由 `syncInstalledPlugins` 推送到
   `<virtual>/cache/plugins/`，解压到 `<virtual>/cache/<id>/` 后加载 `dex` 里声明的入口类。
   插件界面本身也由插件注册：主进程入口调 `PluginApi.registerUi(PluginUiPage)`，宿主用
   `app/.../view/plugins/PluginUiActivity`（`implements PluginHost`）承载，插件只提供纯代码 View。

4. 插件入口实现 `xin.micro.blackbox.share.plugins.BlackBoxPlugin`：

   ```java
   boolean onLoad(PluginApi api);                       // 一次性初始化；返回 false = 本进程不要我
   default void onEvent(PluginEvent event, Object... args);
   ```

   不提供 unload。`PluginApi` 是插件与宿主打交道的唯一门面，提供：插件 id、`getPluginDir()`
   （解压目录，含 `classes.dex` 与 `lib/arm64-v8a/`，每次升级都会重建，**不要往这里写配置**）、
   `getPluginDataDir()`（持久化目录，升级不清空）、`getVirtualRoot()`、`getHostContext()`、
   `getProcessType()`、`isMainProcess()` / `isClientProcess()` / `isServerProcess()`、
   `getHostPackageName()`、`getDescriptor()`、`registerUi(...)`。

5. `apiVersion` 严格等于 `2` 才加载；**api1 的老插件（`mainClass` + `onLoad(File)`）不再兼容**，
   必须按新字段重新打包。

6. api2 只提供「加载 + 事件回调 + 界面注册」，没有任何「读内存 / 下 hook」的宿主 API，
   其余全交给插件自己：hook 用 `LSPlantHook`（`xin.micro.blackbox.lsplant`）或 Dobby，
   扫 dex 用 DexKit。插件对 `:Bcore:box-share` / `:Bcore:box-client` / `:Bcore:box-native`
   的依赖**必须**是 `compileOnly`（`gradle/plugin-common.gradle` 已固定），且**不能开混淆**。

7. 示例：删除 `xxx` 插件时，删除内部 `files/plugins/xxx.zip`，并清理每个虚拟应用
   `<virtual>/cache/plugins/xxx.zip` 与 `<virtual>/cache/xxx/`。

完成一个插件模板

实现在 `:plugin-example`（源码在 `plugins/plugin-example/`）：
包含一个打印 Hello World 的 log、一个 native 模块（编译成 so 作为资源放进 zip、在 `onLoad` 时
`System.load`）、三个入口各一份最小实现，以及一块用 `registerUi` 注册的示例界面（`DemoUiPage`）。

`boxplugin.json` 示例

```json
{
  "apiVersion": 2,
  "id": "example",
  "name": "示例插件",
  "description": "打印 Hello World、加载 so、注册一块示例界面",
  "versionCode": 2,
  "dex": "classes.dex",
  "clientEntryClass": "com.example.plugin.ClientEntry",
  "mainEntryClass": "com.example.plugin.MainEntry",
  "serviceEntryClass": "com.example.plugin.ServiceEntry"
}
```

EVENT 包含

| 事件 | 派发点 | args |
|---|---|---|
| `ON_MAIN_PROCESS_INIT` | `ProcessCore.init`（Main） | `Context` |
| `ON_SERVICE_INIT` | `ProcessCore.init`（Server） | `Context` |
| `ON_CLIENT_INIT` | `BClient.initProcess(ClientConfig)` | `ClientConfig` |
| `ON_CLIENT_BIND_APPLICATION` | `BClient.bindApplication(packageName, processName)` 第一行 | `packageName` / `processName` |
| `BEFORE_APPLICATION_CREATE` | `BClient.handleBindApplication`，在 `LoadedApk.makeApplication` **之前** | `packageName` / `processName` / 访客 `ClassLoader` / 访客 `ApplicationInfo` |
| `AFTER_APPLICATION_CREATE` | 访客 `Application` 创建之后 | `packageName` / `processName` / 访客 `Application` |

> 早期版本的 `ON_PREPARE_PROXY`（代理 `Class` / 真实 `Class`）**已删除**：它的派发点
> `ClassInvocationStub` / `BinderInvocationStubX` 随全量 native binder 迁移一起删掉了，
> 现在事件只有上面六个。

> `BEFORE_APPLICATION_CREATE` 是插件装 Xposed 类框架的**唯一正确时机**：晚于
> `makeApplication` 就会错过访客 `Application` 的 `attachBaseContext`。
> `onEvent` **不在主线程**（随 hook 点走），要做 UI 自己切线程。

参考实现：`plugins/plugin-xposed`（`clientEntryClass` 装模块 + `mainEntryClass` 注册管理界面）、
`plugins/plugin-kirito`（只声 `clientEntryClass` + 自带 native）、`plugins/plugin-boxdebug`
（纯 Java 只声 `clientEntryClass`）。文档见
[docs/struct/40-plugins/](../struct/40-plugins/README.md)。
