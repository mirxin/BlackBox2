# 04 / 系统服务代理层（`hook/proxies/`）

> 讲 `Bcore/box-client/src/main/java/xin/micro/blackbox/client/hook/proxies/` 下的**具体系统服务
> Hook**：目录组织、统一的 `register()` 范式、delegate / fixer / env / provider，
> 以及 §3.5「服务 hook 现状与死代码」（改某个服务前必读）。
>
> 通用机制（`HookManager` / `NativeBinderRegistry` / `BinderMethodHook` / `NativeCalls` / CheckJNI 硬规则）在
> [03-hook-framework.md](./03-hook-framework.md)，本文只看「每个服务怎么接进来」。

---

## 职责 / 定位

`proxies/` 下**所有**服务 stub（当前 62 个 `register()`）都是同一种形态：

```java
public final class XxxStub {
    private XxxStub() {}
    public static void register() { … NativeBinderRegistry.register(new Interface(…)); }
}
```

它们**不再**是 `IInjectHook`，`HookManager.init()` 也不再 `addInjector` 它们 —— 登记的唯一入口是
`hook/binder/NativeBinderInterceptors.install()`，它以 `XxxStub.register()` 的形式逐个调起
（版本 / ROM 条件仍用 `BuildCompat` 与 `mirror.*.TYPE` 判据，判据不成立就不登记）。

范本是 `pm/PackageManagerStub`：`register()` 里 `NativeCalls.interfaceOf(DESCRIPTOR)` 拿接口类、
`new HashMap<String, BinderMethodHook>()` 填方法名 → hook、外层 `try/catch(Throwable)` 降级。

> 历史（已删除）：每个 Stub 原先是 `XxxStub extends ClassInvocationStub`（少数
> `BinderInvocationStub` / `BinderInvocationStubX`），靠 `getWho()` / `inject()` / `onBindMethod()`
> 三件套把 reflect.Proxy 写回单例或 `ServiceManager.sCache`。这套写法连同基类一起删除了。

目录按「一个系统服务一个子目录」组织。当前源码 `proxies/` 下有 **49 个一级目录**（另有一个
`proxy-readme.md`）：`accessibility / account / am / app / appops / appos / appwidget / audio /
backup / battery_stats / bluetooth / clipboard / context / context_hub / devicepolicy / display /
dropbox / fingerprint / global / gms / hardware / imms / input / isms / isub / location /
media / miui / net / network / notification / os / permission / persistent_data_block / phonesubinfo /
pm / power / search / session / storage_stats / system / telecom / telephony / usage / vibrator /
view / vm / wallpaper / wifi`（`libcore/` 已随 `OsStub` 删除）。其中 `am/`（ActivityManager /
ActivityTaskManager）、`context/providers/`（ContentProvider 桥接）、`notification/`（两套语义）是
改动最频繁、坑最多的三处。`system/`（`LockSettingsStub` / `SystemUpdateStub` / `WifiScannerStub`）
与 `global/PermissionCacheCompat`、`app/HCallbackStub` 是仅剩的 `IInjectHook`。

`pm/` 是「应用可见性」的总入口，改之前先分清：

| 文件 | 形态 | 职责 |
|---|---|---|
| `pm/PackageManagerStub` | `public final class` + `static register()` | `IPackageManager` 的全部 hook（约 64 个方法）。类名沿用旧 `PackageManagerStub`，实现由原 `LitePackageManagerStub` 迁来，是全部 stub 的**范本**，见 [../30-native/10-binder-interception.md](../30-native/10-binder-interception.md) |
| `pm/LauncherAppsStub` | `static register()` | `ILauncherApps`：桌面看到的「已安装应用」列表、图标是否可用 |
| `pm/ShortcutManagerStub` | `static register()` | `IShortcutService`：快捷方式读写与配额。返回值的交付形态（直接返回 / 返回 `AndroidFuture` / 回填末参 `AndroidFuture`）按接口实际签名反射判定，见 [../30-native/10-binder-interception.md](../30-native/10-binder-interception.md) |

