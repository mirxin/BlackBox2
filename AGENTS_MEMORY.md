# PROJECT_AI.md — BlackBox 项目速查（给 AI / 新会话）

> 目的：把本项目的结构、机制、历史踩坑写在这里，后续任务**先读本文件**，不要重新满仓库 grep 探索。
> 维护约定：每次修复完一个系统级/框架级问题，更新「§6 核心已知问题」「§9 已知风险」并在「§13 变更记录」追加一条。
> 本文件中的行号以 2026-10-24 工作区状态为准（HEAD `1222b8b 0.7.84 feat ProviderCallBridge`）。

---

## 1. 项目是什么

Android **应用虚拟化/多开框架**（VirtualApp 风格，自研），宿主包名 `xin.micro.blackboxa64`。
宿主进程里通过 hook 系统服务 + 替换 `Instrumentation`/`ClassLoader`/`IBinder` 等，把访客 APK
（如 `cn.kuwo.player`、酷我音乐）以「无安装」方式跑在宿主进程/子进程里。

- 语言：Java（少量 Kotlin），native 部分为 C++（LSPlant / syscall hook / vmpreload）。
- 不支持 32 位，`abiFilters = ['arm64-v8a']`。
- 重要：这是**已经深度定制**的代码库，不要照搬 VirtualApp 原版结构。

## 2. 目录与模块

```
app/                 宿主 App（UI、应用列表、设置、插件管理），applicationId=xin.micro.blackboxa64
Bcore/               核心库（namespace xin.micro.blackbox）
  src/               BlackBoxCore（入口）、server/（服务端：进程管理、包管理、BActivityManager…）
  box-client/        客户端 hook 主体：hook/（框架）、hook/proxies/（各系统服务代理）、
                     hook/delegate/、hook/fixer/、provider/、env/、plugins/
  box-share/         BEnvironment、实体类、server 共享接口、utils（ProcessCore、BuildCompat…）
  box-native/        native 封装（LSPlant、jni/hide/fake_build.cpp、syscall hook 等）
  android-mirror/    对 android.* 隐藏 API 的反射镜像（mirror.xxx + RefClass/RefMethod/Singleton）
  lib-lsplant/       LSPlant 依赖封装
examplePlugin/      插件示例
boxdebug/           调试辅助
doc/                设计文档（Hooks_About.md、Hooks_AboutBinder.md、proxyX-readme.md、plugin_ai.md）
logs/               开发者手动抓的日志（kuwo.log = 本次崩溃现场，art.txt 等）
.tmp/               临时查资料目录（见 §11，勿提交）
TODO                全局待办
```

## 3. 构建 / 协作约束

- `build.gradle`（根）：AGP `9.2.1`，`compileSdkVersion=37`、`targetSdkVersion=34`、`minSdk=23`、
  `buildToolsVersion=37.0.0`，`options.release = 21`（Java 21）。
- `Bcore/build.gradle`：`buildFeatures { aidl true; buildConfig true; prefab true }`。
- 依赖：`org.lsposed.hiddenapibypass`（`BlackBoxCore.java:146-148` 调
  `HiddenApiBypass.addHiddenApiExemptions("")`，因此**隐藏 API 反射基本可用**）。
- **AGENTS.md 硬约束：只交付代码，不要编译、不要运行、不要跑测试**；日志由开发者手动编译运行后发回。
  所以「验证」= 静态检查（括号/引用/签名/编码），不要 `./gradlew`。
- 根目录 `binst.sh` / `brun.sh` / `crun.sh` 是开发者本地脚本（安装/启动/清理），默认不要动。

## 4. 进程模型与初始化

- 进程：宿主主进程 + `宿主包名:p0`、`:p1`…（`ProcessType.BAppClient`，访客运行处）+ `:black`（服务端）。
- `ProcessCore.getInstance().isVirtualProcess()` 区分是否访客进程；`ProcessCore.getInstance().getHostPackageName()` 取宿主包名。
- **Hook 只在 `BAppClient` 分支初始化**：`Bcore/src/main/java/xin/micro/blackbox/BlackBoxCore.java:187`
  → `HookManager.get().init()` → `HookManager.injectAll()`（`hook/HookManager.java:288`）。
