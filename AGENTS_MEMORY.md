# BlackBox 项目速查（给 AI / 新会话）

> 目的：把本项目的结构、机制、历史踩坑写在这里，后续任务**先读本文件**，不要重新满仓库 grep 探索。
> 维护约定：每次修复完一个系统级/框架级问题，更新「§6 核心已知问题」「§9 已知风险」并在「§13 变更记录」追加一条。
> 本文件中的行号以 2026-10-24 工作区状态为准（HEAD `1222b8b 0.7.84 feat ProviderCallBridge`）。

建议每超过600行时就将记忆中的非信息性记忆(如曾经某个已解决任务的实现过程等压缩为知识或清理掉)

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
6. `syscall` 模块的安装策略（见 §13 2026-10-31 第四轮，**当前版本**）：**默认全量安装**——
   扫描到的每一个 svc 站点都装 DobbyInstrument，不按号过滤（-1 也装）。要不要处理某个号推迟到
   运行期：`on_syscall_instruction` 用 `is_syscall_intercepted(x8)` 查 512 位消费者位图，没登记就
   立刻返回、relay 继续执行原指令。登记来源只有 `register_svc_observer()` 与
   `__NR_mprotect`（安装时无条件登记）。因此**不要**在 `hook_syscall_site` 里重新加号过滤：
   已扫描过的 so 不会重新扫描（按文件去重），漏装等于永久漏覆盖。补丁时机仍必须等库“linker
    可见”（`is_library_linked`），Dobby 安装仍走 `patch_lock.h` 串行化。Virtual Android preload
    现在也会枚举并扫描已加载且 linker 可见的应用 so；后续加载仍由 dlopen 返回点处理。
7. 若 libanort.so 那次 SIGSEGV 仍复现，下一步取 tombstone 里的 `/proc/self/maps`，与 `libanort.so`
   的 ELF 段表对照，确认 `0x7623xxxxxx` 那段匿名 r-xp 是否就是该库的自解密区（`/proc/self/maps`
   里没有对应文件的那段代码）；同时用 `BOX_VM_SYSCALL_SKIP_UNKNOWN_SITES=1` 做 A/B（见风险 10）。
8. 插件 so（`/virtual/cache/<plugin>/…`）现在按**目录**排除，不再被 syscall 扫描。若将来新增框架自有
   库目录（例如新的插件缓存路径），要同步加进 `syscall/maps_util.cpp::is_framework_owned_directory`，
   否则会重复出现 "has no readable executable mapping, skip" 刷屏。
9. **libc `mprotect` 不再无条件 hook**（见 §13 第三轮）。默认配置下日志应只有
   `installed N hook(s) (loader entry=1 mprotect=deferred)`。要真的用 exec-mem 监听，必须
   `BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK=1` 或 `box_vm_set_all_executive_mem_syscall_hook(true)`，
   由 `syscall_scan` 的 `ExecMemHookInstaller` 回调补装（现在指向
   `hooks/mprotect.cpp::install_mprotect_hook()`）。**不要把它改回无条件调用**：DobbyHook(mprotect) 在一次运行里能成功、下一次就以地址 0 调 mprotect 崩在
   `DobbyCodePatch+208`（主进程 29524 的 tombstone 就是这个），而默认配置下这个 hook 没有任何消费者。
10. 若 libanort.so 的 LRT permission fault 在第三轮之后仍复现，用
   `BOX_VM_SYSCALL_SKIP_UNKNOWN_SITES=1` 做 A/B：日志里会出现
   `unknown static syscall number, diagnostic mode`，可确认是不是 -1 站点的补丁引起的。
11. **全量安装的代价**：应用 so 里被 patch 的站点从“静态可解的少数 + -1”变成全部（某游戏
   两个 so 共 164 处 → 现在还是 164 处，但之前会跳过其中静态可解且无人消费的部分）。每个被
   插桩的 svc 执行都会额外走一次 Dobby relay（保存/恢复整组寄存器）+ 一条位图查询；对高频
   syscall 的热路径有可测的开销，若出现卡顿优先怀疑这里。降级手段只有
   `BOX_VM_SYSCALL_SKIP_UNKNOWN_SITES=1`（只跳过 -1，不能只装部分号）。
12. `syscall/svc_dispatch.{h,cpp}`、`syscall/hooks/{hooks,mprotect,open}.cpp` 都是**新增文件**，
   `CMakeLists.txt` 的 `BOX_SYSCALL_SOURCES` 已同步；本仓库源文件是显式列举的，新增 .cpp 必须
   记得改 CMake（否则链接期 undefined）。
13. **open 打印是有上限的**（`BOX_VM_LOG_OPEN`：不设=前 200 次，`0`=关，`all`=不限量，其它整数=前
   N 次）。它走 svc 级观察者（`__NR_openat` / `__NR_openat2`），只在**调用前**打印，拿不到返回值，
   因此最终失败的打开也会打一行。不要改成 hook libc `open`：那会影响 bionic 的命名空间解析，
   并且与 io 模块的路径重定向打架。路径用 `process_vm_readv` 自读，非法指针只会 `EFAULT`，
   不会把进程带崩。
14. Virtual Android preload 期间，已映射但尚未进入 `dl_iterate_phdr` 的应用 so 会被启动枚举跳过，
  依赖后续 loader 返回回调扫描；保持 `is_library_linked()` 判据，不要直接按 maps 的可执行段 patch。
15. **hook 里的栈预算按几百 KB 算**：访客任意线程都可能进 hook（Kotlin 协程 worker、Binder
   线程、`Runtime.exec` 的 vfork 子进程直接复用调用线程栈），`io/hooks_exec.cpp` 曾经因为在
   函数里声明 ≈90 KB 定长数组，在 `DefaultDispatcher-worker` 上撞 guard page 崩
   `SEGV_ACCERR`（见 §13 2026-10-31）。新写 hook 时：大缓冲放 `.bss`（配原子单飞标志；注意
   vfork 子进程与父进程共享地址空间，不能用会把父线程一起卡死的锁），或者用
   `char (&x)[N] = g_scratch.x;` 这种引用数组别名保持 `sizeof` 语义。
   目前 `apply_redirect_into`（`redirect.cpp`）与 `normalize_path_in_place`（`io_util.h`）
   仍各占约 12 KB / 4 KB 栈，且被所有 io hook 共用，暂未改。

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

### 2026-10-31 box-client 结构整理（未编译，改动已在工作区）

范围：`Bcore/box-client/src/main/java/xin/micro/blackbox/client`。目标只是去样板/去死代码，
**没有改动任何 hook 语义**。82 个文件，+255 / −664 行。

死代码清理：
- 删除 `hook/ProxyMethod.java`、`hook/ProxyMethods.java`、`hook/ScanClass.java`、
  `hook/ResultStaticMethodProxy.java`。注解式 hook 机制全仓库零使用（grep 只命中定义自身）。
