# 04 / 系统服务代理层（`hook/proxies/`）

> 讲 `Bcore/box-client/src/main/java/xin/micro/blackbox/client/hook/proxies/` 下的**具体系统服务
> Hook**：目录组织、两种服务入口范式、可复用 MethodHook / delegate / fixer / env / provider，
> 以及 §3.5「服务 hook 现状与死代码」（改某个服务前必读）。
>
> 通用机制（`HookManager` / `ClassInvocationStub` / `InvocationBridgeBinder` / CheckJNI 硬规则）在
> [03-hook-framework.md](./03-hook-framework.md)，本文只看「每个服务怎么接进来」。

---

## 职责 / 定位

`HookManager.init()` 里 `addInjector(new XxxStub())` 加进来的几十个 `IInjectHook`，绝大多数是
`proxies/` 下的 `XxxStub extends ClassInvocationStub`（少数是 `BinderInvocationStub` /
`BinderInvocationStubX`）。每个 Stub 做三件事（`ClassInvocationStub.injectHook():67`）：

1. `getWho()` —— 拿到真实系统服务接口对象（`Singleton` / `ServiceManager.getService`）；
2. `inject()` —— 把代理对象写回单例或 `ServiceManager.sCache`；
3. `onBindMethod()` —— `addMethodHook(...)` 注册要拦截的方法名 → `MethodHook` 映射。

目录按「一个系统服务一个子目录」组织。当前源码 `proxies/` 下有 **50 个一级目录**（另有一个
`proxy-readme.md`）：`accessibility / account / am / app / appops / appos / appwidget / audio /
backup / battery_stats / bluetooth / clipboard / context / context_hub / devicepolicy / display /
dropbox / fingerprint / global / gms / hardware / imms / input / isms / isub / libcore / location /
media / miui / net / network / notification / os / permission / persistent_data_block / phonesubinfo /
pm / power / search / session / storage_stats / system / telecom / telephony / usage / vibrator /
view / vm / wallpaper / wifi`。其中 `am/`（ActivityManager / ActivityTaskManager）、
`context/providers/`（ContentProvider 桥接）、`notification/`（两套语义）是改动最频繁、坑最多的三处。

`pm/` 是「应用可见性」的总入口，改之前先分清：

| 文件 | 基类 | 职责 |
|---|---|---|
| `pm/PackageManagerStub` | —（**不再继承 `BinderInvocationStub`**，只做 native 拦截登记） | `IPackageManager` 的全部 hook（约 64 个方法），走 native binder 拦截。类名沿用旧 `PackageManagerStub`，实现由原 `LitePackageManagerStub` 迁来，见 [../30-native/10-binder-interception.md](../30-native/10-binder-interception.md) |
| *（已删除）* `pm/PackageManagerStub` | —（`@Deprecated` 空壳） | 旧 reflect.Proxy 版，早已停用；迁移完成后连空壳一起删除 |
| `pm/LauncherAppsStub` | `BinderInvocationStub` | `ILauncherApps`：桌面看到的「已安装应用」列表、图标是否可用 |
| `pm/ShortcutManagerStub` | `BinderInvocationStub` | `IShortcutService`：快捷方式读写与配额 |

> `IPackageManager` 迁走之后，**进程里不再有任何 `ActivityThread.sPackageManager` /
> `ContextImpl.mPackageManager` / `ApplicationPackageManager#mPM` 的替换** —— 那些字段装的是
> 真实 `IPackageManager`，拦截发生在 `IPCThreadState::transact`。因此
> `SearchManagerStub` 取「未被 hook 的 PM」也不再依赖注入前的快照（见该类的
> `realComponentExists` 注释）。`BinderInvocationStubX` / `ReplaceBinderHooks` /
> `ResultBinderHook` 同步删除：它们只为 PM 这一套存在。

`pm` 的三条经验（详见 `AGENTS_MEMORY.md` §5.5-17..19）：① 带 `ComponentName` 的查询一旦参数解码少跳
AIDL 的 presence int，就会整条静默退化成转发，现象就是「虚拟空间里的应用一个都查不到」；
② 会改状态的接口（`setPackageStoppedState` / `revokeRuntimePermission` /
`setApplicationEnabledSetting`）第一个参数是「作用在谁身上」，改成宿主包名会 **停用宿自己**；
③ `getNameForUid`（返回 `String`）与 `getPackagesForUid`（返回 `String[]`）不能共用一个 hook。

