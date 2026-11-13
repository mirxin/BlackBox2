# 01 启动链路（跨层端到端）

本文把一次 `BlackBoxCore.launchApk` 从宿主 Main 进程、`:black` 服务进程到 `:pN` 访客进程的完整调用链串起来，是理解「免安装启动一个 APK」最核心的一条端到端链路。它是跨层专题：跨 Java 框架层（framework proxy / 服务）、Stub 组件层、Binder、以及 Native preload 初始化，单看某一层的模块文档拼不出全貌。事实来源为 `doc/AboutLaunchApk2.md`（该文档目标就是回答「`BClient.initProcess(ClientConfig)` 是怎么被调用的」）与 `AGENTS_MEMORY.md`，行号均配符号名（行号会漂移，按符号 grep 才是可靠锚点）。

## 职责 / 定位

- 三进程模型：`Main`（宿主 UI 进程，包名 `xin.micro.blackboxa64`）、`:black`（`@string/black_box_service_name`，承载 BlackBox 全部 Binder 服务）、`:pN`（虚拟进程，Manifest 预注册 `:p0`..`:p99` 的 Stub 占位组件）。
- 起点 `Main` 发起 `launchApk`，控制流经 Binder 进入 `:black` 的虚拟 ActivityManager，由 `BProcessManager` 确保目标 `:pN` 存在，再借 `StubContentProvider.call("_VM_|_init_process_")` **反向**把 `ClientConfig` 注入 `:pN` 并完成 `BClient` 初始化，最后才拼影子 Intent 交给真正安装的 Stub Activity。
- 一句话：**进程被创建 ≠ `BClient.initProcess` 被调用**；`:pN` 里的 `BClient.clientConfig` 必须由 `:black` 通过 `_VM_|_init_process_` 交互填好，否则后续 `HCallbackStub` 的判空守卫会触发 `restartProcess`。

## 关键内容

### 0. 关键约定

| 记号 | 含义 |
|---|---|
| `Host` | 宿主包名 `xin.micro.blackboxa64` |
| `:black` | 服务进程，承载 `BActivityManagerService`、`BPackageManagerService`、`BProcessManager` 等全部 BB Binder 服务 |
| `:pN` | 虚拟进程 stub（`N` 为 `vpid`），`Bcore/src/main/AndroidManifest.xml` 从 `:418` 起声明 `android:process=":p0"..:p99` |
| `_VM_\|_init_process_` | `ContentProvider.call` 的 method 名，:black → :pN 的「初始化进程」契约 |
| `_VM_\|_client_config_` | 下行 Bundle key（`ClientConfig`） |
| `_VM_\|_client_` | 上行 Bundle key（`IBClient` binder） |

### 1. 完整调用链（Main → :black → :pN）