- `hook/ClassInvocationStub.java` 由 167 → 120 行：删 `initAnnotation(Class)`、`injectHook()`
  里遍历 `getDeclaredClasses()`/`@ScanClass` 的两段块、`private boolean onlyProxy` 与
  `void onlyProxy(boolean)`（注释写着“没用”），并清掉 `android.text.TextUtils` import。
  现在 `injectHook()` 就是 `inject(mBase, mProxyInvocation); onBindMethod();`。
- `AppWidgetManagerStub`（24 处）与 `ShortcutManagerStub`（4 处）
  `new ResultStaticMethodProxy(...)` → `new ResultStaticMethodHook(...)`（`hook/base` 里的等价类）。

`isBadEnv` 收敛：
- `hook/IInjectHook.java` 的 `boolean isBadEnv();` 改为 `default boolean isBadEnv() { return false; }`。
  安全性依据：`HookManager.injectAll()` 两条分支都调 `injectHook()`，isBadEnv 只影响日志。
- 批量删除 67 个文件里的 `public boolean isBadEnv() { return false; }` 覆写（含 `@Override`）。
  保留 5 个有真逻辑的：`hook/delegate/AppInstrumentation.java`、`hook/proxies/app/HCallbackStub.java`、
  `hook/proxies/display/DisplayManagerStub.java`、`hook/proxies/libcore/OsStub.java`、
  `hook/proxies/vibrator/VibratorStub.java`。
- `hook/HookManager.injectAll()` 去掉重复的双分支，改为先 `injectHook()` 再按 `isBadEnv()` 打日志。

binder 基础设施：
- `hook/BinderInvocationStub.replaceSystemService(String)` 改为委托
  `replaceSystemService(String, IBinder)`（原来两处各自 `ServiceManager.sCache.get().put(...)`），
  顺手删掉不再需要的 `java.util.Map` import。proxies/ 下 60+ 处调用点无需改动。

IPC 管理器：
- `managers/BJobManager.java` 改为 `extends BlackManager<IBJobManagerService>`，删掉自写的
  `private IBJobManagerService getService()` 字段/方法（原来只判 `isBinderAlive()`，没有
  `pingBinder()`、没有 `linkToDeath` 清缓存、无法配合 `ServicesMain.invalidate`）。每个方法
  先取 `service`，为 null 直接返回默认值，避免 NPE。
- `stub/ClientServiceManager.java` **包声明从 `xin.micro.blackbox.client` 改为
  `xin.micro.blackbox.client.stub`**（与文件所在目录、与 `stub/StubService.java` 对齐）；
  `onDestroy/onConfigurationChanged/onLowMemory/onTrimMemory` 四个同模板方法收敛到私有
  `interface ServiceAction` + `forEachService(action)`（不用 `java.util.function.*`，
  遵循 §13 2026-10-31 那条 desugaring 约束），单条异常仍只 `printStackTrace()` 不影响其它服务。
  字段补 `final`；`stopService` 的空实现保留（整段注释逻辑没删，避免丢历史意图）。
- `stub/ClientJobServiceManager.java` **包声明从 `xin.micro.blackbox.server` 改为
  `xin.micro.blackbox.client.stub`**；`onConfigurationChanged/onLowMemory/onTrimMemory` 收敛到
  `interface JobServiceAction` + `forEachJobService(action)`（原来裸调、没有 try/catch，
  一个 JobService 抛异常会中断整轮）。`onDestroy()` 原来整段被注释，现在写成带注释说明的空实现。
  `getJobService()` 补 `record == null` 判空（服务端 job 已被取消时 `queryJobRecord` 返回 null，
  原代码下一行 `record.mJobService` 直接 NPE）；`onStartJob/onStopJob` 也补了 `jobService == null` 保护。
- 连带改 import：`stub/StubService.java`（删旧 import，同包不需 import）、
  `stub/StubJobService.java`（删 `xin.micro.blackbox.server.ClientJobServiceManager`）、
  `BClient.java:74` 新增 `import xin.micro.blackbox.client.stub.ClientServiceManager;`。

参数工具：
- `utils/MethodParameterUtils` 新增两个重载：
  `String replaceGuestCallingPackage(Object[] args)` 与
  `String replaceGuestCallingPackage(Method method, Object[] args)`（method 非 null 时只处理签名里
  声明为 `String` 的位置）。用于替换掉原先的两份私有实现：
  `hook/proxies/am/CommonStub.java`（带 Method 版本）与
  `hook/proxies/net/ConnectivityManagerStub.java`（不带 Method 版本）。
  `CommonStub` 两处调用点、`ConnectivityManagerStub.invoke` 改为调工具类；`ConnectivityManagerStub`
  顺带删掉不再使用的 `BClient` import。

校验：改动文件去注释/去字符串后 `{}`/`()` 全平衡，无新增未引用 import
（唯一报出的 `FingerprintManagerStub` 的 `android.content.Context` 是 HEAD 既有问题，与本次无关）。
**没有编译过**，回归请开发者本地构建；重点观察 `StubService`/`StubJobService` 生命周期回调与
`BJobManager` 的 binder 死亡重连。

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

### 2026-10-31 syscall 模块第三轮：mprotect hook 改为按需安装（工作区改动，待回归）

上一轮（就绪判据改成 `is_library_linked` + 插件目录排除）回归结果：插件 so 刷屏消失，但
**两份日志各崩一次**，且 libanort 的崩溃与首轮几乎一模一样。

崩溃 A（主进程 `xin.micro.blackboxa64`，pid 29524，**新崩溃**）：`dlopen` / `android_dlopen_ext`
观察点装好之后、装 mprotect 时直接死，日志里没有 `installed hook for mprotect`，也没有汇总行：
`SIGSEGV/SIGV_MAPERR fault addr 0x35`，`esr 0x92000046`（translation fault，写），栈为
`libc mprotect+8` ← `libdobby DobbyCodePatch+208` ← `InterceptRouting::Active/Commit` ← `DobbyHook+512`
← `box::hook::install_hook_raw` ← `install_hook_slot<...>` ← `install_raw_syscall_hook` ← `preload_init`；
寄存器 `x0=0 x1=0x1000 x2=5`，即 `mprotect(NULL, 0x1000, PROT_READ|PROT_EXEC)`。
同一个 `DobbyHook(mprotect)` 在 guest 进程里能成功，说明这是**和首次使用 Dobby 的先后顺序/页状态
有关的不确定性**，不是稳定的参数问题。

崩溃 B（guest `:p0`，pid 29551）：mprotect 装成功，libanogs(55 处) / libanort 109 处站点全部在
`finished loading (linker visible)` 之后才 patch（libanort 实际只 instrument 了 1 处 -1 站点），
**210ms 后仍然**是同一个 `SmallLrtAllocator::Allocate` 写 `0x7623830600` 的 permission fault
（`esr 0x9200004f`），与首轮 216ms 的时序几乎一致。即“等 linker 可见再 patch”这条假设被推翻。