本版新增的三个服务 stub（补的是「访客里某些功能永久不可用」的空白）：
`app/RoleManagerStub`（默认应用角色，`IRoleManager` 在 Q+）、
`wallpaper/WallpaperManagerStub`（Android 14+ `isWallpaperSupported` 恒 false → 「设为壁纸」被禁用）、
`vibrator/VibratorManagerStub`（S 起 `VibratorService` 被 `VibratorManagerService` 取代，
`HookManager` 原本只对 `< S` 注册旧 `VibratorStub`，S+ 完全没人接管振动）。

---

## 关键内容

### 两种服务入口对比（最典型的两代范式）

| | `ActivityManagerStub` | `ActivityTaskManagerStub` |
|---|---|---|
| 文件 | `hook/proxies/am/ActivityManagerStub.java:62` | `hook/proxies/am/ActivityTaskManagerStub.java:34` |
| 基类 | `ClassInvocationStub`（已从 `BinderInvocationStub` 迁出） | `ClassInvocationStub`（已迁移完成） |
| 服务名 | `IActivityManagerSingleton`（framework 单例） | `ServiceManager.getService("activity_task")`（`SERVICE_NAME="activity_task":37`） |
| `getWho()` | `:66` = `Singleton.get.call(ActivityManagerOreo.IActivityManagerSingleton.get())` | `:40` = `IActivityTaskManager.Stub.asInterface(ServiceManager.getService(SERVICE_NAME))` |
| `inject()` | `:77` = `Singleton.mInstance.set(...)` | `:46` 写 `ServiceManager.sCache`（`mirror` 反射） |
| `createProxyInvocation()` | **覆写** `:95`：返回 dex 真实 `IActivityManager$Stub$Proxy`（`Class.forName("android.app.IActivityManager$Stub").getMethod("asInterface", IBinder.class).invoke(null, new InvocationBridgeBinder(target, this, base))`，失败回退 `super`） | 用 `ClassInvocationStub` 默认路径 + `InvocationBridgeBinder`，对外只暴露 `IActivityTaskManager$Stub$Proxy` |
| 为什么要桥 | `IActivityManagerSingleton` 会被 native/JNI 反射调用（§3.3），不能用 Java Proxy | 同左；已统一到 `ClassInvocationStub + InvocationBridgeBinder` |

两者都不再把 `java.lang.reflect.Proxy` 写回系统单例 —— 这是 §3.3 硬规则落地后的形态。
`ActivityManagerStub.onBindMethod():126` 注册 `getContentProvider` / `startService` / `bindService` /
`broadcastIntent` / `registerReceiver` / `getIntentSender` / `peekService` / `getRunningAppProcesses` /
`grantUriPermission` 等 Hook；其中一批是死代码（见 §3.5）。

---

### 可复用辅助层（表格：文件/类 → 职责）

#### `hook/base/` —— 通用 `MethodHook` 子类（14 个）

| 类 | 职责 |
|---|---|
| `ResultStaticMethodHook` | 把调用替换成固定返回值（不读原服务） |
| `AutoResultStaticMethodHook` | 按返回类型自动给「空/零」结果 |
| `StaticMethodHook` | 静态（无 base）方法的 Hook 基类 |
| `ReplaceCallingPkgMethodHook` | 把 `callingPackage` 参数改成宿主包名（过 `checkCallerIsSameApp`） |
| `ReplaceSpecPkgMethodHook` | 指定位置/指定包名替换 |
| `ReplaceCallingPkgAndLastUserIdMethodHook` | 同时换包名与末尾 `userId` |
| `ReplaceSequencePkgMethodHook` | 按参数序号换包名 |
| `ReplaceLastPkgMethodHook` | 只换最后一个包名参数 |
| `ReplaceLastUserIdMethodHook` | 只换最后一个 `userId`，且**仅当值 == `BClient.getUid()`** 时替换 |
| `ReplaceUidMethodHook` / `ReplaceLastUidMethodHook` | 换 uid 参数 |
| `ReplaceUidAndPackageMethodHook(name, index)` | 成对改写「包名 + uid」（如 `getBubblePreferenceForPackage`） |
| `AllFilesAccessAppOpHook` / `AllFilesAccessPermissionHook` | 放行所有文件访问相关的 appops / 权限检查 |
| `README.md` | 该目录约定说明 |

> `FixedResultHook` **不在** `base/`，是 `NotificationManagerStub.java:894` 的 `static class` 内部类
> （`extends MethodHook`，构造带 `(String name, Object result)`）。它和 `ResultStaticMethodHook`
> 语义相近，但专用于 §3.5 的「system 守卫 → 类型正确默认值」场景。