> 已删除：`LitePackageManagerStub`（旧 `BinderInvocationStubX` 实现）、旧的 `@Deprecated`
> `PackageManagerStub` 空壳、`ReplaceBinderHooks` / `ResultBinderHook`。

> `IPackageManager` 迁走之后，**进程里不再有任何 `ActivityThread.sPackageManager` /
> `ContextImpl.mPackageManager` / `ApplicationPackageManager#mPM` 的替换** —— 那些字段装的是
> 真实 `IPackageManager`，拦截发生在 `IPCThreadState::transact`。因此
> `SearchManagerStub` 取「未被 hook 的 PM」也不再依赖注入前的快照（见该类的
> `realComponentExists` 注释）。

`pm` 的三条经验（详见 `AGENTS_MEMORY.md` §5.5-17..19）：① 带 `ComponentName` 的查询一旦参数解码少跳
AIDL 的 presence int，就会整条静默退化成转发，现象就是「虚拟空间里的应用一个都查不到」；
② 会改状态的接口（`setPackageStoppedState` / `revokeRuntimePermission` /
`setApplicationEnabledSetting`）第一个参数是「作用在谁身上」，改成宿主包名会 **停用宿自己**；
③ `getNameForUid`（返回 `String`）与 `getPackagesForUid`（返回 `String[]`）不能共用一个 hook。

本版新增的三个服务 stub（补的是「访客里某些功能永久不可用」的空白）：
`app/RoleManagerStub`（默认应用角色，`IRoleManager` 在 Q+）、
`wallpaper/WallpaperManagerStub`（Android 14+ `isWallpaperSupported` 恒 false → 「设为壁纸」被禁用）、
`vibrator/VibratorManagerStub`（S 起 `VibratorService` 被 `VibratorManagerService` 取代，
`NativeBinderInterceptors` 对 `< S` 只登记旧 `VibratorStub`，S+ 才登记 `VibratorManagerStub`）。

---

## 关键内容

### 统一范式（`register()`）与两个最典型的服务

现在的 stub 长得都一样 ——「一个类一个服务，一个 `register()`」：

```java
public final class XxxStub {
    private static final String DESCRIPTOR = "android.xxx.IXxx";   // 与 AIDL 逐字一致
    private static final String SERVICE = "xxx";                   // ServiceManager 里的名字
    private XxxStub() {}

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) { Log.w(TAG, "… unavailable; hooks stay un-installed"); return; }
        try {
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, buildHooks()));
        } catch (Throwable t) { Log.e(TAG, "unable to register xxx hooks", t); }
    }
}
```

| | `ActivityManagerStub` | `ActivityTaskManagerStub` |
|---|---|---|
| 文件 | `hook/proxies/am/ActivityManagerStub.java` | `hook/proxies/am/ActivityTaskManagerStub.java` |
| 描述符 | `android.app.IActivityManager` | `android.app.IActivityTaskManager` |
| 服务名 | `activity` | `activity_task` |
| 登记 | `register()` → `new Interface(DESCRIPTOR, interfaceClass, buildHooks(), buildOutParams())`（带方向表：`getMemoryInfo` / `getMyMemoryState` 有 `out` 参数） | `register()` → `new Interface(DESCRIPTOR, interfaceClass, buildHooks())`（Q+ 才登记） |

两者都**不再**把 `java.lang.reflect.Proxy` 写回系统单例/单例字段 —— 这是 §3.3 硬规则落地后的形态：
`IActivityManagerSingleton` 里装的就是系统原本那个 `IActivityManager$Stub$Proxy`。

`ActivityManagerStub` 登记 `startActivity` / `startService` / `bindService` / `broadcastIntent` /
`registerReceiver` / `getIntentSender` / `peekService` / `getRunningAppProcesses` /
`grantUriPermission` / `getContentProvider` 等，其中一批是死代码（见 §3.5）。
`CommonStub` 是 AM/ATMS 共用的 hook 集合（`am/CommonStub.java`），带一个 `argsOffset` 参数
来表示「包名 / Intent 在第几个参数位」—— 因为两个接口的同名方法签名不同。

---