本轮判定：两次崩溃唯一的共同嫌疑是 **libc `mprotect` 被 Dobby inline hook**。
- hook 之后进程里每一次 mprotect 都改道到 trampoline；ART 正是用 mprotect 调整 LRT / GC / JIT 页属性，
  而崩溃地址 `0x7623xxxxxx` 是匿名 mmap 区（不是 malloc 的 `b400…` 区），正是 ART 给小 LRT 分配
  chunk 的地址空间，`x11=0x7623830600`（+0x200）就是 `SmallLrtAllocator` 正在填的第一个表项。
- 默认配置下这个 hook **没有任何消费者**（`hooked_mprotect` 里 `scan_before_exec_grant` 第一句就是
  `is_all_executive_mem_syscall_hook_enabled()` 判假直接返回），收益为 0。

改动（`Bcore/box-native/src/main/jni/syscall/`）：
- `syscall_hook.cpp`：新增 `install_mprotect_hook_locked()`（调用方持 `g_install_mutex`），安装前用
  `query_memory_range(target, 4, &state)` 要求目标**是** `fully_mapped && all_executable` 的代码页，
  否则 `LOGW(... is not executable code, skip hooking)` 直接放弃（DobbyCodePatch 里页基址算出 0 的路径
  就是这么来的）；安装动作包 `PatchGuard`。新增 `ensure_mprotect_hook()`（加锁 + 幂等）。
- `install_raw_syscall_hook()`：先 `set_exec_mem_hook_installer(&ensure_mprotect_hook)`（即使本次已装过
  也登记，保证运行期能补装），然后**只有** `is_all_executive_mem_syscall_hook_enabled()` 为真时才装
  mprotect hook；汇总日志改成 `mprotect=%s`（`"1"` / `"deferred"`）。
- `syscall_scan.{h,cpp}`：新增 `using ExecMemHookInstaller = int (*)();` + `set_exec_mem_hook_installer()`，
  `set_all_executive_mem_syscall_hook(true)` 在置位之后调用已登记的回调补装 hook（syscall_scan 不反向
  依赖 syscall_hook）。
- `syscall_hook.cpp::hook_syscall_site`：新增补丁窗口校验——`DobbyInstrument` 会改写/重定位
  `kInstrumentPatchSize`(16) 字节，这 16 字节必须落在同一个可执行映射里，否则跳过（避免补丁跨页写到
  数据页/空洞）。
- 新增诊断开关 `BOX_VM_SYSCALL_SKIP_UNKNOWN_SITES=1`（默认关闭，**不改变**“-1 站点一律装”的策略）：
  打开后只跳过静态号解不出的站点，用于 A/B 定位 libanort 那唯一一处 `0x7230f70dcc` 的补丁是否元凶。
- 以上**未编译验证**，等开发者构建后回归：预期默认配置日志为
  `installed 2 hook(s) (loader entry=1 mprotect=deferred)`，两份崩溃都应消失；如需 exec-mem 监听，
  显式设置 `BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK=1`。

### 2026-10-31 syscall 模块第四轮：全量安装 + 运行期按号分派（工作区改动，待构建回归）

用户要求（原话要点）：“默认就支持拦截所有 syscall，包括 -1 这样的动态 syscall；然后 onSyscall 时再根据
使用需要用到此 hook 来决定 return/执行逻辑”。即把“装不装”的取舍从安装期搬到运行期。

改动（`Bcore/box-native/src/main/jni/syscall/`）：
- **新增 `svc_dispatch.{h,cpp}`**（`CMakeLists.txt:BOX_SYSCALL_SOURCES` 已同步）：拥有
  - 512 位消费者位图 `std::atomic<uint64_t> g_intercepted_syscalls[8]`（value-initialize 成 0，
    `std::atomic` 的默认构造不写值，必须用 `{}`）；
  - `mark_syscall_intercepted()` / `is_syscall_intercepted()`（读侧 acquire 加载 + 位与）；
  - `SvcObserver`、`kMaxSvcObservers`、观察者表（`g_svc_observers` + release/acquire 计数）、
    `register_svc_observer()`、`dispatch_svc_observers()`。
  - 分层：`svc_dispatch` 不依赖其它 syscall 源文件（只 include `dobby.h` + `log.h`），
    `syscall_hook.cpp` 单向依赖它。
- `syscall_hook.cpp::hook_syscall_site`：**删掉全部静态号过滤**（原先是“只有 `__NR_mprotect` 或已注册
  观察者才装，-1 才一律装”），现在每个站点都 `DobbyInstrument`；保留 `g_hooked_sites` 去重、16 字节补丁
  窗口校验、`PatchGuard` 串行化。`svc_observer_wanted()` 随之删除。
- `syscall_hook.cpp::on_syscall_instruction`：变成唯一决策点 —— 读 `x8` → `is_syscall_intercepted(nr)`，
  假则直接 `return`（relay 继续执行原指令），真才走 mprotect 扫描 / `dispatch_svc_observers`。
- `install_raw_syscall_hook()`：新增 `mark_syscall_intercepted(__NR_mprotect)`（226 永远算“已登记”，
  因为 exec-mem 监听可能运行期才打开；实际扫描与否仍由 `is_all_executive_mem_syscall_hook_enabled()`
  决定）。
- `register_svc_observer()`：注册成功（以及幂等命中）时 `mark_syscall_intercepted(nr)`，因此
  **对已经扫描过的 so 立刻生效**，不需要重新扫描。
- `syscall_hook.h`：安装策略注释改为“默认全覆盖”，观察者类型/注册接口改由 `svc_dispatch.h` 提供
  （`#include "svc_dispatch.h"`，`crc/crc_filehook.cpp` 的 `box::syscall_hook::register_svc_observer`
  用法不变）。
- 保留 `BOX_VM_SYSCALL_SKIP_UNKNOWN_SITES=1`（只跳过 -1 站点，诊断用）与上一轮的 mprotect 按需安装。

代价 / 注意：
- 应用 so 里**所有** svc 站点都被 patch（不再跳过静态可解且无人消费的号）。每个被插桩的 svc 多一次
  Dobby relay（保存/恢复整组寄存器）+ 一条位图查询；高频 syscall 热路径会有可测开销。
- 同前：补丁必须等 `is_library_linked()`（linker 可见），否则 libanort 那类自我保护的库可能在
  dlopen 返回前就被改写。
- 以上**未编译验证**。回归时关注：①默认配置日志 `installed 2 hook(s) (loader entry=1 mprotect=deferred)`；
  ②libanort 的 LRT permission fault 是否复现；③全量插桩后的性能/稳定性。