```
[ Main 宿主进程 ]
BlackBoxCore.launchApk(pkg, userId)                              BlackBoxCore.java:213 -> launchApk(String,int)
 └─ getBActivityManager().startActivity(launchIntent, userId)     BlackBoxCore.java:218 / startActivity(Intent,int)
     └─ BActivityManager.startActivity(intent, userId)            box-client/.../client/managers/BActivityManager.java:54
        （binder 跨进程到 :black）
[ :black 服务进程 ]
IBActivityManagerService.startActivity(intent, userId)           BActivityManagerService.java:419
 └─ runWithStackLocked(...)                                       BActivityManagerService.java:420
     └─ ActivityStack.startActivityLocked(userId, intent, ...)     ActivityStack.java:180
         └─ BPackageManagerService 解析 ActivityInfo               ActivityStack.java:184
         └─ 复用/新建 task(launchMode)                             ActivityStack.java:213
         └─ startActivityInNewTaskLocked(...)                     ActivityStack.java:249 / :410
             └─ startActivityProcess(userId,intent,info,record,callingUid)  ActivityStack.java:413 -> :401
                 └─ BProcessManager.startProcessIfNeedLocked(pkg, proc, userId, -1, callingUid, callingPid)
                                                                   ActivityStack.java:403 -> BProcessManager.java:65
                     ├─ 复用 ProcessRecord：initLock.block() 等待并发     BProcessManager.java:79-88
                     ├─ 分配 vpid = getUsingVpidL()                       BProcessManager.java:89
                     ├─ 登记 processMap / pidsSelfLocked                BProcessManager.java:102-103
                     └─ if (!initProcessL(app)) 回滚                      BProcessManager.java:105
                         └─ BProcessManager.initProcessL(record)          BProcessManager.java:165
                             └─ ProviderCall.callSafely(record.getProviderAuthority(),
                                    "_VM_|_init_process_", null, bundle)  BProcessManager.java:170
                                 → ContentProviderCompat.call(...)        ProviderCall.java:31
                                 → client.call(method, arg, extras)       ContentProviderCompat.java:44
                                 → 系统此时 fork :pN 并 attach content://<Host>.stub_content_provider_N
[ :pN 访客进程 ]
                                     StubContentProvider$StubContentProviderP{N}
                                       .call("_VM_|_init_process_", arg, extras)  StubContentProvider.java:32
                                       └─ extras.setClassLoader(ClientConfig.class.getClassLoader())  :35
                                       └─ extras.getParcelable("_VM_|_client_config_")              :36
                                       └─ ★ BClient.getClient().initProcess(clientConfig)           :37（全局唯一调用点）
                                       └─ BundleCompat.putBinder(bundle,"_VM_|_client_",
                                              BClient.getClient())                                    :40
[ 回到 :black initProcessL ]
                             └─ BundleCompat.getBinder(init,"_VM_|_client_")      BProcessManager.java:383
                             └─ client==null || !client.isBinderAlive() → false  :384
                             └─ attachClientL(record, client)                    :394 -> :401
                                 └─ IBClient.Stub.asInterface(client)            :402
                                 └─ client.linkToDeath(...)                      :407（binderDied → onProcessDie）
                                 └─ app.client = ivClient / app.appThread = ...  :419-424
                                 └─ app.initLock.open()                          :429（唤醒 initLock.block() 的等待者）
initProcessL 返回后，startActivityProcess 才用 targetApp.vpid 拼 stub Intent
```

> 行号说明：上面 `:213`/`:218` 等沿用 `doc/AboutLaunchApk2.md` 的记录。当前源码里 `BlackBoxCore.java` 的 `launchApk(String,int)` 在 `:220`、`startActivity(Intent,int)` 在 `:216`、其内部 `getBActivityManager().startActivity(...)` 在 `:217`、`launchApk` 调 `startActivity(launchIntentForPackage, userId)` 在 `:225`；`BActivityManagerService.startActivity` `:419`、`BProcessManager.startProcessIfNeedLocked` `:65`、`initProcessL` `:165`、`ActivityStack.startActivityLocked` `:180` 与文档一致。**符号名才是稳定锚点**。

### 2. ASCII 时序图（Main / :black / :pN）