### 可复用辅助层（表格：文件/类 → 职责）

#### 通用 hook 现在放在 `hook/proxies/` 共享实现或各 Stub 内部

`hook/base/` **整个目录已删除**（14 个 `*MethodHook` 子类一并删除）。旧类的语义现在分别是
`BinderMethodHook` 的**共享实现**（`hook/proxies/` 根目录下，多个 Stub 复用）或**各 Stub 内部子类**
（只有该 Stub 才需要的特殊语义），命名与语义一一对应：

| 旧（已删除，`hook/base/` 下） | 现在 |
|---|---|
| `ResultStaticMethodHook(name, value)` | 共享 `ConstantHook(value)` / `ConstantHook(value, true)`；需要按返回类型算默认值或空转时用各 Stub 内部的 `FixedHook` / `NoOpHook` / `TruncatedHook`，注意 `void` 方法见 03-hook-framework §3.4 |
| `ResultStaticMethodHook(name, null)` | `ConstantHook(null, /*interceptNull*/ true)`，或自写 hook 覆写 `returnsNullResult()` |
| `AutoResultStaticMethodHook(name)` | `TruncatedHook(Method)`：注册期按 `method.getReturnType()` 算好零值（`defaultValue(...)`），返回类型是 `ParceledListSlice` 时每次现造空切片 |
| `StaticMethodHook(name)` / 任何「只转发」 | `ForwardHook(METHOD)`：`return NativeCalls.callQuietly(SERVICE, METHOD, args)` |
| `ReplaceCallingPkgMethodHook(name)` | 共享 `ReplaceFirstPkgHook(SERVICE, METHOD)`（`replaceFirstAppPkg` + `callQuietly` + 恒截断）/ `ReplaceCallingPkgHook(SERVICE, METHOD)`（`replaceFirstAppPkg` + `callUnchecked`）/ `ReplacePkgHook(SERVICE, METHOD, FIRST)`（改写成功才认领） |
| `ReplaceLastPkgMethodHook` / `ReplaceSpecPkgMethodHook` / `ReplaceSequencePkgMethodHook` | 共享 `ReplaceLastPkgHook(SERVICE, METHOD)` / `ReplacePkgHook(..., LAST)`；`ReplaceIndexPkgHook` / `ReplaceSequencePkgHook` 仍是各 Stub 内部类 |
| `ReplaceLastUserIdMethodHook` / `ReplaceUidMethodHook` / `ReplaceLastUidMethodHook` | `ReplaceLastUserIdHook` / `ReplaceUidHook`（同样只在「值 == `BClient.getUid()`」时替换） |
| `ReplaceUidAndPackageMethodHook(name, index)` | `UidAndPackageHook`（`NotificationManagerStub` 内成对改写「包名 + uid」） |

> 固定值那一族现在叫 `ConstantHook` / `FixedHook` / `NoOpHook` / `TruncatedHook`：`ConstantHook`
> 在 `hook/proxies/ConstantHook.java` 共享；`FixedHook` / `NoOpHook` / `TruncatedHook` 仍是各 Stub 的
> **内部类**（`extends BinderMethodHook`），专用于 §3.5 的「system 守卫 → 类型正确默认值」场景。
> 通用改写型 hook 在 `hook/proxies/Replace*PkgHook.java` 共享；在 Stub 内不要再复制同样的类。
> `NotificationManagerStub` 还多一层 `StoreHook`（渠道/分组走 `:black` 存储那一族）。

#### `hook/delegate/` —— 框架对象代理