### 2026-10-31 syscall 模块第五轮：抽出 `syscall/hooks/`，mprotect 语义下沉 + 新增 open 打印（工作区改动，待构建回归）

用户要求（原话）：“将当前的 mprotect hook（转 r*-p -> r-xp 且符合条件就扫描 syscall 的代码）实现到
`syscall/hooks/mprotect.cpp`，以降低耦合、让 syscall 主目录明确目的；然后增加一个
`syscall/hooks/open.cpp` 打印打开的文件”。

改动（`Bcore/box-native/src/main/jni/syscall/`）：
- **新增 `hooks/` 子目录**（`CMakeLists.txt:BOX_SYSCALL_SOURCES` 同步了 `hooks/hooks.cpp`、
  `hooks/mprotect.cpp`、`hooks/open.cpp`，分层注释加一行 `hooks/`）。分工：
  - `hooks/hooks.h`：目录契约 + `install_hooks()` / `install_mprotect_hook()` /
    `mprotect_hook_installed()` / `on_mprotect_syscall()` / `install_open_log()` 声明。
  - `hooks/hooks.cpp`：唯一装配点 `install_hooks()` —— `mark_syscall_intercepted(__NR_mprotect)`、
    `set_exec_mem_hook_installer(&install_mprotect_hook)`、监听已开则装 mprotect、装 open 打印。
  - `hooks/mprotect.cpp`：从 `syscall_hook.cpp` 整体搬来的 `scan_before_exec_grant()` /
    `hooked_mprotect()` / `install_mprotect_hook()`（原 `install_mprotect_hook_locked()`，改用本文件
    的 `std::mutex g_mprotect_mutex` 而不是 `g_install_mutex`）/ `on_mprotect_syscall()`，以及
    `observe_syscall_site()` 与 `ScopedFlag`。条件不变：prot 带 `PROT_EXEC`、区间已映射但非全可执行、
    全可读，且 `is_all_executive_mem_syscall_hook_enabled()` 为真才扫。
  - `hooks/open.cpp`：登记 `__NR_openat` / `__NR_openat2`（有 `__NR_open` 的平台再登记它）的 svc
    观察者，打印 `open: openat at 0x...: dirfd=... flags=0x... "path"`。打印上限 `BOX_VM_LOG_OPEN`
    （默认 200、`0` 关、`all` 不限量），路径用 `syscall(SYS_process_vm_readv, getpid(), ...)` 自读，
    非法指针只会 EFAULT；`thread_local g_in_open_log` 防递归。
- `syscall_hook.cpp` 精简为“编排”：
  - 删除 `observe_syscall_site` / `scan_before_exec_grant` / `hooked_mprotect` 及其状态
    （`g_in_mprotect_scan`、`MprotectFunction`、`g_mprotect`）、`ScopedFlag`、
    `install_mprotect_hook_locked()`、`ensure_mprotect_hook()`；
  - `on_syscall_instruction` 的 226 分支改为 `hooks::on_mprotect_syscall(address, context)`；
  - `install_raw_syscall_hook()` 开头改为 `hooks::install_hooks()`，总结日志用
    `hooks::mprotect_hook_installed()`；
  - include 去掉 `../hook/hook_slot.h` / `<dlfcn.h>` / `<sys/mman.h>` / `<unistd.h>` / `<cstdio>`，
    加 `hooks/hooks.h`。
- `syscall_hook.h`：顶部注释把运行期语义指向 `syscall/hooks/`，层级说明改为
  “安装策略 + 编排（loader_watch / syscall_scan / svc_dispatch / hooks 各司其职）”。

注意：
- 新增了 3 个 .cpp，CMake 必须同步（已同步）；本仓库源文件是显式列举。
- `svc_dispatch` 的 `kMaxSvcObservers = 8`，open 现在占 2 个（openat / openat2），crc 启用后还会占 1 个。
- 以上**未编译验证**。回归时关注：①默认日志 `installed N hook(s) (loader entry=1 mprotect=deferred)`
  且出现 `open: file open logging enabled (limit=200...)`；②`open: openat ...` 行是否可读、是否
  在 200 行后停止；③`BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK=1` 时 mprotect 是否仍按需装。

### 2026-10-31 syscall 模块第六轮：注释清理 + 扁平化合并（19 → 10 个文件）（工作区改动，待构建回归）

目标：清理注释、同逻辑扁平化、精简代码、减少文件，**保留** `BinarySyscallFinder.*` 与
`hooks/*` 的注册式解耦模式；新增 `syscall/logic.md`（mermaid 四张最简流程图）。

新结构（`Bcore/box-native/src/main/jni/syscall/`，10 个文件）：
- `BinarySyscallFinder.cpp/.h`：原 `.c` 迁 C++（C11 atomics → `std::atomic`）。回调签名加了
  `void *userdata`（`SvcCallback`），删掉旧的 `findSyscalls`/`has_code`/`_Thread_local` 中转。
- `syscall_scan.cpp/.h`：**合并** `maps_util` + `exec_ranges` + `syscall_scan` + `patch_lock`。
  机制层：maps 解析、路径判定、`ExecRange`、svc 扫描、`PatchGuard`、exec-mem 监听开关。
  `crc/crc_image.cpp`、`crc/crc_snapshot.cpp` 的 include 已从 `syscall/maps_util.h` 改为
  `syscall/syscall_scan.h`（符号名未变：`for_each_maps_entry`/`MapsEntry`/`basename_of`/
  `strip_deleted_suffix`）。
- `syscall_hook.cpp/.h`：**合并** `svc_dispatch` + `loader_watch` + `syscall_hook`。策略层：
  512 位消费者位图、观察者表、svc 站点全量插桩、dlopen/android_dlopen_ext 入口 + 返回点监听、
  后台扫描线程、preload 入口。`register_svc_observer` 对外仍是 `bool`（表满返回 false）。
  内部 `suspended()` 已下沉到匿名 namespace（不再对外暴露）。
- `hooks/hooks.{h,cpp}`、`hooks/mprotect.cpp`、`hooks/open.cpp` 结构不变，只改 include：
  `../svc_dispatch.h` → `../syscall_hook.h`，`mprotect.cpp` 去掉 `../maps_util.h` / `../patch_lock.h`。
- `syscall/logic.md`：启动安装 / 一次 dlopen / 一次 svc 命中 / mprotect 转 +X 四张流程图。
- `CMakeLists.txt` 的 `BOX_SYSCALL_SOURCES` 改为 6 个 `.cpp`（原 10 个源文件 → 6 个）。
- 删除：`BinarySyscallFinder.c`、`maps_util.{h,cpp}`、`exec_ranges.{h,cpp}`、`loader_watch.{h,cpp}`、
  `svc_dispatch.{h,cpp}`、`patch_lock.h`。
- 遗留引用清理：`crc/crc_filehook.cpp` 注释、`crc/README.md` 两处 `loader_watch` 提法。