- `injectAll()` 对每个 `IInjectHook` 先 `isBadEnv()`（true 表示环境不兼容），仍会调用 `injectHook()`
  （日志里的 `VA-HookManager: checkEnv: XxxStub is bad env` 属正常噪音，见 §11）。

## 5. Hook 框架（最常改的地方）

`Bcore/box-client/src/main/java/xin/micro/blackbox/client/hook/`

| 类 | 作用 |
|---|---|
| `IInjectHook` | `injectHook()` / `isBadEnv()` |
| `HookManager` | 收集所有 Injector，`injectAll()`；另有插件事件派发 |
| `ClassInvocationStub` | **Java 层代理**基类：`injectHook()`(:74) 流程 `getWho()` → `createProxyInvocation(mBase)`(:89) → `PluginEvent.ON_PREPARE_PROXY` → `inject(mBase, proxy)` → `onBindMethod()`；`invoke()`(:145) 按 `method.getName()` 找 `MethodHook`，未命中/未启用 → `method.invoke(mBase,args)` |
| `MethodHook` | `getMethodName()`（**默认 null，必须覆写或走带 name 的 addMethodHook**）、`hook(who,method,args)`、`beforeHook`（非 null 短路）、`afterHook`、`isEnable()` |
| `ProxyMethod` / `ProxyMethods` / `ScanClass` / `ResultStaticMethodProxy` | 注解式 hook（老写法，新代码优先用显式 `addMethodHook`） |
| `BinderInvocationStub` | **legacy binder 代理**：反射包 `IBinder`/`IInterface` 的 `java.lang.reflect.Proxy`；`replaceSystemService(name)` 写 `ServiceManager.sCache`；`getMarshallingBinder()` = `new BinderProxy(baseBinder, proxy)`；⚠️ `queryLocalInterface()` 返回 reflect.Proxy（见 §6） |
| `BinderProxy` | 自实现的 `Binder` 外壳：`queryLocalInterface` 在 `local != null` 时返回 local，`onTransact` 直接转发 base（不跑 hook） |
| `BinderInvocationStubX` | 较新的 binder 级代理：拦截 `transact`(SmartBinderHandler) 按 code→方法名 hook；`getMarshallingBinder()`(:419) 用 `new BinderProxy(proxyBinder, null)` 规避 reflect.Proxy 泄露 |
| `BinderMethodHook` | binder 级 hook：`beforeHook(Object[] args)` / `afterHook(Object result[,Method])` |
| `InvocationBridgeBinder` | **新增**（§7）：给系统 AIDL 接口用的真实 `Stub$Proxy` 桥接 Binder |
| `delegate/` | `InstrumentationDelegate`、`AppInstrumentation`（AMS/ATMS/PMS 交换）、`ContentProviderDelegate`、`ServiceConnectionStubX`、`ActivityLifecycleDelegate` |
| `fixer/` | `ContextFixer`（attribution source、包名、Base 重定向）、`ActivityFixer` |
| `proxies/` | 每个系统服务一个目录（`am`、`pm`、`context`、`app`、`telephony`…），`ActivityManagerStub`/`ActivityTaskManagerStub` 都在 `proxies/am/` |

系统服务入口示例：
- `ActivityManagerStub`（`proxies/am/ActivityManagerStub.java`）：`getWho()` = `Singleton.get.call(ActivityManagerOreo.IActivityManagerSingleton.get())`，
  `inject()` = `Singleton.mInstance.set(iActivityManager, proxy)`。
- `ActivityTaskManagerStub`（`proxies/am/ActivityTaskManagerStub.java`）：`getWho()` = `IActivityTaskManager.Stub.asInterface.call(ServiceManager.getService.call("activity_task"))`，
  `inject()` = `replaceSystemService("activity_task")`。
- mirror 包在 `Bcore/android-mirror/src/main/java/mirror/android/...`；用法 `RefObject`、`Singleton.get.call(obj)`、`RefStaticMethod`。

## 6. 核心已知问题：reflect.Proxy + ART CheckJNI（必读）

### 现象

```
JNI DETECTED ERROR IN APPLICATION: the return type of CallIntMethodV does not match
int android.app.IActivityManager.getLaunchedFromUid(android.os.IBinder)
    in call to CallIntMethodV
    from int com.ola.star.codez.jni.X.r(java.lang.String, int)
```