```
  Main 进程                  :black 服务进程                 :pN 访客进程（系统 fork）
     |                              |                                  |
     | launchApk(pkg,userId)        |                                  |
     | startActivity(intent,uid) --->| IBActivityManagerService         |
     |                              |   .startActivity()               |
     |                              | ActivityStack                    |
     |                              |   .startActivityLocked()         |
     |                              |   .startActivityProcess()        |
     |                              | BProcessManager                  |
     |                              |   .startProcessIfNeedLocked()    |
     |                              |   .initProcessL()                |
     |                              | ProviderCall.callSafely(          |
     |                              |   "_VM_|_init_process_",bundle)  |
     |                              | --------- ContentProvider.call ->| 系统 fork/复用 :pN
     |                              |                                  | StubContentProviderP{N}
     |                              |                                  |   .call()
     |                              |                                  | BClient.getClient()
     |                              |                                  |   .initProcess(clientConfig)
     |                              |                                  | 安装 Hook / 配置 IO 重定向
     |                              |                                  | 派发 ON_CLIENT_INIT
     |                              | <--- Bundle{_VM_|_client_} ------| putBinder(IBClient)
     |                              | attachClientL(record, client)    |
     |                              | IBClient.Stub.asInterface()      |
     |                              | client.linkToDeath()             |
     |                              | app.initLock.open()              |
     |                              | 拼 stub Intent(StubActivity$P<vpid>)
     |                              | --- context.startActivity(shadow)>| 系统投递 LAUNCH_ACTIVITY
     |                              |                                  | StubActivity$P<N>.onCreate()
     |                              |                                  |   finish() + checkEnv()
     |                              |                                  |   startActivity(target)
     |                              |                                  | HCallbackStub.handleLaunchActivity
     |                              |                                  |   if (getClientConfig()==null)
     |                              | <-------- restartProcess(binder) -|     → 回 :black 重走 initProcessL
     |                              |                                  |   if (!isInit()) bindApplication()
     |                              |                                  | BClient.handleBindApplication()
     |                              |                                  |   load guest APK / ClassLoader
     |                              |                                  |   new Application + onCreate
     |                              |                                  |   派发 AFTER_APPLICATION_CREATE
```

### 3. :black 侧：进程创建与 initProcessL 细节

- `startProcessIfNeedLocked`（`BProcessManager.java:65`，签名 `public ProcessRecord startProcessIfNeedLocked(String packageName, String processName, int userId, int vpid, int callingUid, int callingPid)`）是**唯一的进程创建闸门**，6 个入口栈顶不同、往下完全一致：
  1. `ActivityStack.startActivityProcess`（`ActivityStack.java:403`）
  2. `ActiveServices.startProcessIfNeed`（`ActiveServices.java:216`）
  3. `BJobManagerService.ensureProcessRecord`（`BJobManagerService.java:104`）
  4. `BActivityManagerService.acquireContentProviderClient`（`BActivityManagerService.java:123`）
  5. `BActivityManagerService.initProcess(AIDL)`（`BActivityManagerService.java:405`）—— 客户端链为 `ActivityManagerStub$GetContentProvider.hook`（`ActivityManagerStub.java:218`）→ `BActivityManager.initProcess`（`BActivityManager.java:37`）→ binder
  6. `BProcessManager.restartProcess`（`BProcessManager.java:136`）
- 并发闸门：复用 `ProcessRecord` 时 `initLock.block()`（`:83`），新记录由 `initProcessL` 成功后 `app.initLock.open()`（`:206`）唤醒。
- `initProcessL`（`BProcessManager.java:377`，签名 `private boolean initProcessL(ProcessRecord record)`）核心是 `ProviderCall.callSafely(record.getProviderAuthority(), "_VM_|_init_process_", null, bundle)`（`:382`，注释「//这个代码会直接触发vapp的attach」）。
- `ProviderCall.callSafely`（`Bcore/box-share/src/main/java/xin/micro/blackbox/utils/provider/ProviderCall.java:22`）默认 **5 次重试**（`:24` → `call(...,5)`），每次重新 acquire provider client → 重过 `system_server` 的 `getContentProvider` 重算 `oom_adj` → 解冻 Android 11+ Cached Apps Freezer。
- `record.getProviderAuthority()`（`ProcessRecord.java:96`）→ `StubManifest.getStubAuthorities(vpid)`（`StubManifest.java:31`）→ `"<Host>.stub_content_provider_<vpid>"`。
- 回包处理：`BundleCompat.getBinder(init, "_VM_|_client_")`（`:383`）→ `attachClientL`（`:401`：`private boolean attachClientL(final ProcessRecord app, final IBinder client)`）→ `IBClient.Stub.asInterface(client)`（`:402`）→ `linkToDeath`（`:407`，`binderDied` 里直接 `onProcessDie(app)`；死因由 AMS 的 `ApplicationExitInfo` 异步补）→ `app.client=ivClient` / `app.appThread=ApplicationThreadCompat.asInterface(ivClient.getActivityThread())`（`:419-424`）。
- 失败回滚：`initProcessL` 返回 false → 撤销 `processMap`/`pidsSelfLocked`（`:106-110`）→ `ActivityStack` 抛 `"Unable to create process"`（`:405`）。