注意：
- 以上**未编译验证**（按协作约定由开发者手动编译）。已用 host clang 对 6 个 `.cpp` 做过
  `-fsyntax-only`（stub `android/log.h` + `-DTARGET_ARCH_ARM64 -D__aarch64__`）全部通过，
  但**不能替代真机编译**。
- 行为等价点：扫描去重（`g_scanned_files` 只在成功解析出可执行区间后标记）、返回点补丁失败
  转 deferred/后台队列、匿名可执行 caller 走后台队列、`kInstrumentPatchSize=16` 跨页校验等
  全部保持原样。
- 回归关注：①`syscall hook: instrumented dlopen at ...` 与 `installed N hook(s) (loader entry=1 ...)`；
  ②应用 so 加载后 `syscall scan: <path> has N syscall instruction(s)`；③open 打印行；
  ④crc 模块 raw svc 层（`openat` 观察者）仍能命中。

### 2026-10-31 syscall 模块第七轮：扫描与插桩健壮性加固（工作区改动，待构建回归）

目标（用户要求）：扫描范围必须处于可执行段且权限 x；页权限操作不能出问题；尽量不因
`DobbyInstrument` 崩溃。

改动：
- `BinarySyscallFinder` 不再读进程内存：新增 `SvcCodeBuffer{insns,count,base}`，
  接口改为 `search_syscall_buffer(buffer, first, end, path, callback, userdata)`。
  调用方先把指令安全拷进缓冲区，回调拿真实地址 `base + index*4`。删掉
  `search_memory_syscall`（直接解引用目标内存）。
- `syscall_scan` 新增：`read_self_memory()`（raw `process_vm_readv`，部分成功语义；
  不用 libc 版本是因为 `crc/crc_memread.cpp` hook 了它）、`page_size_bytes()`、
  `is_syscall_instruction()`、`prepare_code_page_for_patch()`（找包含页的 VMA，要求
  页完整、可读可执行；用 `syscall(__NR_mprotect, ...)` 预演加写并恢复原权限）。
- `scan_memory_range()` 改为 fail-closed + 新增 `require_executable` 参数（默认 true）：
  `query_memory_range` 失败或区间有空洞/不可读/（要求时）不可执行 → 一个站点都不扫；
  内部按 64KB 分块 `process_vm_readv` 后再扫，`kScanLookBehind=64` 字节供跨块 x8 回溯。
  `hooks/mprotect.cpp` 的 `scan_before_exec_grant` 传 `false`（那时代码页还没 +x）。
- `collect_exec_elf_ranges` 增加 `load_bias + p_vaddr / p_memsz` 的回绕检查。
- `syscall_hook.cpp` 新增统一安装入口 `instrument_with_checks(target, handler, what)`：
  对齐 → 16 字节窗口在同一 r-x 映射内 → 页可写预演（thread_local 页缓存，成功失败都缓存，
  `reset_patch_page_cache()` 在每次扫描前清空）→ `PatchGuard` + `DobbyInstrument` →
  前后各 `read_self_memory` 4 字节对比，静默失败则撤销登记。svc 站点、loader 返回点、
  dlopen/android_dlopen_ext 入口三条路径全部改走它。
- 去重登记表合并为 `g_instrumented`（原来三处各自维护）；`hook_syscall_site` 安装前再查
  `is_syscall_instruction`；`caller_address` 的 `[sp-8]` 兜底改为 `read_self_memory`。
- 顺带删掉未使用的 `#include <unordered_map>`。

注意：
- 仍未编译（按协作约定）。已用 host clang 对 6 个 `.cpp` 做 `-fsyntax-only`
  （stub `android/log.h` + `-DTARGET_ARCH_ARM64 -D__aarch64__` + Dobby include）全部通过。
- 剩余固有风险（已尽力收敛，无法完全消除）：准备与 `DobbyInstrument` 之间是微秒级窗口，
  期间目标页若被别的线程 `mprotect(PROT_NONE)` / `dlclose`，仍可能崩；彻底解决需要
  stop-the-world 或 seccomp 级协调，不在本次范围。

### 2026-10-31 syscall 模块第八轮：扫描 Virtual Android preload 时已加载的应用 so（工作区改动，待构建回归）

现象：`on_syscall_instruction` 没有命中日志。根因是 Virtual Android 分支只记录已加载应用 so，
源码还明确标记 preload 扫描未实现；只有监听安装后的 dlopen 返回点会触发扫描，初始化前已加载的库漏装。

改动：
- `record_virtual_application_libraries()` 接收 `SyscallSiteVisitor`，先枚举 maps 中的应用 so，逐个确认
  `is_library_linked()` 后复用 `scan_loaded_library()` 扫描并插桩；保留后续 dlopen 扫描路径。
- `preload_init()` 在 Virtual Android 分支重置 patch 页缓存后调用该扫描；未 linker 可见的映射跳过，
  不因单看 maps 就和 linker 并发 patch。
- 未编译、未运行、未测试（按 AGENTS.md 约定）；编辑器诊断与声明/调用点静态检查通过，待开发者构建回归。

### 2026-10-31 syscall 模块第九轮：四段式诊断日志（工作区改动，待构建回归）

目的：`on_syscall_instruction` 里的 `LOGW("syscall hook: call at %p ", address)` 从未出现，
需要在不改逻辑的前提下把“扫到库 → 扫到 svc 站点 → 站点装上 Dobby → 运行期命中”四段
分别打出来。**只加日志，行为不变。**

- `syscall_hook.cpp`：新增 `diag_enabled()`（`BOX_VM_SYSCALL_DIAG=1` 时逐条打）与
  `g_sites_seen/installed/skipped/svc_hits` 计数，`log_scan_totals(reason)` 汇总一行；
  站点级前 64 条、命中级前 32 条常开，其余只在 diag 下打。
- `scan_after_load` / `scan_worker_main` / `preload_init` 三处入口都打“扫前扫后站点数差”：
  库扫到了但新增站点为 0 会明确告警 `scanned but found NO svc #0 site`。
- `syscall_scan.cpp`：`scan_loaded_library` 打候选数量与前 8 个候选；`collect_loaded_library_ranges`
  打解析来源（linker PT_LOAD / maps 兜底）与可执行段数；`scan_library_exec_ranges` 打前 4 段地址；
  `scan_memory_range` 打每段 chunk 数 / 成功读取块数 / 读到的字节数 / 命中的站点数。
- 排查提示：扫描层日志前缀是 `syscall scan:`，不要只用 `grep "syscall hook"` 过滤，
  用 `adb logcat -s VmCore | grep -E 'syscall (hook|scan)'`。
- **本模块只插桩应用 SO**：`libc.so` 等系统库被 `is_system_library_path()` 排除，
  应用调用 `openat()/read()` 走的是 libc 内部的 `svc`，永远不会命中；只有应用 so 里
  自己内联的 `svc #0` 才会触发。这条已在 `install_raw_syscall_hook` 启动日志里写明。