之后必跟 `Runtime aborting...` → 进程 SIGABRT / SIGSEGV（第二段栈常在 `libvmpreload.so` `box::io::hooked_execve`）。

### 根因（ART 固有行为）

`java.lang.reflect.Proxy` 生成类的 ArtMethod：
- `dex_method_index` 来自**接口**所在 dex（framework）；
- 但 `ClassLinker::CreateProxyClass` 把代理类的 `SetDexCache()` 设为 **`java.lang.reflect.Proxy` 自己的 dex cache**（core-oj）；
- `ArtMethod::GetShorty()` → `GetDexCache()->GetDexFile()->GetMethodShorty(dex_method_index)`，**不 unwrap proxy** → 索引到无关方法 → shorty 首字符不是 `I` → `CheckMethodAndSig` 在**调用进入 Java 之前** abort；
- 而 abort 文案里的 `PrettyMethod()` 会 `GetInterfaceMethodIfProxy()` 解包，所以打印出**正确**的 `int getLaunchedFromUid(...)`，日志看起来自相矛盾。

源码依据：`.tmp/aosp/check_jni.cc`（`CheckMethodAndSig`）、`.tmp/aosp/class_linker16.cc`（`CreateProxyClass` / `CreateProxyMethod`）、`.tmp/aosp/art_method-inl16.h`、`.tmp/aosp/art_method16.cc`。

### 结论（硬规则）

1. **绝不要把 `java.lang.reflect.Proxy` 形式的接口对象交给 native/JNI 调用方**：包括写进
   `IActivityManagerSingleton`、`ServiceManager.sCache`、`queryLocalInterface()` 的返回值，
   或当作 AIDL 接口参数/字段跨进程/跨 JNI 传递（其 `asBinder()` 是真 binder，但对象本身是 Proxy 壳）。
2. 系统 AIDL 接口的正确代理方式：给 native/系统一个**dex 定义的真实类**——
   `Xxx$Stub.asInterface(new Binder(...))`（或 `new Xxx$Stub.Proxy(binder)`），hook 在自建 Binder 的 `onTransact` 里做。
3. 只有「纯 Java 调用方、且不会被 native 反射调用」的路径才可用 Java Proxy。
4. 判定同类问题：日志出现 `the return type of CallXxxMethodV does not match`；换服务即换 `Xxx`。

### 修复模板（本次落地）

- `InvocationBridgeBinder extends Binder`（`hook/InvocationBridgeBinder.java`）：
  构造 `(IBinder target, ClassInvocationStub stub, Object base)`；按 `TRANSACTION_*` 建 code→方法名表；
  `onTransact` 命中已注册 Hook 且 `hook.isEnable()` 才本地 `enforceInterface` + 解码参数 + 调
  `stub.invoke(null, method, args)` + `reply.writeNoException()` + 按声明返回类型回写；否则
  `data.setDataPosition(0)` 原样 `target.transact(...)`；解码长度不匹配/异常一律退化为转发（只丢 hook 不崩）。
- 接口侧：`ActivityManagerStub.createProxyInvocation()` 覆写 → `Class.forName("android.app.IActivityManager$Stub")
  .getMethod("asInterface", IBinder.class).invoke(null, bridge)`，失败回退 `super`（旧 Proxy）。
- `ClassInvocationStub` 增加 `createProxyInvocation(Object base)` 工厂（:53）与 `getMethodHookFor(String)`（:60）。

## 7. 编解码约定（写桥接/hook 时踩过）

- AIDL `writeTypedObject` = presence `int`(0/1) + `writeToParcel`；`writeTypedList` 同理逐项。
  `Parcel.writeBundle` 是**长度前缀**（null → `writeInt(-1)`），与 typed-object 不同。桥接里对 Bundle 两种编码都试。
- `Parcel.writeInterfaceToken`/`enforceInterface` 是 native（写 token 字符串）；只 `readString()` 会 4 字节错位
  （`BinderInvocationStubX.parseParamsFromParcel` 历史遗留 bug，本次未改）。