#### `hook/delegate/` —— 框架对象代理

| 类 | 职责 |
|---|---|
| `InstrumentationDelegate.java` | 代理 `ActivityThread.mInstrumentation`，拦截 `callActivityOnCreate` 等生命周期 |
| `AppInstrumentation.java` | 访客 Application 创建、`newApplication` / `callApplicationOnCreate` 前后的改写 |
| `ContentProviderDelegate.java:41` | **只剩静态方法**：`update(Object holder, String auth):52`、`init():83`、`clearSettingProvider():109`，`private clearContentProvider(Object):127`；本身不再是 `ClassInvocationStub`（历史 `injectHook()` 已删除，见知识库 §5.5-5） |
| `ServiceConnectionStubX.java` | 代理 `IServiceConnection`，把真实 Service 的 `ComponentName` 换成访客视角 |
| `ServiceConnectionDelegate.java` | `bindService` 回调包装 |
| `ActivityLifecycleDelegate.java` | Activity 生命周期回调分发 |

#### `hook/fixer/` —— 上下文/组件修补

| 类 | 职责 |
|---|---|
| `ContextFixer.java` | 把访客 `Context` 的 `getOpPackageName()` 改成宿主包名；修 `packageName` / `basePackageName` / `mPackageInfo` |
| `ActivityFixer.java` | 修 Activity 的 `mToken` / `mActivityInfo` / `mIntent`、标题、task 归属，让系统认这个 Stub Activity |

> ⚠️ `ContextFixer` 把 `getOpPackageName()` 改成宿主包名，是 §3.5 里 `NotificationManagerStub`
> 必须用 `resolveGuestPackage(Object[])` 而不是 `args[0]` 的根本原因。

#### `hook/env/` —— 运行环境

| 类 | 职责 |
|---|---|
| `ClientSystemEnv.java` | 访客侧系统环境伪装（`Build` / `SystemProperties` / 进程名等） |
| `VirtualRuntime.java` | 运行时调整（Runtime / 类加载器 / 异常处理相关开关） |

#### `hook/provider/` 与 `proxies/context/providers/` —— ContentProvider 代理

| 类 | 职责 |
|---|---|
| `hook/provider/FileProvider.java` / `FileProviderHandler.java` | 把访客的 `content://` / `file://` URI 转成宿主可访问的真实路径，配合 `PathRedirect` |
| `proxies/context/providers/ProviderCallBridge.java:37` | `extends Binder`；**只接管 `IContentProvider.call` 事务**。`FALLBACK_CALL_TRANSACTION = IBinder.FIRST_CALL_TRANSACTION + 20 = 21`（`:46`），优先反射读 `IContentProvider.CALL_TRANSACTION`（实测 21）；`wrap()`、`call` 本地处理后转发 |
| `proxies/context/providers/SettingsProviderStub.java` | `Settings.Global/System/Secure` 的虚拟读写；`invoke` 的 `asBinder` 分支改成 `ProviderCallBridge.wrap(base.asBinder(), this)`（`:342`） |
| `proxies/context/providers/ContentProviderStub.java` / `VContentProvider.java` | 访客 ContentProvider 的虚拟分发与包装 |

#### `client/utils/MethodParameterUtils.java` —— 参数改写工具

| 方法 | 行 | 职责 |
|---|---|---|
| `replaceFirstAppPkg(Object[])` | 32 | 换第一个访客包名为宿主包名 |
| `replaceAllAppPkg(Object[])` | 48 | 换全部包名参数 |
| `replaceLastUserId(Object[])` | 64 | 仅当 `值 == BClient.getUid()` 时替换末尾 userId |
| `replaceBroadcastUserId(Object[])` | 85 | 取 `args.length - 1`（两种广播的 `int userId` 都在最后），是 `Integer` 就收敛到 `BUserHandle.getUserId(Process.myUid())` |
| `replaceLastAppPkg(Object[])` / `replaceSequenceAppPkg(Object[], int)` | 99 / 109 | 换末尾/指定序号包名 |
| `getParamsIndex(Class[], Class)` / `getIndex(Object[], Class)` / `getIndex(Object[], Class, int)` | 119 / 129 / 133 | 按类型定位参数下标 |
| `replaceGuestCallingPackage(Object[])` / `(Method, Object[])` | 159 / 169 | 换访客调用包名；后者只处理签名里声明为 `String` 的位置 |