- 未编译、未运行、未测试（按 AGENTS.md 约定），待开发者构建回归。

### 2026-10-31 syscall 模块第十轮：根因 —— `g_visitor` 从未被赋值（工作区改动，待构建回归）

第八/九轮之后拿到真机日志，`svc sites seen=0` 且 worker 在 `became linker-visible after 2 ms`
之后直接汇总。代码检索确认：`syscall_hook.cpp` 里 `std::atomic<SyscallSiteVisitor> g_visitor{nullptr}`
**全仓库没有任何地方 store 过**（`git log -S "g_visitor.store"` 为空，历史一直如此）。
后果：`scan_after_load()` 与 `scan_library_when_linked()` 两条 dlopen 扫描路径都取到 nullptr
并静默 `return`，所以只有 `preload_init` 里显式传 `hook_syscall_site` 的那一次会扫，
而且“扫描成功但 0 站点”和“根本没扫”在日志上无法区分。

改动：
- `install_raw_syscall_hook()` 在安装锁内、装加载入口观察点**之前**执行
  `g_visitor.store(hook_syscall_site, std::memory_order_release)`，并打
  `[diag] scan visitor registered; dlopen-triggered scans are enabled`。必须先登记再装钩子，
  否则 dlopen 返回点可能在登记前就触发。
- `scan_library_when_linked()` 的 nullptr 分支由静默 `return 0` 改为 LOGW
  （返回 0 会被上层误判为“库已扫过”）。
- `scan_loaded_library()` 拆开 `visitor == nullptr` 与 `!is_worth_scanning()` 两个静默分支，
  后者打 LOGD `filtered out (not an application SO)`。
- `scan_worker_main()` 扫描前记 `sites_before`，扫到库但站点数没涨时 LOGW
  `scanned but found NO svc #0 site`（与 `scan_after_load` 一致）。
- 未编译、未运行、未测试（按 AGENTS.md 约定）。

### 2026-10-31 syscall 模块第十一轮：清理诊断日志（工作区改动，待构建回归）

真机回归通过（`call at` 已出现，1 个站点装上并命中 nr=215/222/226）。按“收束”要求清理：

- 删除第九轮加入的全部 `[diag]` 日志与计数（`g_sites_seen/installed/skipped/svc_hits`、
  `log_scan_totals()`、`diag_enabled()`、`kSite*LogLimit`），`on_syscall_instruction` 恢复为
  原来的快路径（**不再每命中一条 syscall 打一行 LOGW**，那条 `call at` 是排障用的临时日志）。
- 删除 `scan_after_load` / `scan_worker_main` / `preload_init` 里的站点数对比与逐段进度日志；
  worker 只在超时（库一直没进 dl_iterate_phdr）和真正扫到库时各打一行。
- `syscall_scan.cpp` 的 `scan_memory_range`、`scan_loaded_library`、`collect_loaded_library_ranges`
  恢复原样；只保留两处失败路径告警（“请求没有匹配到应用 SO”“没有可读可执行区间”）。
- **保留的功能修复**：`install_raw_syscall_hook()` 开头的
  `g_visitor.store(hook_syscall_site, std::memory_order_release)`（必须在装加载入口观察点之前），
  以及 `scan_library_when_linked()` 的 visitor 为空告警。
- 同步更新 `syscall_hook.h` 顶部注释与 `logic.md` 流程图（Java 进程分支现在会扫描已加载 so）。
- 未编译、未运行、未测试（按 AGENTS.md 约定）。

### 2026-10-31 syscall 模块第十二轮：只保留错误/异常告警日志（工作区改动，待构建回归）

按“把非错误/异常警告的日志删掉”清理 `Bcore/box-native/src/main/jni/syscall/` 的正常路径日志：
`syscall_hook.cpp`、`syscall_scan.cpp`、`hooks/mprotect.cpp` 里所有 LOGI / LOGD 全部删除，
只保留 LOGE 与真正的异常 LOGW（Dobby 安装失败、区间不可读不可执行、visitor 未注册、
worker 超时未进 dl_iterate_phdr、请求无匹配 so、caller 不可执行/落在 [stack] 等）。

随之删除的仅服务于日志的中间量：`hook_syscall_site()` 的 `origin` 参数改为 `/*source*/`
未命名、`record_pending_load()` 的 `caller_perm` 与 `static std::atomic<int> caller_logs`、
`scan_loaded_library()` 里 `scan_library_exec_ranges` 的返回值、`preload_init()` 的 `found`、
`hooks/mprotect.cpp` `scan_before_exec_grant()` 的 `found`；`hooks/mprotect.cpp` 的
`observe_syscall_site()` 变成空实现（参数按 `/*name*/` 未命名）。

未动（属于功能输出而非诊断日志）：`hooks/open.cpp` 的 `BOX_VM_LOG_OPEN` 文件打开打印
（LOGI，环境变量限流）、`BinarySyscallFinder.cpp` 的 `SVC DUMP`（仅 `BOX_SVC_DUMP=1` 时触发）。

副作用：启动后不再打印 `installed N hook(s)`、`svc observer #k registered`、
`Virtual Android Application`、`instrumented dlopen` 等流程日志，模块正常时**完全静默**；
排障时若需要这些信息，可看 `git show d89ec25:Bcore/box-native/src/main/jni/syscall/syscall_hook.cpp`。
- 未编译、未运行、未测试（按 AGENTS.md 约定）。

### 2026-10-31 io `execve` 栈溢出 + 广播 userId 越权（工作区改动，待构建回归）

日志来自 `com.eltavine.duckdetector`（DuckDetector，检测虚拟化/root 的应用）在 BlackBox 里的运行，
两个互不相关的故障：

**A. `libvmpreload.so!box::io::hooked_execve + 28` SIGSEGV（SEGV_ACCERR，write）**

- 线程 comm 是 `DefaultDispatch`（Kotlin 协程 `DefaultDispatcher-worker-N` 被 `TASK_COMM_LEN`
  截断 15 字符，仓库里没有这个线程名）。访客在协程里 `Runtime.exec` 做 su/root 探测，
  bionic 的 vfork 子进程**直接复用调用线程的栈**。
- 帧大小 `x29 − sp = 0x7e7afb5cd0 − 0x7e7afa02a0 = 0x15a30 = 88,624 B`，与 `hooked_execve`
  里 22 个定长局部数组（PATH_MAX 级 ×10 + 8192/4096 级 ×4 + 指针表）合计 ≈90 KB 完全吻合；
  故障地址 `0x7e7afa03c0 = sp + 0x120` 落在 guard page（`SEGV_ACCERR` 而不是 `SEGV_MAPERR`）。
  **不是野指针，是纯栈溢出**：协程 worker 线程栈本来就小（默认 1 MB 级以下），88 KB 的帧
  直接撞穿。