- 返回值回写按**方法声明类型**，不是运行时类型：`void` 不写；boolean/int/long/float/double 直写；
  String→`writeString`；IBinder→`writeStrongBinder`；`IInterface`→`writeStrongBinder(asBinder())`；
  `List<String>`→`writeStringList`，其它 List→`writeTypedList`；Parcelable（`Intent`/`ComponentName`/
  `ContentProviderHolder`/`ParceledListSlice`）→presence+`writeToParcel`；其余 `writeValue`。
- 参数解码须按**声明参数类型**，接口类型走 `$Stub.asInterface(readStrongBinder())`。

## 8. 系统服务 hook 现状 / 死代码

- `IActivityManager`（AIDL，Android 16 见 `.tmp/aosp/IActivityManager16.aidl`）里真实存在：
  `getContentProvider/startService/stopService/bindService/bindServiceInstance/unbindService/broadcastIntent(-WithFeature)/
  registerReceiver(-WithFeature)/unregisterReceiver/getIntentSender(-WithFeature)/sendIntentSender/peekService/publishService/
  getRunningAppProcesses/getTasks/getServices/getCurrentUser/isUserRunning/grantUriPermission/finishActivity/getHistoricalProcessExitReasons/…`
  以及 `getLaunchedFromUid`（**本项目没有也不需要 hook 它**：访客与宿主同 uid，系统返回值就是 `Process.myUid()`）。
- `startActivities/getCallingPackage/getCallingActivity/activityResumed/activityDestroyed/setTaskDescription/
  shouldUpRecreateTask/startNextMatchingActivity/getPackageForToken` 等在 Android 16 属
  **`IActivityTaskManager`**，`ActivityManagerStub` 里这些 CommonStub Hook 是死代码。
- `getContentProvider` 返回值会被 `ContentProviderHolder` 序列化：Java wrapper Proxy 在 Parcel 里只剩底层 binder，
  因此新增 `ProviderCallBridge`（`proxies/context/providers/ProviderCallBridge.java`）只接管
  `IContentProvider.call` 事务，把 settings 的 `call` 回到 `SettingsProviderStub` 的虚拟读写；
  `SettingsProviderStub.invoke` 的 `asBinder` 分支已改为 `ProviderCallBridge.wrap(mBase.asBinder(), this)`。
  **Android 16 的 framework 已没有 `android.content.IContentProvider$Stub`**（`Class.forName` 抛
  `ClassNotFoundException`，旧实现因此永远退化为 raw binder）；事务号改读接口自己的
  `IContentProvider.CALL_TRANSACTION`（=21，即 `IBinder.FIRST_CALL_TRANSACTION + 20`），取不到时用该值兜底。
  `call` 真正走 binder 的签名首参是 `AttributionSource`（5 参：AttributionSource, method, arg,
  packageName, Bundle），首参为 String 的 4 参重载不是事务编码。Android 16 的
  `ContentProviderProxy.call` 对 AttributionSource 直接 `writeToParcel`、对 Bundle 直接 `writeBundle`
  （均无 presence 位），返回值也按 `writeBundle` 写；旧版本若用 writeTypedObject 则带 presence 位，
  桥接里两种编码都试且必须恰好读完（`dataSize`）才接管。
  **坑**：同进程桥接是本地 Binder，`Binder.transact()` 直接回调 `onTransact()` 不置
  `sIsHandlingBinderTransaction`，所以 `AttributionSource$1.createFromParcel` 必然抛
  `SecurityException: AttributionSource should be unparceled during a binder transaction for proper verification.`。
  正确解法是读 `AttributionSourceState`（public AIDL 类，其 `CREATOR` 无该校验）再走
  `public AttributionSource(AttributionSourceState)` 构造；uid/包名随后由 `replaceAttributionSource` 改写。
  其它 provider 的包名/attribution 由 `ContextFixer.fixAttributionSource`（Context 侧）负责，`ContentProviderStub` 的改写视为冗余。
- `ContentProviderDelegate.injectHook()` 目前被注释掉（`// contentProviderDelegate.injectHook();`）。

## 9. 已知风险 / TODO

1. **`ActivityTaskManagerStub` 仍走 legacy `BinderInvocationStub`**：`queryLocalInterface()` 返回 reflect.Proxy，
   同样会被 native 调用触发 CheckJNI abort（潜在下一崩）。若 libostar 等 SDK 调 ATMS 方法，需按 §6 迁移。