---

## §3.5 服务 hook 现状与死代码（改服务前必读）

> 依据 `AGENTS_MEMORY.md` §3.5 与当前源码（Android 16 语义）。这一节区分「代码里有」和「运行时生效」。

### Android 16 `IActivityManager` 的真实方法 vs 死代码

`IActivityManager` 在 Android 16 里**真实存在**：`getContentProvider` / `startService` / `stopService` /
`bindService` / `bindServiceInstance` / `unbindService` / `broadcastIntent(-WithFeature)` /
`registerReceiver(-WithFeature)` / `unregisterReceiver` / `getIntentSender(-WithFeature)` /
`sendIntentSender` / `peekService` / `publishService` / `getRunningAppProcesses` / `getServices` /
`getCurrentUser` / `isUserRunning` / `grantUriPermission` / `finishActivity` /
`getHistoricalProcessExitReasons` / `getLaunchedFromUid`。

- **本项目不需要 hook `getLaunchedFromUid` 一类**：访客与宿主**同 uid**，系统返回的就是
  `Process.myUid()`，改了反而错。
- **从 12 → 16 大量方法迁到 `IActivityTaskManager`**：`startActivities` / `getCallingPackage` /
  `getCallingActivity` / `activityResumed` / `activityDestroyed` / `setTaskDescription` /
  `shouldUpRecreateTask` / `startNextMatchingActivity` / `getPackageForToken` 等。
  因此 **`ActivityManagerStub` 里挂这些 `CommonStub` Hook 实际是死代码** —— 生效的是
  `ActivityTaskManagerStub` 那一份。排查「改了 AM Hook 没效果」先确认方法是不是已经迁走。

### `getContentProvider` → `ContentProviderHolder` 序列化 → `ProviderCallBridge`

`getContentProvider` 的返回值会被 `ContentProviderHolder` 序列化：Java wrapper Proxy 在 Parcel 里
**只剩底层 binder**（Java Proxy 壳不会被序列化）。所以：

- 新增 `proxies/context/providers/ProviderCallBridge.java:37`，**只接管 `IContentProvider.call` 事务**；
- 把 settings 的 `call` 引回 `SettingsProviderStub` 的虚拟读写（避免宿主缺 `WRITE_SETTINGS` 权限被拒）；
- `SettingsProviderStub.invoke` 的 `asBinder` 分支 = `ProviderCallBridge.wrap(base.asBinder(), this)`。

**Android 16 坑**：framework 已**没有** `android.content.IContentProvider$Stub`（`Class.forName` 抛
`ClassNotFoundException`）。事务号改读接口自己的 `IContentProvider.CALL_TRANSACTION`（= 21，
即 `FIRST_CALL_TRANSACTION + 20`），取不到时用该值兜底（`ProviderCallBridge.java:46/:88/:91`）。
`call` 真正走 binder 的签名首参是 `AttributionSource`（5 参）；首参为 String 的 4 参重载不是事务编码。
Android 16 的 `ContentProviderProxy.call` 对 `AttributionSource` 直接 `writeToParcel`、对 `Bundle`
直接 `writeBundle`（**均无 presence 位**），旧版本可能用 `writeTypedObject`（带 presence），所以桥接把
「Parcelable 带不带 presence」和「Bundle 带不带」当两个独立 bit，四种组合各试一次，只有
`dataPosition() == dataSize()` 才接管。同进程桥接是本地 Binder，`Binder.transact()` 直接回调
`onTransact()` 不置 `sIsHandlingBinderTransaction`，故必须读 `AttributionSourceState`（public AIDL 类，
其 `CREATOR` 无校验）再走 `public AttributionSource(AttributionSourceState)` 构造，否则抛
`SecurityException: AttributionSource should be unparceled during a binder transaction...`。

`ContentProviderDelegate` 现在**只有静态方法**（`update`:52 / `init`:83 / `clearSettingProvider`:109，
`class:41`），本身不再是 `ClassInvocationStub`；历史那段 `injectHook()` 已确认废弃并删除。

### 编译坑与广播 userId 越权

- `UserHandle.getUserId(int)` 是 **@hide**，android.jar 里没有（报错「找不到符号」）。取 user id 一律
  `BUserHandle.getUserId(Process.myUid())`（`box-share/.../server/user/BUserHandle.java:208`）。