- 修复：新增 `struct ExecScratch`（≈92 KB，全部放 `.bss`）+ `ExecScratch g_scratch{}` +
  `std::atomic<bool> g_scratch_busy{false}`；`hooked_execve` 用 `exchange(true)` 抢工作区，
  抢不到就原样 `sys_execve` 退回（不改写但也不踩别人）；出口统一走
  `finish()` lambda：**先 `store(false)` 再 `exec_final`**——成功的 execve 不返回，vfork 父进程
  必须看到标志已清，否则后续所有 exec 都退化成不改写。
- 函数里所有大数组改成引用数组别名（`char (&mapped_program)[PATH_MAX] = s.mapped_program;`），
  类型仍是数组所以 `sizeof` 不变，这是关键技巧；`map_path_list_into` / `map_preload_list_into` /
  `trace_exec_failure` 的内部缓冲改成 `static`（前两者由单飞标志保护；`trace_exec_failure` 在
  释放标志之后调用，两个线程同时失败的日志行可能串行错乱，可以接受）。
- 改完 exec 路径自身只剩 `apply_redirect_into`（`redirect.cpp`，`resolved` + `mapped` = 8 KB）
  加 `normalize_path_in_place`（`io_util.h`，`normalized` = 4 KB）≈13 KB。
- **通用教训**：`io/` 里任何 hook 都可能跑在访客任意线程（协程 worker、Binder 线程、
  `FinalizerDaemon`…）的栈上，栈预算必须按几百 KB 算，不能按主线程 8 MB 算。

**B. `hook failed: broadcastIntentWithFeature` 每毫秒刷一条 + `INTERACT_ACROSS_USERS`**

- 访客调 `sendBroadcastAsUser(..., UserHandle)` 时把 `broadcastIntent(WithFeature)` 的**最后一个
  参数 `userId` 传成 1**，而真正执行 Binder 调用的是宿主进程（uid `u0a205`，user 0），
  框架直接拒绝：`Permission Denial: broadcast from xin.micro.blackboxa64 asks to run as user 1
  but is calling from uid u0a205; this requires INTERACT_ACROSS_USERS_FULL...`。
- `BroadcastIntent.hook` 只改 `intent` 和把 `String[]` 参数置 null，**从不碰 `userId`**，异常从
  `method.invoke` 抛出 → `InvocationBridgeBinder.onTransact` `Log.w(TAG, "hook failed: " + name, t)`
  → `forward(code,data,reply,flags)` 转发给真实 AM，又抛同一个异常 → 访客重试，日志被堆栈刷满。
- 修复：`MethodParameterUtils.replaceBroadcastUserId(Object[] args)`（取 `args.length - 1`，
  是 `Integer` 就收敛到 `BUserHandle.getUserId(Process.myUid())`），在 `BroadcastIntent.hook` 里
  `method.invoke` 之前调用。AIDL 依据见 `.tmp/aosp/IActivityManager16.aidl`：两种广播的
  `int userId` 都在最后。
- 注意与既有 `replaceLastUserId` 的区别：后者只在“值等于 `BClient.getUid()`”时才替换成
  `Process.myUid()`，对 `userId = 1` 这种情况不生效，别混用。
- 编译坑：`UserHandle.getUserId(int)` 是 `@hide`，`compileSdk` 的 android.jar 里没有
  （`错误: 找不到符号 方法 getUserId(int)`）。取 user id 一律走
  `BUserHandle.getUserId(Process.myUid())`（`Bcore/box-share/.../server/user/BUserHandle.java`），
  `ContentServiceStub` 也是这么写的。

**C. 未处理：`libduckdetector.so` SIGILL（`ILL_ILLOPC`，`x17 == pc`，base+0x9e870）**

Java 侧栈顶是 `com.eltavine.duckdetector.features.tee.data.native.TeeNativeBridge.a+8`，
即 app 自己的 TEE 完整性校验路径。最可能是我们的 `syscall` 模块对 dlopen 进来的访客 so
（`scan_after_load` / `scan_loaded_library` 改写 svc 指令）被完整性哈希发现，或改写本身破坏了
入口指令；`crc` 模块（`preload.cpp` 里刚取消注释）也是嫌疑。二分手法是分别注掉
`register_module("syscall", ...)` 与 `register_module("crc", ...)` 再看是否还 SIGILL。

- 未编译、未运行、未测试（按 AGENTS.md 约定）。

### 2026-10-31 · crc 对抗“raw svc + fd 身份”型 libc 完整性检测

检测方（外部样本，包名 `xin.micro.vat`、模块 `libvat_native.so`，不在本仓库）会报 14 项：
非系统模块（`dl_iterate_phdr`）、常开的 libc 镜像 fd、以及 libc 可执行段被 Dobby hook 的
16 字节改写。它读磁盘走 `raw svc`，其中 `openat2` 经过一个匿名可执行页里的跳板
（`orr x8,xzr,x6; svc #0; ret`），再用 `fstat(fd,"",AT_EMPTY_PATH)` 与 path stat / maps inode
三方差值校验身份。相关改动（均已落盘，未编译）：

- `crc/crc_image.{h,cpp}`：删掉 `ImageModule::file_fd`，`read_image_bytes` 每次
  `open`→`pread64`→`close`（否则 fd 枚举必中）；
- `crc/crc_svcbridge.{h,cpp}`：注册 `__NR_mprotect` 观察者，在检测方把跳板页改成 r-x 时
  把页首 12 字节换成 `ldr x16,#8; br x16; gate`；gate（naked asm，x6 传 syscall 号）处理
  openat/openat2（换镜像路径）与 newfstatat(AT_EMPTY_PATH)/fstat（用
  `/proc/self/fd/N` 反查镜像名 → 换成对真实模块路径的 stat，伪造 fd 身份）；
  同一套处理也注册成 svc 观察者，覆盖“跳板 mprotect 失败、退回内联 svc”的情况；
- `crc/crc_snapshot.cpp`：镜像改为 `<cache>/.artwork/.art_cache_<pid>_<idx>.bin`
  （子目录规避只扫一层的目录检测），memfd 名改 `art-cache`；
  新增 `module_index_for_image_path()`；
- `hide/phdr_hider.{h,cpp}`：hook `dl_iterate_phdr`（优先 libc 符号，失败则
  `__loader_dl_iterate_phdr`，再失败从 libc 入口的 `b` 解目标），对**外部回调**隐藏
  本库目录与 `/virtual/cache|system`、`/files/.shim/` 下的模块；框架自己的回调
  （`dladdr` 在宿主库目录内）直通，否则 syscall 模块自己也扫不到访客 so；