| 类 | 职责 |
|---|---|
| `InstrumentationDelegate.java` | 代理 `ActivityThread.mInstrumentation`，拦截 `callActivityOnCreate` 等生命周期 |
| `AppInstrumentation.java` | 访客 Application 创建、`newApplication` / `callApplicationOnCreate` 前后的改写；`HookManager` 里 6 个 `IInjectHook` 之一 |
| `ContentProviderDelegate.java` | **只剩静态方法**：`update(Object holder, String auth)`、`init()`、`clearSettingProvider()`、`private clearContentProvider(Object)`；不再继承任何代理基类 |
| `ServiceConnectionStubX.java` | `public final class` + 静态工厂 `createProxy(IServiceConnection, Intent\|ComponentName)` / `getDelegate(IBinder)`；内部 `private static final class Connection extends IServiceConnection.Stub` 是**真实 Binder 子类**，把真实 Service 的 `ComponentName` 换成访客视角。按**参数个数**反射挑 `connected` 重载，`onTransact` 自己解版本差异（2 参 / 3 参 / 4 参三种签名） |
| `ActivityLifecycleDelegate.java` | Activity 生命周期回调分发 |

> 已删除：`ServiceConnectionDelegate.java`（`bindService` 回调包装）。`ServiceConnectionStubX`
> 原先用 `java.lang.reflect.Proxy` 包 `IServiceConnection`；它会被 `writeStrongBinder` 序列化进
> `bindService` 事务并长期被 AMS 持有，属于 §3.3 明令禁止的形态，所以改成真实 `Stub` 子类。
> mirror 里的 `IServiceConnectionBaklava` / `IServiceConnectionO` 同步删除（不再需要按版本挑接口类）。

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
| `proxies/context/providers/ProviderCallBridge.java` | `final class … extends Binder`：**真实 Binder 外壳**，由 `ContentProviderNative.asInterface(...)` 包出真实 `ContentProviderProxy`。走 `onTransact`：`IDENTITY_FIRST_ARG` 里那 16 个事务（`QUERY` / `INSERT` / `DELETE` / `UPDATE` / `BULK_INSERT` / `OPEN_FILE` / `CALL` / `APPLY_BATCH` / `CANONICALIZE` …）先改写身份首参（API 31+ 是 `AttributionSource`，更早是 `String callingPkg`）再重新拼 Parcel 转发；其余事务原样转发。事务号一律从运行期 `IContentProvider` 的 `*_TRANSACTION` 常量反射读，`FALLBACK_CALL_TRANSACTION = IBinder.FIRST_CALL_TRANSACTION + 20 = 21` |
| `proxies/context/providers/SettingsProviderStub.java` | `Settings.Global/System/Secure` 的虚拟读写；静态入口 `public static IInterface wrap(IInterface provider, String hostPackageName)`，内部交给 `ProviderCallBridge.wrap(..., settingsMode=true)` |
| `proxies/context/providers/ContentProviderStub.java` | **纯工具类**：`public static IInterface wrap(IInterface provider, String hostPackageName)` 把真实 provider 交给 `ProviderCallBridge`；`isWrapped(IInterface)` 判重（`asBinder()` 是不是 `ProviderCallBridge`）。签名被 `ActivityManagerStub.getContentProvider` 的 `ContentProviderWrapper` **逐字反射**调用，不能改 |

> 已删除：`proxies/context/providers/VContentProvider.java`（旧的 reflect.Proxy 版虚拟 provider）。
> 迁移前 `ContentProviderStub` / `SettingsProviderStub` 都是 `ClassInvocationStub`，靠
> `invoke` 改参数再转发；现在都由 `ProviderCallBridge` 在 `onTransact` 里做，整条链路没有动态代理对象。

#### `client/utils/MethodParameterUtils.java` —— 参数改写工具

它是现在**唯一**的参数改写设施（旧 `hook/base/` 的 `Replace*MethodHook` 全部改成了
「`MethodParameterUtils.replace*(args)` + `NativeCalls.callQuietly(...)`」的组合）：

| 方法 | 职责 |
|---|---|
| `replaceFirstAppPkg(Object[])` | 换第一个访客包名为宿主包名 |
| `replaceAllAppPkg(Object[])` | 换全部包名参数 |
| `replaceLastUserId(Object[])` | 仅当 `值 == BClient.getUid()` 时替换末尾 userId |
| `replaceBroadcastUserId(Object[])` | 取 `args.length - 1`（两种广播的 `int userId` 都在最后），是 `Integer` 就收敛到 `BUserHandle.getUserId(Process.myUid())` |
| `replaceLastAppPkg(Object[])` / `replaceSequenceAppPkg(Object[], int)` | 换末尾/指定序号包名 |
| `getIndex(Object[], Class)` / `getIndex(Object[], Class, int)` | 按类型定位参数下标 |
| `replaceGuestCallingPackage(Object[])` / `(Method, Object[])` | 换访客调用包名；后者只处理签名里声明为 `String` 的位置 |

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