2. `BinderInvocationStubX.parseParamsFromParcel` 用 `data.readString()` 跳过接口描述符（4 字节错位），
   其解析只在部分 hook 用到，属旧 bug，未修。
3. `cn.kuwo.player:service` 的 `libp2p.so` SIGABRT（TP2P native）是**独立原生崩溃**，无 Java 帧，未处理；
   需要该库符号/tombstone 才能定位。
4. 本次改动**未编译验证**（AGENTS.md 约束），提交前由开发者构建。
5. `MethodHook.getMethodName()` 默认 `null`，带 name 的 hook 必须走 `addMethodHook(String, MethodHook)` 或覆写，否则永远命中不到。
6. `syscall` 模块的 hook 安装策略（见 §13 2026-10-31，两轮调整后的最终版）：静态号只有
   `__NR_mprotect` 或已注册的 `SvcObserver` 才装；**运行期号未知（-1）的站点一律装**——应用常把
   syscall 内联封装，号要到运行期看 x8 才知道，跳过它们会漏覆盖。因此应用 so 里被 patch 的站点可能
   上百处（实测某游戏两个 so 共 164 处），补丁时机必须严格等到库“linker 可见”（`is_library_linked`），
   且 Dobby 安装走 `patch_lock.h` 串行化。crc 模块注册恢复时，要确认注册发生在应用 so 加载之前。
7. 若 libanort.so 那次 SIGSEGV 仍复现，下一步取 tombstone 里的 `/proc/self/maps`，与 `libanort.so`
   的 ELF 段表对照，确认 `0x7623xxxxxx` 那段匿名 r-xp 是否就是该库的自解密区（`/proc/self/maps`
   里没有对应文件的那段代码）。
8. 插件 so（`/virtual/cache/<plugin>/…`）现在按**目录**排除，不再被 syscall 扫描。若将来新增框架自有
   库目录（例如新的插件缓存路径），要同步加进 `syscall/maps_util.cpp::is_framework_owned_directory`，
   否则会重复出现 "has no readable executable mapping, skip" 刷屏。

## 10. 无害日志噪音（别当 bug 查）

- `VA-HookManager: checkEnv: XxxStub is bad env`、`VA-ClassInvocationStub: getWho() returned null, skip injectHook`
- `Attempt to remove non-JNI local reference`、`ashmem: Pinning is deprecated`
- `CursorWindow: Failed to read row …`（访客自身 SQLite 查询越界）
- `avc: denied …`（SELinux 对 guest 的正常限制，`permissive=0` 也常见）
- `FileNotFoundException: /system/build.prop EACCES`、`ClassNotFoundException: com.huawei.android.launcher` 等厂商适配探测
- `JSONException: End of input…` / `Value {} of type JSONObject cannot be converted…`（访客 App 自身容错，未崩）

## 11. 参考资料位置（本机）

- 本次崩溃日志：`logs/kuwo.log`（第 1332 行起是 JNI abort 现场）
- AOSP 源码树（Android 12 S，含 art/frameworks/base）：`/media/micro/WorkSpace/rec`
  - `rec/art/runtime/jni/check_jni.cc`
  - `rec/frameworks/base/core/java/android/app/IActivityManager.aidl`
  - `rec/frameworks/base/core/java/android/os/Parcel.java`
- 另一套参考框架（VirtualApp 风格，com.fun.vbox）：`/media/micro/WorkSpace/VirtualBox`
- `.tmp/aosp/`：`check_jni.cc`、`check_jni16.cc`、`class_linker16.cc`、`art_method-inl16.h`、`art_method16.cc`、
  `proxy.cc`、`IActivityManager16.aidl`（Android 16 取自 android.googlesource.com）
- `.tmp/guest/`：酷我安装包（加固壳，**不含 libostar.so**，运行时释放，无法静态取）
- `.tmp/bt_kuwo.txt`：2026-10-20 同一 App 的 tombstone（qm-thread 卡在 libostar `recvfrom`）
- ⚠️ `.tmp/status.md` 属另一个 dsh-mobile 项目，与本仓库无关，**不要读**
- 文档：`doc/Hooks_About.md`、`doc/Hooks_AboutBinder.md`、`doc/proxyX-readme.md`、`doc/plugin_ai.md`