### 4. :pN 侧：BClient 初始化（initProcess 唯一调用点）

- **`StubContentProvider.call("_VM_|_init_process_")` 是 `BClient.initProcess(ClientConfig)` 全局唯一调用点**：`Bcore/box-client/src/main/java/xin/micro/blackbox/client/stub/StubContentProvider.java:32`（`public Bundle call(...)`）在 `:33` 判 `method.equals("_VM_|_init_process_")`，`:37` 调 `BClient.getClient().initProcess(clientConfig)`，`:40` 用 `BundleCompat.putBinder(bundle,"_VM_|_client_",BClient.getClient())` 把 `IBClient` 回传 :black。子类 `StubContentProviderP0..P99`（`:74-472`）分别绑定不同的 `:pN`。
- `BClient`（`Bcore/box-client/src/main/java/xin/micro/blackbox/client/BClient.java:102`，`public class BClient extends IBClient.Stub`）初始化顺序（`initProcess(ClientConfig)` `:145`）：
  1. `:146-150` 若 `clientConfig != null` 抛 `RuntimeException("reject init process: ...")`（一个进程只 attach 一次）；
  2. `:151` 保存 `ClientConfig`；
  3. `:155` `VMCore.load()`（注释 `// wtf??? 这个应该不被加载的`，与 `ClientMain.init()` 重复，属历史遗留）；随后 `VMCore.setUserId` / `setInternalDirectoryPrefix` / `setExternalDirectoryPrefix` / `setHostPackageName` / `native_initIoRedirect`；
  4. `:165` `PathRedirect.configure(...)`；
  5. `:174-175` `BEnvironmentX.createSystemDirs`；
  6. `:176` `PluginManager.dispatchEvent(PluginEvent.ON_CLIENT_INIT, clientConfig)`。
- `ClientConfig` 字段（`ProcessRecord.getClientConfig()`，`ProcessRecord.java:100`）：`packageName` / `processName` / `vpid` / `vuid` / `userId` / `parentVpid`。没有 `uid`（与 `vuid` 恒等）、没有 `baseVUid`（客户端能自算）、没有 `token`（死字段）。
- **两次初始化要分清**：
  - 进程 AttachBaseContext 阶段：`BlackBoxCore.doAttachBaseContext(Context)`（`BlackBoxCore.java:146`）→ `ProcessCore.instance.init(context)` —— **插件加载点就在这里**（`ProcessCore.init` 判定 `ProcessType` 后调 `PluginManager.loadPlugins(context)`；`BAppClient` 只记下 context，延迟到第一次 `dispatchEvent` 才真正加载，以免早于 `VMCore.load()`）→ 判 `ProcessType.BAppClient` 时再 `ClientMain.getInstance().init()`（`BlackBoxCore.java:193`）与 `HookManager.get().init()`（`:194`）。`ClientMain.init()`（`ClientMain.java:20`）现在只做 `Log.i`、`VMCore.load()`、`VMCore.native_fakeBuild()`，**不再加载插件**（加载点已下移到 `ProcessCore.init()`）；`HookManager.init()` 安装 `ActivityManagerStub` 等 framework Hook。
  - 进程初始化阶段：上面 `:black` 的 `_VM_|_init_process_` 才真正填 `BClient.clientConfig` 并派发 `ON_CLIENT_INIT`。
  - 因此**「进程被创建」≠「BClient.initProcess 被调用」**：`:pN` 可能只是系统为满足 `content://…stub_content_provider_N` 的 `call()` 而 fork，此时 `BClient.clientConfig` 仍为 null。