- `proxies/context/providers/ProviderCallBridge`（`extends Binder`）接管 `IContentProvider` 的事务；
- 把 settings 的 `call` 引回 `SettingsProviderStub` 的虚拟读写（避免宿主缺 `WRITE_SETTINGS` 权限被拒）；
- 入口是静态的 `ContentProviderStub.wrap(IInterface, String)` / `SettingsProviderStub.wrap(IInterface, String)`，
  内部都落到 `ProviderCallBridge.wrap(provider, hostPackageName, settingsMode)`。

**Android 16 坑**：framework 已**没有** `android.content.IContentProvider$Stub`（`Class.forName` 抛
`ClassNotFoundException`）。事务号改读接口自己的 `IContentProvider.CALL_TRANSACTION`（= 21，
即 `FIRST_CALL_TRANSACTION + 20`），取不到时用该值兜底。
`call` 真正走 binder 的签名首参是 `AttributionSource`（5 参）；首参为 String 的 4 参重载不是事务编码。
Android 16 的 `ContentProviderProxy.call` 对 `AttributionSource` 直接 `writeToParcel`、对 `Bundle`
直接 `writeBundle`（**均无 presence 位**），旧版本可能用 `writeTypedObject`（带 presence），所以桥接把
「Parcelable 带不带 presence」和「Bundle 带不带」当两个独立 bit，四种组合各试一次，只有
`dataPosition() == dataSize()` 才接管。同进程桥接是本地 Binder，`Binder.transact()` 直接回调
`onTransact()` 不置 `sIsHandlingBinderTransaction`，故必须读 `AttributionSourceState`（public AIDL 类，
其 `CREATOR` 无校验）再走 `public AttributionSource(AttributionSourceState)` 构造，否则抛
`SecurityException: AttributionSource should be unparceled during a binder transaction...`。
（`AidlParcelCodec` 里有同一个绕法，两条路径行为一致。）

`ContentProviderDelegate` 现在**只有静态方法**（`update` / `init` / `clearSettingProvider`，
外加私有 `clearContentProvider`），不继承任何代理基类；历史的 `injectHook()` 已删除。

### 编译坑与广播 userId 越权

- `UserHandle.getUserId(int)` 是 **@hide**，android.jar 里没有（报错「找不到符号」）。取 user id 一律
  `BUserHandle.getUserId(Process.myUid())`（`box-share/.../server/user/BUserHandle.java:208`）。
- 访客 `sendBroadcastAsUser(..., user 1)` 时真正执行 Binder 调用的是宿主（uid `u0a205`, user 0），
  框架报 `Permission Denial: ... asks to run as user 1 but is calling from uid u0a205; this requires
  INTERACT_ACROSS_USERS_FULL` 且每毫秒刷一条。修法：在 broadcast 相关 hook 的
  `beforeHook` 里、调 `NativeCalls.call*` **之前**调
  `MethodParameterUtils.replaceBroadcastUserId(Object[])`，取 `args.length - 1` 收敛到
  `BUserHandle.getUserId(Process.myUid())`。
  ⚠️ **不要和 `replaceLastUserId(Object[])` 混用**：后者只在「值 == `BClient.getUid()`」时替换。

### `INotificationManager` 两套语义（混起来就崩）

文件 `hook/proxies/notification/NotificationManagerStub.java`（`public final class` + `static register()`，
描述符 `android.app.INotificationManager`，服务名 `notification`），
服务端 `Bcore/src/main/java/xin/micro/blackbox/server/notification/BNotificationManagerService.java`。