环境备注：本机无 adb 设备；`web_fetch`/`web_search` 常因网络策略失败（`non-public IP`），
但 `curl` 可直接访问 `android.googlesource.com`（`?format=TEXT` 返回 base64，需 `base64 -d`）。

## 12. 新增 / 修改一个系统服务 hook 的标准步骤

1. 确认目标方法在**当前 AIDL** 里存在（先查 `.tmp/aosp/IActivityManager16.aidl` 或 AOSP 的 `.aidl`），
   注意 Android 12→16 有大量方法从 `IActivityManager` 迁到 `IActivityTaskManager`。
2. 选路径：
   - 纯 Java 调用、不涉 native → `ClassInvocationStub`；在 `onBindMethod()` 里 `addMethodHook(new XxxHook())`
     （`MethodHook.getMethodName()` 必须返回 AIDL 方法名，或用 `addMethodHook("name", hook)`）。
   - 系统 AIDL 接口且会被 native / 系统进程调用 → **禁止 Java Proxy**，用 §6 的 `InvocationBridgeBinder` 模式。
   - binder 事务级、只需改参数（不需要返回 Java 对象）→ `BinderInvocationStubX` + `BinderMethodHook`。
3. 参数解码按「声明参数类型」，返回写回按「声明返回类型」（§7）。
4. 兜底原则：解码失败/类型不认识 → 原样转发，只丢 hook，不要抛异常给访客。
5. 自检：括号平衡、import、`MethodHook.getMethodName` 命名、Hook 内不要再次调用同一被 hook 方法（避免递归）。

## 13. 变更记录

### 2026-10-24 修复 `getLaunchedFromUid` JNI abort（已提交 `1222b8b` 0.7.84 feat ProviderCallBridge）

- 新增 `Bcore/box-client/src/main/java/xin/micro/blackbox/client/hook/InvocationBridgeBinder.java`
- 新增 `Bcore/box-client/src/main/java/xin/micro/blackbox/client/hook/proxies/context/providers/ProviderCallBridge.java`
- 改 `hook/ClassInvocationStub.java`（`createProxyInvocation` 工厂 :53、`getMethodHookFor` :60、`injectHook` :89 调用点）
- 改 `hook/proxies/am/ActivityManagerStub.java`（覆写 `createProxyInvocation`，暴露真实 `IActivityManager$Stub$Proxy`）
- 改 `hook/proxies/context/providers/SettingsProviderStub.java`（`asBinder` → `ProviderCallBridge.wrap`）
- 结果：上述 5 个文件已随 `1222b8b 0.7.84` 提交。当前 `git status` 仅剩他人后续改动
  `M .../hook/proxies/notification/NotificationManagerStub.java` 与本文件 `?? PROJECT_AI.md`。
- 尚未看到开发者回归日志；若仍出现 abort，按 §6 排查，重点确认是否变成 `IActivityTaskManager` 的方法（见 §9.1）。

### 2026-10-24 修复 Android 16 启动崩溃 + `IContentProvider$Stub` 缺失（工作区改动，待构建回归）

日志：`com.eltavine.duckdetector` 启动即崩 `SecurityException: Package com.eltavine.duckdetector
is not owned by uid 10205`（`INotificationManager.canBePromoted` → `checkCallerIsSameApp`），
同时伴随 `VA-ProviderCallBridge: ClassNotFoundException: android.content.IContentProvider$Stub`。

- `hook/proxies/notification/NotificationManagerStub.java`：`onBindMethod()` 增加
  `addMethodHook(new ReplaceCallingPkgMethodHook("canBePromoted"))`，把访客包名换成宿主包名
  （`ReplaceCallingPkgMethodHook` → `MethodParameterUtils.replaceFirstAppPkg`）后再调系统服务。
  该文件已在提交 `a131ded 0.7.85` 中提交。