- 访客 `sendBroadcastAsUser(..., user 1)` 时真正执行 Binder 调用的是宿主（uid `u0a205`, user 0），
  框架报 `Permission Denial: ... asks to run as user 1 but is calling from uid u0a205; this requires
  INTERACT_ACROSS_USERS_FULL` 且每毫秒刷一条。修法：在 `BroadcastIntent.hook` 的 `method.invoke`
  之前调 `MethodParameterUtils.replaceBroadcastUserId(Object[]):85`，取 `args.length - 1` 收敛到
  `BUserHandle.getUserId(Process.myUid())`。
  ⚠️ **不要和 `replaceLastUserId(:64)` 混用**：后者只在「值 == `BClient.getUid()`」时替换。

### `INotificationManager` 两套语义（混起来就崩）

文件 `hook/proxies/notification/NotificationManagerStub.java:40`（`extends BinderInvocationStub`），
服务端 `Bcore/src/main/java/xin/micro/blackbox/server/notification/BNotificationManagerService.java`。

| 语义 | 去向 | 做法 |
|---|---|---|
| **渠道/分组读写**（`createNotificationChannels` / `getNotificationChannels` / `getNotificationChannelGroups` / `deleteNotificationChannel` …） | **全部走 `BNotificationManagerService` 自有存储**，绝不落到真实 `NotificationManagerService` | 客户端 Hook 把调用转成 `BNotificationManager.get()` 的 Binder 调用 |
| **toast / zen / policy**（`enqueueToast` / `getImportance` / `areNotificationsEnabled` / `getNotificationPolicy` …） | **留真实服务** | `ReplaceCallingPkgMethodHook` 把包名换成宿主包名（例：`enqueueToast`:134、`getImportance`:138） |

- **服务端存储的桶 key 是「访客包名」**：`BNotificationManagerService.getPackageUserKey():68` =
  `packageName + "#" + userId`，写入时取调用进程 `ProcessRecord.getPackageName()`。而 AIDL 里的
  `callingPkg` 参数常常是 `Context#getOpPackageName()`，已被 `ContextFixer` 改写成**宿主包名**。所以
  `getNotificationChannels(callingPkg, targetPkg, userId)` **不能直接把 `args[0]` 当桶 key**，
  必须先挑「已安装的访客包名」：`NotificationManagerStub.resolveGuestPackage(Object[]):698`
  （使用点 `:485 / :547 / :642 / :678`）。
- `getNotificationChannelGroupsWithoutChannels(String pkg)` 是 Android 16 新增的 **IpcDataCache 专用**
  接口；以前没 hook 时带访客包名落到真实服务 → `checkCallerIsSameApp` 抛
  `SecurityException: Package <guest> is not owned by uid <host>`，崩在 `QQ_COMMON` 线程
  （`NotificationHandler.<init>`）直接杀访客进程。**客户端只要升级到走缓存分支，任何没 hook 的
  `...WithoutChannels` 都是必崩点**；该接口约定「只回分组头、不带渠道」，返回前要用
  `mirror.android.app.NotificationChannelGroup.mChannels` 清空渠道（`setChannels` 是 @hide）。
- `createNotificationChannels` / `createNotificationChannelGroups` 的第二个参数在 Android 11+ 是
  **`ParceledListSlice` 而不是 `List`**，`arg instanceof List` 永远为 false，必须
  `ParceledListSliceCompat.getList(arg)` 解包，否则渠道/分组创建被**静默丢弃**。
- `getConversationNotificationChannel(...)` 的渠道 id 是 `args[3]`（最后一个是 conversationId），
  服务端用 `canNotifyAsPackage` 判定，访客调用必抛，客户端已降级成普通渠道查询。

### 三类守卫，三种处理（逐个到 `NMS16.java` 核过）