| 语义 | 去向 | 做法 |
|---|---|---|
| **渠道/分组读写**（`createNotificationChannels` / `getNotificationChannels` / `getNotificationChannelGroups` / `deleteNotificationChannel` …） | **全部走 `BNotificationManagerService` 自有存储**，绝不落到真实 `NotificationManagerService` | 客户端 Hook 把调用转成 `BNotificationManager.get()` 的 Binder 调用 |
| **toast / zen / policy**（`enqueueToast` / `getImportance` / `areNotificationsEnabled` / `getNotificationPolicy` …） | **留真实服务** | `ReplaceFirstPkgHook`（`replaceFirstAppPkg(args)` + `NativeCalls.callQuietly`）把包名换成宿主包名 |

- **服务端存储的桶 key 是「访客包名」**：`BNotificationManagerService.getPackageUserKey():68` =
  `packageName + "#" + userId`，写入时取调用进程 `ProcessRecord.getPackageName()`。而 AIDL 里的
  `callingPkg` 参数常常是 `Context#getOpPackageName()`，已被 `ContextFixer` 改写成**宿主包名**。所以
  `getNotificationChannels(callingPkg, targetPkg, userId)` **不能直接把 `args[0]` 当桶 key**，
  必须先挑「已安装的访客包名」：`NotificationManagerStub.resolveGuestPackage(Object[])`。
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
| `checkCallerIsSameApp(pkg)` / `checkCallerIsSystemOrSameApp(pkg)` | **能** | `ReplaceFirstPkgHook` 换宿主包名（`isPackagePaused` / `areBubblesAllowed` / `shouldHideSilentStatusIcons` / `setNotificationDelegate` / `canNotifyAsPackage` / `getPackageImportance` / `getAppActiveNotifications` …）；`getBubblePreferenceForPackage(String,int)` 成对改写「包名 + uid」 |
| `checkCallerIsSystem()` / `enforceSystemOrSystemUI()` / `checkCallerIsSystemOrSystemUiOrShell()` | **不能**（只认 system） | `FixedHook` 给**类型正确**的默认值（按 `Method.getReturnType()` 定型，支持 `"EMPTY_COLLECTION"` / `"EMPTY_ARRAY"` 特殊值）：`getActiveNotifications*` / `getHistoricalNotifications*` / `canShowBadge` / `clearData` / `getEnabledNotificationListeners*` / `getZenModeConfig` / `getDefaultZenPolicy` …；`getNumNotificationChannelsForPackage` / `getDeletedChannelCount` / `getBlockedChannelCount` / `onlyHasDefaultChannel` 用 `CountChannelsHook` 实测服务端数量 |
| `enforcePolicyAccess(pkg\|uid, method)`（`NMS16.java:6449/6458`） | **不能**（先看 `MANAGE_NOTIFICATIONS`，再查授权 condition provider） | 勿扰/自动规则整族（`get/setAutomaticZenRule*` / `getAutomaticZenRules` / `setInterruptionFilter` / `setNotificationPolicy` / `setZenMode` …）统一 `FixedHook` 成**空状态** |

**返回值类型必须对得上**：`removeAutomaticZenRules` 返回 boolean，给 null 会在访客侧自动拆箱 NPE；
`getAutomaticZenRuleState` 返回 int；集合类返回 `emptyParceledListSlice()` 而不是 null（客户端普遍直接
`.getList()`）。启动期探测接口（QQ/TIM 成片调用，`hasSentValidMsg` / `areBubblesEnabled` /
`getNotificationHistory` / `getEffectsSuppressor` …）**任何一次未捕获的 `SecurityException` 都会杀掉
访客进程**，必须一并拦成默认值。

> ⚠️ **`hooks` map 的 `put` 是「后注册静默覆盖先注册」**。勿扰整族**不要**再注册
> `ReplaceFirstPkgHook` 的同名项（`setNotificationPolicy` 等 4 个名字重复注册踩过坑）。
> 另有一族参数是 `ComponentName` 而非包名：`ReplaceComponentPkgHook` 换组件包名
> （`isNotificationListenerAccessGranted` 等）；`setNotificationListenerAccessGranted*` /
> `requestBind*` 换完包名仍过不了签名权限、或会改**宿主**状态，直接 `FixedHook(..., null)` 空操作（无返回值语义）。