- `getClientConfig()`（`BClient.java:1033`，`public static synchronized ClientConfig getClientConfig()`）是后续所有判空守卫的取值口。

### 5. Stub 组件为什么存在

- 访客 APK **未安装**：系统 `PackageManagerService` 不认识它的四大组件，无法直接 `startActivity`。宿主在 `Bcore/src/main/AndroidManifest.xml` 预注册 `:p0..:p99` 的占位组件（`StubActivity$P<N>`、`StubContentProviderP<N>` 等，`android:process=":pN"`，`:422` 起；provider 的 `android:authorities="${applicationId}.stub_content_provider_0"` 在 `:1528`、对应 `:p0` 在 `:1530`）。
- 框架用这些「宿主已安装」的 Stub 代理访客真实组件：`ActivityStack.startActivityProcess`（`ActivityStack.java:401`）在 `startProcessIfNeedLocked` 拿到 `targetApp.vpid` 后，`getStartStubActivityIntentInner(...)`（`:533`）用 `ComponentName(Host, StubManifest.getStubActivity(vpid))`（`:554-558`，即 `"xin.micro.blackbox.client.stub.StubActivity$P<vpid>"`，`StubManifest.java:35`）拼影子 Intent，再 `StubActivityRecord.saveStub(...)`（`:559`）把访客真实 Intent 存进 record。
- 关键保证：**`initProcessL` 返回后 `startActivityProcess` 才拼 stub Intent**，所以 `StubActivity` 执行时 `ClientConfig` 一定就绪。
- 两条发起分支：`startActivityInNewTaskLocked → ProcessCore.getContext().startActivity(shadow)`（`ActivityStack.java:420`，跨进程交给系统）与 `startActivityInSourceTask → realStartActivityLocked(appThread, ...)`（`ActivityStack.java:435`→`:457`，投递到已有进程的 appThread）。

### 6. 回到 Activity：StubActivity → HCallbackStub → bindApplication

- `StubActivity.onCreate`（`Bcore/box-client/src/main/java/xin/micro/blackbox/client/stub/StubActivity.java:26`）→ `finish()`（`:29`）→ `HookManager.get().checkEnv(HCallbackStub.class)`（`:31`）→ `StubActivityRecord.create(getIntent()).target` 并 `startActivity(target)`（`:34-38`）。
- `HCallbackStub.handleMessage`（`Bcore/box-client/src/main/java/xin/micro/blackbox/client/hook/proxies/app/HCallbackStub.java:66`）在 `EXECUTE_TRANSACTION`（`:79`）/ `LAUNCH_ACTIVITY`（`:91`）→ `handleLaunchActivity(clientTransaction)`（`:184`）：
  - `:212` `if (BClient.getClientConfig() == null)` → `BActivityManager.get().restartProcess(pkg, proc, userId)`（`:213`）→ binder 到 `IBActivityManagerService.restartProcess`（`BActivityManagerService.java:414`）→ `BProcessManager.restartProcess`（`:136`）→ 回 `startProcessIfNeedLocked`（回到 §1 链）；
  - `:217` `if (!BClient.getClient().isInit())` → `BClient.getClient().bindApplication(pkg, proc)`（`:218`）。