| 守卫 | 换包名能否救 | 处理 |
|---|---|---|
| `checkCallerIsSameApp(pkg)` / `checkCallerIsSystemOrSameApp(pkg)` | **能** | `ReplaceCallingPkgMethodHook` 换宿主包名（`isPackagePaused` / `areBubblesAllowed` / `shouldHideSilentStatusIcons` / `setNotificationDelegate` / `canNotifyAsPackage` / `getPackageImportance` / `getAppActiveNotifications` …）；`getBubblePreferenceForPackage(String,int)` 用 `ReplaceUidAndPackageMethodHook(name, 0)` 成对改写 |
| `checkCallerIsSystem()` / `enforceSystemOrSystemUI()` / `checkCallerIsSystemOrSystemUiOrShell()` | **不能**（只认 system） | `FixedResultHook(name, result)` 给**类型正确**的默认值：`getActiveNotifications*` / `getHistoricalNotifications*` / `canShowBadge` / `clearData` / `getEnabledNotificationListeners*` / `getZenModeConfig` / `getDefaultZenPolicy` …；`getNumNotificationChannelsForPackage` / `getDeletedChannelCount` / `getBlockedChannelCount` / `onlyHasDefaultChannel` 用 `CountChannelsHook` 实测服务端数量 |
| `enforcePolicyAccess(pkg\|uid, method)`（`NMS16.java:6449/6458`） | **不能**（先看 `MANAGE_NOTIFICATIONS`，再查授权 condition provider） | 勿扰/自动规则整族（`get/setAutomaticZenRule*` / `getAutomaticZenRules` / `setInterruptionFilter` / `setNotificationPolicy` / `setZenMode` …）统一 `FixedResultHook` 成**空状态** |

**返回值类型必须对得上**：`removeAutomaticZenRules` 返回 boolean，给 null 会在访客侧自动拆箱 NPE；
`getAutomaticZenRuleState` 返回 int；集合类返回 `emptyParceledListSlice()` 而不是 null（客户端普遍直接
`.getList()`）。启动期探测接口（QQ/TIM 成片调用，`hasSentValidMsg` / `areBubblesEnabled` /
`getNotificationHistory` / `getEffectsSuppressor` …）**任何一次未捕获的 `SecurityException` 都会杀掉
访客进程**，必须一并拦成默认值。

> ⚠️ **`ClassInvocationStub.addMethodHook` 是 `Map.put`**：后注册**静默覆盖**先注册。勿扰整族**不要**
> 再注册 `ReplaceCallingPkgMethodHook` 同名项（本次 `setNotificationPolicy` 等 4 个名字重复注册踩过坑）。
> 另有一族参数是 `ComponentName` 而非包名：`ReplaceComponentPkgHook` 换组件包名
> （`isNotificationListenerAccessGranted` 等）；`setNotificationListenerAccessGranted*` /
> `requestBind*` 换完包名仍过不了签名权限、或会改**宿主**状态，直接 `FixedResultHook(null)` 空操作。

---

## 硬约束 / 陷阱（速查）

- 服务入口优先用 **`ClassInvocationStub + InvocationBridgeBinder`**（AM / ATMS 已迁移）；任何写回
  `IActivityManagerSingleton` / `ServiceManager.sCache` 的对象**不能是 Java Proxy**（§3.3）。
- 改 `ActivityManagerStub` 前先确认方法在 Android 16 是否还留在 `IActivityManager`；迁到
  `IActivityTaskManager` 的那些 Hook 是死代码。
- `getContentProvider` 返回值经 `ContentProviderHolder` 序列化后只剩 binder；settings 虚拟读写只能靠
  `ProviderCallBridge` 接管 `IContentProvider.call`，**不要**假设 Android 16 还有 `IContentProvider$Stub`。
- `CALL_TRANSACTION = IBinder.FIRST_CALL_TRANSACTION + 20 = 21`（从 `IContentProvider.CALL_TRANSACTION`
  读取，取不到用 21 兜底）。
- 通知渠道/分组**只走 `BNotificationManagerService`**；桶 key 是访客包名 `packageName+"#"+userId`，
  `callingPkg` 已被 `ContextFixer` 改成宿主，必须 `resolveGuestPackage(Object[])`。
- system 守卫 / policy 守卫用 `FixedResultHook` 且**返回类型要精确**；注意 `addMethodHook` 的
  `Map.put` 覆盖语义。
- 取 userId 用 `BUserHandle.getUserId(Process.myUid())`；广播用 `replaceBroadcastUserId(:85)`，
  别用 `replaceLastUserId(:64)`。

---

## 相关文件

- 通用 Hook 机制与两条硬规则：[03-hook-framework.md](./03-hook-framework.md)
- 跨层硬约束汇总：[50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md)
- 占位组件：[05-stub-components.md](./05-stub-components.md)
- 共享层 `BUserHandle` / `BEnvironmentX`：[07-share-layer.md](./07-share-layer.md)
- 既有设计文档：[doc/Hooks_AboutBinder.md](../../../doc/Hooks_AboutBinder.md)、[doc/proxyX-readme.md](../../../doc/proxyX-readme.md)
- 知识库：[AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) §3.5「服务 hook 现状」、§5.5「已废弃实现」