---

## 硬约束 / 陷阱（速查）

- 新增/改服务一律用 **`public final class XxxStub { public static void register() }`** + 
  `NativeBinderRegistry.register(new Interface(DESCRIPTOR, interfaceClass, hooks[, outParams]))`，
  并在 `hook/binder/NativeBinderInterceptors.registerAll()` 里加一行判据（有版本/ROM 限制的包
  `BuildCompat` / `mirror.*.TYPE`）。**不要**再往 `HookManager.addInjector` 里塞 binder stub。
- 任何写回 `IActivityManagerSingleton` / `ServiceManager.sCache` 的对象**不能是 Java Proxy**（§3.3）；
  现在这些位置装的就是系统原本的对象，框架不再替换它们。
- 改 `ActivityManagerStub` 前先确认方法在 Android 16 是否还留在 `IActivityManager`；迁到
  `IActivityTaskManager` 的那些 Hook 是死代码。
- `getContentProvider` 返回值经 `ContentProviderHolder` 序列化后只剩 binder；settings 虚拟读写只能靠
  `ProviderCallBridge` 接管 `IContentProvider.call`，**不要**假设 Android 16 还有 `IContentProvider$Stub`。
- `CALL_TRANSACTION = IBinder.FIRST_CALL_TRANSACTION + 20 = 21`（从 `IContentProvider.CALL_TRANSACTION`
  读取，取不到用 21 兜底）。
- 通知渠道/分组**只走 `BNotificationManagerService`**；桶 key 是访客包名 `packageName+"#"+userId`，
  `callingPkg` 已被 `ContextFixer` 改成宿主，必须 `resolveGuestPackage(Object[])`。
- system 守卫 / policy 守卫用 `FixedHook` / `TruncatedHook` 且**返回类型要精确**；注意 `hooks.put` 的覆盖语义。
- **`void` 返回的截断型 hook 必须覆写 `returnsNullResult()` 返回 true**，否则 `dispatch` 会判成
  「不拦截」→ 原样转发（hook 静默失效）。见 [03-hook-framework.md](./03-hook-framework.md) §3.4。
- 带 `out` / `inout` 参数的方法要给 `Interface` 传第 4 个参数方向表（`DIR_IN/DIR_OUT/DIR_INOUT`），
  否则解码错位、整条 hook 静默退化。目前实际用到方向表的是四个 stub：
  `am/ActivityManagerStub`（`getMemoryInfo` / `getMyMemoryState`）、`vm/WindowSessionStub`、
  `wallpaper/WallpaperManagerStub`、`location/LocationManagerStub`（`sendExtraCommand` 的 `inout`）。
- 「改参数后问真实服务」用 `MethodParameterUtils.replace*(args)` + `NativeCalls.callQuietly(SERVICE, METHOD, args)`；
  直接改 `args` **不会**影响 native 的转发（转发送的是调用方的原始 Parcel）。
- 取 userId 用 `BUserHandle.getUserId(Process.myUid())`；广播用 `replaceBroadcastUserId(Object[])`，
  别用 `replaceLastUserId(Object[])`。
- 注册期异常必须自己吞（`catch (Throwable)`），一个服务登记失败不该让后面几十个一起失去 hook。

---

## 相关文件

- 通用 Hook 机制与两条硬规则：[03-hook-framework.md](./03-hook-framework.md)
- native 拦截机制与登记写法：[../30-native/10-binder-interception.md](../30-native/10-binder-interception.md)
- 跨层硬约束汇总：[50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md)
- 占位组件：[05-stub-components.md](./05-stub-components.md)
- 共享层 `BUserHandle` / `BEnvironmentX`：[07-share-layer.md](./07-share-layer.md)
- 既有设计文档（旧体系，仅存档）：[doc/Hooks_AboutBinder.md](../../doc/Hooks_AboutBinder.md)、[doc/proxyX-readme.md](../../doc/proxyX-readme.md)
- 知识库：[AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) §3.5「服务 hook 现状」、§5.5「已废弃实现」