- `BClient.bindApplication()`（`:266`）→ `bindApplication(getVPackageName(), getVProcessName())`（`:268`）→ 重载 `bindApplication(final String packageName, final String processName)`（`:272`）：`:273` 派发 `PluginEvent.ON_CLIENT_BIND_APPLICATION`，若不在主线程则 `post` 主 Looper + `ConditionVariable.block()` 等完成（`:279/:285`），随后 `handleBindApplication` 才真正加载访客 APK / 实例化 Application。
- `handleBindApplication(String packageName, String processName)`（`:311`，`public synchronized void ...`）：`:318` `getPackageInfo(GET_PROVIDERS)` → `:334` `createPackageContext` → `:338` `LoadedApk.mApplicationInfo.set` → `:339-342` `applyGuestSplitApks` / `installGuestResources` / `sanitizeNetworkSecurityConfigResource` / `logGuestApkState` → `:349` `LoadedApk.getClassLoader.call(loadedApk)`（ClassLoader / Instrumentation 替换发生在这里）→ `:505` `AppInstrumentation.get().callApplicationOnCreate(application)` 创建访客 Application → `:528` 派发 `AFTER_APPLICATION_CREATE`。
- 插件事件派发点（按符号名 grep，行号会漂）：`ON_CLIENT_INIT` 在 `BClient.initProcess` 尾部；`ON_CLIENT_BIND_APPLICATION` 在 `bindApplication(pkg, proc)` 第一行；`BEFORE_APPLICATION_CREATE` 在 `handleBindApplication` 里 `logGuestApkState` 之后、`LoadedApk.makeApplication` **之前**（参数：包名、进程名、访客 `ClassLoader`、访客 `ApplicationInfo`）——**这是插件装 Xposed 类框架的唯一正确时机**，晚于 `makeApplication` 就错过访客 `Application` 的 `attachBaseContext`；`AFTER_APPLICATION_CREATE` 在 `callApplicationOnCreate` 之后，第三参数是 guest `Application`，插件 `Class.forName` 访客类必须用它的 `getClassLoader()`（插件父加载器是宿主，看不到访客 APK）。主进程 / 服务进程的事件（`ON_MAIN_PROCESS_INIT` / `ON_SERVICE_INIT`）由 `ProcessCore.loadPlugins` 派发。

### 7. 关键符号速查表（类 → 方法 → 行号 → 作用）

| 类 | 方法（行号） | 作用 |
|---|---|---|
| `Bcore/src/main/java/xin/micro/blackbox/BlackBoxCore.java` | `getBActivityManager()` `:99`、`doAttachBaseContext(Context)` `:146`、`startActivity(Intent,int)` `:216`、`launchApk(String,int)` `:220` | 宿主入口；`launchApk` 取 `launchIntentForPackage` 后转 `startActivity` |
| `Bcore/box-client/.../client/managers/BActivityManager.java` | `startActivity(Intent,int)` `:54`、`initProcess(...)` `:37`、`restartProcess(...)` `:46` | 客户端侧 Binder 代理封装 |
| `Bcore/src/main/java/xin/micro/blackbox/server/am/BActivityManagerService.java` | `startActivity(Intent,int)` `:419`、`restartProcess(...)` `:414`、`initProcess(AIDL)` `:405` | :black 侧 AMS 服务入口 |
| `Bcore/src/main/java/xin/micro/blackbox/server/am/ActivityStack.java` | `startActivityLocked(...)` `:180`、`startActivityProcess(...)` `:401`、`getStartStubActivityIntentInner(...)` `:533` | 解析 ActivityInfo、管 task、拼 Stub 影子 Intent |
| `Bcore/src/main/java/xin/micro/blackbox/server/BProcessManager.java` | `startProcessIfNeedLocked(...)` `:65`、`initProcessL(ProcessRecord)` `:165`、`attachClientL(...)` `:179`、`restartProcess(...)` `:136` | 进程创建闸门；`_VM_\|_init_process_` 发起方 |
| `Bcore/src/main/java/xin/micro/blackbox/server/ProcessRecord.java` | `getProviderAuthority()` `:96`、`getClientConfig()` `:100` | Stub provider authority 与 ClientConfig 来源 |
| `Bcore/box-share/.../utils/provider/ProviderCall.java` | `callSafely(...)` `:22`、`call(...,retryCount)` `:31` | 默认 5 次重试的 provider `call()` |
| `Bcore/box-client/.../client/stub/StubContentProvider.java` | `call(...)` `:32`（`:37` 唯一调 `initProcess`、`:40` 回传 binder） | **BClient.initProcess 全局唯一调用点** |
| `Bcore/box-client/.../client/StubManifest.java` | `getStubAuthorities(int)` `:31`、`getStubActivity(int)` `:35` | 生成 Stub authority / StubActivity 类名 |
| `Bcore/box-client/.../client/BClient.java` | `class BClient extends IBClient.Stub` `:102`、`initProcess(ClientConfig)` `:145`、`bindApplication()` `:266`、`bindApplication(String,String)` `:272`、`handleBindApplication(...)` `:311`、`getClientConfig()` `:1033` | 访客进程侧总控：配置、Hook、加载 APK、Application、插件事件 |
| `Bcore/box-client/.../client/ClientMain.java` | `init()` `:20` | AttachBaseContext 阶段 Native 加载 + 插件加载 |
| `Bcore/box-client/.../client/stub/StubActivity.java` | `onCreate(Bundle)` `:26` | 影子 Activity：finish + 转派访客真实 Intent |
| `Bcore/box-client/.../client/hook/proxies/app/HCallbackStub.java` | `handleMessage(...)` `:66`、`handleLaunchActivity(Object)` `:184` | LAUNCH_ACTIVITY 拦截、ClientConfig 判空与 bindApplication 守卫 |