- `hook/proxies/context/providers/ProviderCallBridge.java`：不再依赖 `IContentProvider$Stub`；
  事务号优先读 `IContentProvider.CALL_TRANSACTION`，退化到旧 `$Stub.TRANSACTION_call`，最后兜底
  `IBinder.FIRST_CALL_TRANSACTION + 20`。`callMethod()` 改为优先选首参非 String 的 5 参
  `call(AttributionSource, String, String, String, Bundle)`。`onTransact()` 把「Parcelable 是否
  带 presence 位」和「Bundle 是否带 presence 位」当作两个独立的 bit，四种组合各解析一次，
  只有恰好读完（`dataPosition()==dataSize()`）才接管；返回按 Bundle 的风格
  `writeBundle`/presence+`writeToParcel`；否则整体退回 raw binder 转发。Parcelable 一律通过
  公开的 `Parcelable.Creator` 接口反射 `createFromParcel`（匿名 Creator 实现类不可访问）。
- 验证依据（本机 adb 设备 3b06d9d6，Android 16/API 36）：`android.jar` 无 `IContentProvider`；
  设备 `framework.jar`（`.tmp/fw16.jar`，5 个 classes*.dex）里只有 `Landroid/content/IContentProvider;`，
  没有 `$Stub`；`dexdump` 显示 `CALL_TRANSACTION=21`，`ContentProviderProxy.call` 事务写
  AttributionSource 直写 + 三个 String + `writeBundle`，返回 `readBundle()`。
- 本改动同样**未编译验证**。

### 2026-10-31 排查 vapp Termux `ls /` 偶发 SIGSEGV（工作区改动，待回归）

现象：Termux 访客里反复执行 `ls /`，预期恒为 `ls cannot open directory '/': Permission denied`，
但偶尔 SIGSEGV。

- `/` 本身不会命中 `map_with_config` 的任何分支，`apply_redirect` 原样返回，因此不是“根路径被改写”。
- 根因链（最可疑）：`syscall/maps_util.cpp` 用 `fopen/fgets/fclose` 读 `/proc/self/maps`，bionic
  `fclose` 走 hidden `__close`，绕过 `hide` 的 `close` hook，`g_streams[fd]` 留下 stale `MapsStream`；
  随后 `execve` 在 **vfork 子进程**里用 libc `close(fd)` 关闭 exec 用的 fd，fd 号复用时触发
  `hooked_close → release_stream → delete`，在共享地址空间里释放父 shell 的堆对象，造成堆损坏和偶发崩溃。
- 修复：`io/syscall_util.{h,cpp}` 新增 `sys_close`/`sys_read`（raw `syscall`）；`io/exec_util.cpp`
  三处 `close`、`io/hooks_exec.cpp` 的 shim/包名路径 `read/close` 全部改 raw syscall；
  `hooked_execve` 的 final_env 预留从 6 改为 8（6 个 `BOX_*` + LD_LIBRARY_PATH/LD_PRELOAD）；
  `syscall/syscall_hook.cpp` 的 `hooked_mprotect` 在 trampoline 为 null 时改走 raw `mprotect` syscall，
  不再空指针调用。
- 未改 `PathRedirect.java`（映射语义未变）。**未编译验证**；若仍复现，需 tombstone/logcat，
  重点看 `Scudo`、`libvmpreload.so` 的 `hooked_close`/`hooked_mprotect` 帧。

### 2026-10-31 优化 syscall 模块：libanort.so 加载期 SIGSEGV（工作区改动，待回归）

日志：`xin.micro.blackboxa64:p0`（guest `com.ChillyRoom.DungeonShooter`）启动约 0.3s 后 SIGSEGV：
`fault addr 0x7623830600 (write)`、`esr 0x9200004f`（DFSC=0b001111，permission fault：页已映射但不可写）；
栈为 `art::jni::SmallLrtAllocator::Allocate + LocalReferenceTable::Initialize + art::Thread::Init +
Runtime::AttachCurrentThread` ← `CheckJII::AttachCurrentThread` ← `libanort.so`（#08~#20），
即 libanort 自建线程在 Attach JNI 时写 LocalReferenceTable 失败。

时序：`android_dlopen_ext(libanogs.so / libanort.so)` 的调用者落在**匿名可执行映射**
（`caller 0x762382fb68 perm=r-xp path=<anonymous>`，与崩溃地址同属 0x7623 段）→ 旧逻辑把扫描交给
后台 worker → worker 每 2ms 轮询 maps，**执行段一出现就立刻 patch**（libanogs 55 处、libanort 109 处
svc 站点）→ 0.2s 后崩溃。