- `syscall/syscall_hook.h` 的 `kMaxSvcObservers` 8 → 16（open 日志占 3 + crc 占 7）。
- 曾给 `syscall/syscall_scan.cpp` 的 `is_app_so_path` / `is_worth_scanning` 加过
  `/virtual/cache/` 例外（`BOX_VM_SCAN_GUEST_LIBS`），**后来按要求整段撤掉了**：
  框架目录不扫描是既定行为，不为对抗单个检测器去动它。副作用要记住：检测 so 若
  落在框架虚拟化目录里就不会被插桩，`crc_svcbridge` 的跳板改写链路（依赖检测 so
  自己的 `mprotect` 站点被插桩）也就不成立。

坑：检测方的匿名跳板把 syscall 号放在 x6，而 `stub(a0..a5,nr)` 的第 7 个参数按 AAPCS
在栈上；它能工作说明编译后 x6 恰好等于 nr（或跳板 mprotect 失败走了内联退路）——
两条路径现在都被覆盖。隐藏 `dl_iterate_phdr` 同时让检测方自己的“代码 CRC 基线”失效
（它的 constructor 找不到自己）。

### 2026-10-31 · crc 补充：statx / pkey_mprotect / dirfd / phdr size

在上一节基础上又补四处（均已落盘，未编译）：

- `crc/crc_svcbridge.cpp`：新增 `__NR_statx`（`AT_EMPTY_PATH` + 空/NULL path → 换成对真实
  模块路径的 statx，第 3 参 flags 清零、mask 原样）与 `__NR_pkey_mprotect`（跳板改写，与
  `mprotect` 同逻辑，只差第 4 个参数）两个观察者；`crc_syscall_gate_impl` 也加了 statx 分支。
  `install_svc_bridge()` 现在注册 7 个观察者。
- gate 的 asm **保持** `bl` + 显式恢复 `sp`，没有改成尾调用：栈参数占 `[sp,#16)`，尾调用会让
  这块参数区留在栈上（相对 sp 寻址的调用者会读到错位数据）。这一点写在 asm 上方的注释里，
  以后不要“优化”成 `b`。
- `crc/crc_filehook.{h,cpp}`：`match_module` / `find_redirect_module` 增加 `dirfd` 参数，
  相对路径先 `readlink("/proc/self/fd/<dirfd>")`（去 ` (deleted)` 后缀）拼绝对路径；
  `AT_FDCWD` 的相对路径仍不处理（cwd 不可靠）。
- `hide/phdr_hider.cpp`：`filtered_callback` 传给回调的 `size` 改成复制后的 `copy_size`
  （原来透传调用方给的 size，若对方头文件更新会比本库的 `struct dl_phdr_info` 大，回调读越界）。
- README 相应更新（svc bridge 行加 statx/pkey_mprotect，新增 dirfd 行，删掉“dirfd 不覆盖”）。

### 2026-10-31 · Bcore server Java 结构整理（未编译，改动已在工作区）

范围：`Bcore/src/main/java/xin/micro/blackbox`（`Bcore/box-share` 与 `box-client` 未动）。
原则：只做结构与并发修正，不改可观测行为；`minSdk 23` 且未开 desugaring，**不能用
`java.util.function.*`**，需要函数式参数时在类内自定义 `interface`。

新增：
- `server/ParcelFileUtils.java`：`writeAtomically(File, Writer)` / `read(File, Reader)`，
  统一了原先 `Settings`、`BUserManagerService`、`BAccountManagerService`、
  `BLocationManagerService` 四处手写的 `Parcel + AtomicFile + FileUtils` 读写。

并发修正（这些都是真实数据不一致，不是洁癖）：
- `server/BProcessManager.java`：`mProcessMap` 与 `mPidsSelfLocked` 是同一份数据的两个索引，
  原先各用一把锁（`mProcessLock` vs `synchronized (mProcessMap)`），一次 remove 只拿一把，
  两者会永久不一致。现统一 `mProcessLock`；`getUsingVPidL()` 用布尔位图（O(FREE_COUNT×N)
  → O(N)）并删掉那句取了却不用的 `manager.getRunningAppProcesses()`；删死字段
  `AtomicInteger mProcess` 与空实现 `runProcessGC()`。
- `server/am/TaskRecord.java`：方法级 `synchronized`（锁 this）与 `ActivityStack` 里
  遍地 `synchronized (task.activities)` 是两把锁；现统一锁 `activities`。
- `server/am/ActiveServices.java`：三个互为索引的表统一 `mServiceLock`（原只有
  `mRunningServiceRecords` 有锁，`unbindService`/`onServiceDestroy`/`getRunningServiceInfo`
  /binder 死亡回调全裸访问）。
- `server/am/BJobManagerService.java`：`mJobRecords` + `mOriginalServices` 统一 `mJobLock`。
- `server/am/BroadcastManager.java`：`registerPackage` 不再在 `synchronized (mReceivers)` 里
  调 `registerReceiver`；`finishBroadcast` 现在真的把 `mReceiversData` 的条目移除（原来只
  `removeMessages`，map 只增不减）。
- `server/user/BUserManagerService.java`：`mUsers` / `mUserLock` 两把锁合一。
- `server/pm/BPackageManagerService.deleteUser`：原来持 `mPackages` 锁遍历并调用
  `uninstallPackageAsUser`（会再取 `mInstallLock`→`mPackages`，最后一个用户时还会
  `mPackages.remove`）；改为先拷 key 快照再锁外卸载。
- `BPackageManagerService.removePackageMonitor` **原方法体写的是 `add`**（真 bug），已修。

其它：
- 五个服务的单例都改成 `private static final sService` + `private` 构造器
  （`BActivityManagerService`/`BPackageManagerService`/`BPackageInstallerService`/
  `BNotificationManagerService`/`BAccountManagerService`），`ServiceManager`、
  `BlackBoxSystem`、`BroadcastManager` 的 broken DCL 改为 `volatile` + 局部变量双检。
- `BPackageManagerService.mPackageMonitors` → `CopyOnWriteArrayList`（监听者会在回调里增删自己）。
- `ActivityStack` 抽出 `finishActivitiesAboveLocked(task, target)` 替换三处重复的出栈循环；
  `getStartStubActivityIntentInner` 删掉从未被使用的 `activityInfo` 参数与读 theme 的死代码。
- `BAccountManagerService`：`collectAccountValues(userId, predicate, value)` 收敛四个几乎相同的
  "加锁遍历过滤"方法；`Session.closeWithError(...)` 收敛两处相同的 `onError + catch RemoteException`。
- 未改（看过并判定不值得动）：`pm/IntentResolver.java`（AOSP 原样移植）、
  `pm/PackageManagerCompat.java`、`pm/SplitApkCompat.java`、`server/GuestExitReport.java`、
  `server/DaemonService.java`（结构已清晰）。
- 静态校验方式：去注释/去字符串后检查 `{}`/`()`/`[]` 平衡 + import 是否仍被引用（25 个文件全过）；
  **没有编译过**，回归请开发者本地构建。