## 硬约束 / 陷阱

- **`BClient.initProcess(ClientConfig)` 的唯一调用点是 `StubContentProvider.call`**：不要臆造第二处调用；排查「ClientConfig 何时就绪」就从 `_VM_|_init_process_` 这条线追。
- **进程创建 ≠ 初始化完成**：`:pN` 可能只是系统为 provider `call()` 而 fork，此时 `BClient.clientConfig == null`，靠 `HCallbackStub.java:212` 的判空守卫触发 `restartProcess` 兜底。
- **一个进程只 attach 一次**：`BClient.initProcess` 里 `if (this.clientConfig != null) throw new RuntimeException("reject init process: ...")`。
- **`initLock` 并发闸门**：`:83 block()` 与 `:206 open()` 必须配对，否则并发启动同一进程者会永久阻塞。
- **`initProcessL` 必须成功后才拼 stub Intent**：否则 `StubActivity` 拿不到 ClientConfig；失败回滚 `processMap`/`pidsSelfLocked` 后由 `ActivityStack` 抛 `"Unable to create process"`。
- **`VMCore.load()` 重复调用**：`BClient.initProcess`（`:155`）与 `ClientMain.init()`（`:23`）各一次，历史遗留（源码注释 `// wtf???`），不要当成两次不同初始化去改。
- **插件取访客类必须用 guest Application 的 ClassLoader**：`AFTER_APPLICATION_CREATE` 第三参数提供了它。
- 全项目通用硬约束（Proxy / 插件 / 构建 / Native 铁律）见 [02-hard-rules.md](./02-hard-rules.md)，启动链路里改 `ActivityManagerStub`、`ClientMain`、路径映射时尤其要先过那一篇。

## 相关文件 / 延伸阅读

- 同目录：[README.md](./README.md)、[02-hard-rules.md](./02-hard-rules.md)、[03-config-and-env.md](./03-config-and-env.md)
- 分层文档：[20-java/01-core-entry.md](../20-java/01-core-entry.md)、[20-java/02-server.md](../20-java/02-server.md)、[20-java/05-stub-components.md](../20-java/05-stub-components.md)、[30-native/01-overview.md](../30-native/01-overview.md)
- 既有设计文档：doc/AboutLaunchApk2.md（[../../../doc/AboutLaunchApk2.md](../../../doc/AboutLaunchApk2.md)）、doc/AboutLaunchApk.md（[../../../doc/AboutLaunchApk.md](../../../doc/AboutLaunchApk.md)）
- 知识库：[AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md)（§3.1 进程、§3.6 插件事件、§5 风险）