判定（未 100% 证实，但三条都是确定性缺陷）：
1. 默认配置下（crc 模块注册在 `preload.cpp:75` 被注释），应用 so 里那 164 处静态号未知（-1）的站点
   在当前没有任何消费者，单看收益为零。
2. 在 dlopen 尚未返回、段还在被 linker 写的时候就 `DobbyInstrument`（非原子的 16 字节改写），
   等于和加载器并发改同一页；so 若自带完整性校验/自解密（调用者在匿名可执行页本身就是迹象），
   补丁会让它解密或校验出错误内容。
3. `for_each_maps_entry` 走 `fopen/fgets/fclose`，会踩 hide 的 maps 流表（见上一条记录）。

改动（`Bcore/box-native/src/main/jni/syscall/`），最终形态：
- 新增 `patch_lock.h`：`patch_mutex()` / `PatchGuard`，把所有 `DobbyInstrument` 串行化
  （`syscall_hook.cpp::hook_syscall_site`、`loader_watch.cpp::instrument_return_site` / `instrument_entry`）。
  Dobby 共用全局执行内存池与页表改写，加载线程和后台线程并发调用会撕裂内部状态。
- `syscall_hook.cpp::hook_syscall_site`：静态号 >= 0 时只有 `__NR_mprotect` 或已注册观察者才装；
  **`-1` 一律装**（初版曾按“无消费者”跳过，已回退：应用会把 syscall 内联封装，号要到运行期看 x8
  才知道，跳过就漏覆盖了）。代价是默认配置下应用 so 仍会有上百处补丁，所以时机判据必须更严。
- `loader_watch.cpp`：删除 `scan_mapped_library_fast`（“映射一出现就 patch”）与 `module_exec_mapped`；
  新增 `scan_library_when_linked()`，就绪判据为 `exec_ranges.cpp::is_library_linked()`（一次
  `dl_iterate_phdr`，需要 linker 锁，返回即加载已结束），最多轮询 2500×2ms，超时才 `LOGW`；
  `suspended()` 期间不重试。后台 worker 从“每 2ms 空转轮询队列”改成 `std::condition_variable`
  等待（`g_scan_queue_cv`），队列空时不再唤醒；线程创建失败会回滚 `g_scan_worker_started`。
- `exec_ranges.{h,cpp}`：新增 `bool is_library_linked(const std::string &path)`（不读 maps、不打日志，
  可每 2ms 轮询）；`collect_loaded_library_ranges` 保持 2 参数签名与原 basename/ maps 兜底逻辑。
- `maps_util.cpp`：`for_each_maps_entry` 改 raw `SYS_openat/SYS_read/SYS_close` + 跨 read 边界半行累积
  （4KB chunk、`PATH_MAX+128` 行缓冲、超长行整行丢弃、EINTR 重试），不再碰 stdio；顺带修掉上一条记录里
  maps_util 这处遗留的 `fopen` 用法。
- `maps_util.cpp`：新增 `is_framework_owned_directory()`，按目录排除 `/virtual/cache/`（插件：
  kirito / boxdebug）、`/virtual/system/`、`/files/.shim/`，在 `is_app_so_path` 与 `is_worth_scanning`
  各调用一次。修复“插件 so 被当成访客 so 扫描”的刷屏：
  `syscall scan: .../virtual/cache/kirito/lib/arm64-v8a/libexample.so has no readable executable mapping, skip`。
  按目录而不是文件名排除——插件名由用户自定，可能与访客 so 重名。
- `BinarySyscallFinder.cpp` 改名为 `BinarySyscallFinder.c`（`CMakeLists.txt` 的 `BOX_SYSCALL_SOURCES`
  同步改成 `.c`）。svc 解码本身就是纯 C（`static inline` 位运算 + 裸内存读），用 C 编译更贴近硬件语义；
  C++ 的 `reinterpret_cast` 改 C 强转，`dump_instructions_enabled()` 里的函数内 static lambda 改成
  `static _Atomic int` 缓存（C 没有线程安全的函数内静态初始化）。头文件已带 `extern "C"` 保护，
  C++ 调用方（`syscall_scan.cpp`）不受影响。**今后 syscall 模块新增纯位运算/裸内存代码优先用 .c。**
- 以上**未编译验证**，等开发者构建后复现回归。


