# 03 / Hook 框架核心（最重要）

> 讲 `Bcore/box-client/src/main/java/xin/micro/blackbox/client/hook/` 下的**通用 Hook 机制**：
> 注入器收集、native binder 拦截的 Java 半边（`NativeBinderRegistry` / `BinderMethodHook` /
> `NativeCalls`）、方法级 Hook，以及 Binder 编解码约定。这一层不理解任何具体系统服务，具体服务的
> Hook 在 `hook/proxies/`（见 [04-hook-proxies.md](./04-hook-proxies.md)）。
>
> **本文件包含两条全项目最高优先级的硬规则**：§3.3 `java.lang.reflect.Proxy` + ART CheckJNI
> abort，§3.4 Binder 编解码约定。改 hook 前必须读完这两节。
>
> **现状（全量 native binder 迁移后）**：`hook/proxies/` 下 62 个服务 stub 已全部改成
> `public final class XxxStub { public static void register() }`，由
> `hook/binder/NativeBinderInterceptors.install()` 统一登记。旧的 Java 动态代理体系
> ——`ClassInvocationStub` / `BinderInvocationStub` / `BinderInvocationStubX` / `BinderProxy` /
> `InvocationBridgeBinder` / `MethodHook` / `hook/base/**`——**已全部删除**，本文用「历史」标注的
> 段落只作踩坑记录，不能照着写新代码。native 侧机制见
> [30-native/10-binder-interception.md](../30-native/10-binder-interception.md)。

---

## 职责 / 定位

Hook 框架做一件事：把访客进程里对「系统服务 Java 接口」的调用截获下来，改包名/参数/返回值，
或把调用导向 `:black` 的虚拟服务。它提供三层可复用抽象：

1. **注入层**：`IInjectHook` + `HookManager` —— 决定「装哪些 Hook、什么时候装」；
2. **拦截层（主体）**：`NativeBinderRegistry` + `BinderMethodHook`，由 `NativeBinderInterceptors`
   按接口描述符统一登记；hook 跑在 native 的 `IPCThreadState::transact` 拦截点上；
3. **ask-real 层**：`hook/binder/NativeCalls` —— hook 内「代问真实服务」的唯一入口。

`HookManager.init()` 只在 `ProcessCore.isVirtualProcess()` 为真时装注入器；
`BinderMethodHook.isEnable()` 默认也返回 `isVirtualProcess()`，
形成双保险：宿主与 `:black` 进程里不装、不启用任何访客 Hook。

> 历史（已删除）：第 2 层原先是 `ClassInvocationStub` + `MethodHook`（`InvocationHandler` 按方法名
> 查表）与 `BinderInvocationStub` / `BinderInvocationStubX` / `InvocationBridgeBinder`（处理接口对象
> 跨 JNI 的编码转发）。这些类已随迁移全部删除，编写新 hook 请直接看
> [../30-native/10-binder-interception.md](../30-native/10-binder-interception.md)。

---

## 关键内容

### 类职责表（`hook/` 根目录）

| 类 / 接口 | 关键符号 | 职责 |
|---|---|---|
| `IInjectHook` | `injectHook()`；`default isBadEnv()` | 注入器接口。`isBadEnv()` **只影响日志 / `checkEnv` 是否补注入一次**，默认 false |
| `HookManager` | `init()`；`addInjector()`；`checkEnv(Class)`；`injectAll()`；`injectors` | 收集 `IInjectHook`。`init()` 里**只** `addInjector` 六个非 Binder-代理注入器（见下表），Binder 服务的 hook 全部交给 `NativeBinderInterceptors.install()` |
| `NativeBinderInterceptor` | `onTransact(String, int, Parcel, Parcel, int)`；`NOT_HANDLED` / `HANDLED`；`registeredInterfaceCount()` / `dumpStats()` | native 的**唯一回调入口**。签名被 native 的 methodID 缓存硬编码固定，不得改 |
| `NativeBinderRegistry` | `register(Interface)`；`find(String)`；`count()`；`install()` / `isInstalled()`；内部类 `Interface`（`dispatch()`） | 「描述符 → 登记项」表，定长 `Interface[128]`，读侧无锁。事务号 → 方法名 → 解码 → 跑 hook → 写 reply |
| `BinderMethodHook` | `beforeHook(Object[])`；`returnsNullResult()`；`isEnable()` | **唯一的 hook 基类**，面向 Parcel 解码后的 `Object[] args`。`beforeHook` 返回非 null = 截断；返回 null 且 `returnsNullResult()` 为 true 也视为截断（`void` 方法必用，见 §3.4） |
| `hook/binder/NativeBinderInterceptors` | `install()` | 全部 62 个服务 stub 的统一登记处：先 `NativeBinderRegistry.install()`，再逐个 `XxxStub.register()` |
| `hook/binder/NativeCalls` | `call` / `callQuietly` / `callOn` / `interfaceOf` / `binderOf` | **ask-real 唯一入口**。「改参数后问真实服务」「先取真实值再加工」都走这里，靠 `IPCThreadState::transact` 的同接口重入闸门避免递归 |
| `AidlParcelCodec` | `decodeArgs(Parcel, Method, int[])` / `writeResult(Parcel, Method, Object, int[], Object[])`；`DIR_IN` / `DIR_OUT` / `DIR_INOUT` | 按**方法声明类型**读写的 AIDL 编解码器；编码变体（Parcelable presence / Bundle typed）自协商并缓存在方法级 `MethodInfo`；`AttributionSource` 走 `AttributionSourceState.CREATOR` 绕过 `enforceCallingUidAndPid`；`out`/`inout` 方向由调用方传入的 `int[]` 决定；泛型 `Map<K,V>` 按 AIDL 的「长度 + writeString(key) + 按 V 声明类型编码 value」格式，`CharSequence` 按 presence + `TextUtils.writeToParcel` 格式（都不是 `writeMap` / `writeString`） |

> 行号说明：行号会漂移，按符号名（`register`、`dispatch`、`returnsNullResult`、`install`）grep 才是可靠锚点。

#### `HookManager` 里只剩 6 个注入器

| 注入器 | 类型 | 为什么还在 `injectors` 里 |
|---|---|---|
| `proxies/app/HCallbackStub` | `IInjectHook` | 换 `ActivityThread.mH` 的 `Handler.Callback`，不是 binder |
| `delegate/AppInstrumentation` | `IInjectHook` | 换 `Instrumentation`，做生命周期插桩，不是 binder |
| `proxies/global/PermissionCacheCompat` | `IInjectHook` | 只做反射式权限缓存修正 |
| `proxies/system/LockSettingsStub` | `IInjectHook` | 兜底：`ServiceManager.checkService(name) == null` 时往 `sCache` 塞**真实 Binder 子类** |
| `proxies/system/SystemUpdateStub` | `IInjectHook` | 同上（Pie+） |
| `proxies/system/WifiScannerStub` | `IInjectHook` | 同上（N+） |

后三个是「服务不存在时注入假实现」的兜底：native 按描述符拦截**做不到**这件事 —— 服务为 `null`
时调用方在 `transact` 之前就可能 NPE。它们塞进去的是 `Xxx.Stub` 的匿名子类（真实 Binder），
不是反射代理，因此不违反「无动态代理」的目标。

> 历史（已删除）：`MethodHook`（方法级 Hook 基类）、`ClassInvocationStub`、
> `BinderInvocationStub`、`BinderInvocationStubX`、`BinderProxy`、`InvocationBridgeBinder`、
> `hook/base/**`（14 个 `*MethodHook` 子类）。它们的替代物分别是
> `BinderMethodHook` + `NativeBinderRegistry`（拦截）、`NativeCalls`（ask-real）、
> `MethodParameterUtils`（参数改写）。旧类的踩坑记录见 §3.3 / §3.4 与
> [doc/Hooks_AboutBinder.md](../../doc/Hooks_AboutBinder.md)。

---

### `HookManager` 注入流程

```
HookManager.get().init()                                   ← 只在虚拟进程里做事
└─ if (ProcessCore.getInstance().isVirtualProcess())
      ├─ NativeBinderInterceptors.install()                ★ 第一步：登记全部 binder 服务
      │     └─ NativeBinderRegistry.install()  → native attach + 装 inline hook
      │           成功后才 registerAll() → 逐个 XxxStub.register()
      │
      ├─ addInjector(new HCallbackStub())                  ★ 第二步：三个非 binder 注入器
      ├─ addInjector(AppInstrumentation.get())
      ├─ addInjector(new PermissionCacheCompat())
      │
      ├─ addInjector(new WifiScannerStub())                ★ 第三步：服务缺失兜底（N+）
      ├─ addInjector(new SystemUpdateStub())               （Pie+）
      ├─ addInjector(new LockSettingsStub())               （Pie+）
      │
      └─ injectAll()

injectAll()
└─ for (IInjectHook value : injectors.values())
      try {
          value.injectHook();                                  ★ 先注入
          if (value.isBadEnv())
              Log.e(TAG, "injectAll: XxxStub is bad env");     ★ 再按 isBadEnv 打日志
      } catch (Throwable t) {
          Log.e(TAG, "injectHook failed: ...", t);             ★ 单条异常只 catch，不中断整轮
      }

checkEnv(Class<?> clazz)
└─ if (injector != null && injector.isBadEnv()) {
      Log.d(TAG, "checkEnv: ... is bad env");
      injector.injectHook();                                   补注入一次
   }
```

**注意日志前缀**：`injectAll` 用 `Log.e` 打 `injectAll: XxxStub is bad env`，`checkEnv` 用 `Log.d`
打 `checkEnv: XxxStub is bad env`，这些是**正常路径**（该服务在该 ROM 上不存在），不是 bug。

**`install()` 必须排第一**：`NativeBinderRegistry.install()` 内部先 native attach + 装 inline hook，
再下发描述符 —— 登记项要携带 attach 阶段才造得出的 Java 令牌。所以顺序是
「先 `install()`、后逐个 `register()`」，不能反。

---

### 一次拦截的完整链路（现状）

```
  访客代码 / framework 调 Stub$Proxy.m()（真实 AIDL 代理，不经过任何 Java Proxy）
        │
        ▼
  BpBinder::transact → IPCThreadState::transact          ★ native inline hook 在这里
        │  binder_hook.c：java_available? → 空 Parcel? → parse_header → 查表 → 同接口重入?
        ▼
  NativeBinderInterceptor.onTransact(descriptor, code, data, reply, argsOffset)
        │
        ▼
  NativeBinderRegistry.find(descriptor).dispatch(code, data, reply, argsOffset)
        │
        ├─ code → 方法名 → (Method, hook)；任一缺失 / !isEnable() ──► NOT_HANDLED → native 原样转发
        ├─ data.setDataPosition(argsOffset)
        ├─ AidlParcelCodec.decodeArgs(data, method, directions)
        │        失败 ──────────────────────────────────────────────► NOT_HANDLED
        ├─ result = hook.beforeHook(args)
        │        hook 抛异常 ──► reply.writeException(t) → HANDLED（就地结束）
        ├─ result == null && !hook.returnsNullResult() ──────────────► NOT_HANDLED
        └─ reply.writeNoException() + writeResult(...) → HANDLED（请求不进驱动）
```

hook 内部想「问真实服务」时，唯一的写法是 `NativeCalls.call*`：

```
  XxxHook.beforeHook(args)
     ├─ MethodParameterUtils.replaceFirstAppPkg(args)        ← 改的是解码副本
     └─ NativeCalls.callQuietly(SERVICE, METHOD, args)       ← 自己再发一次真实事务
               │
               ▼
         IPCThreadState::transact（同描述符）
               └─ 同接口重入闸门命中 → 直通系统服务（不会回到 hook 表）
```

---

### 历史：三代 Binder 代理（全部已删除）

迁移前本项目先后有过三套「让接口对象带 hook」的实现，**类文件都已删除**，下表只留作踩坑索引：

| | `BinderInvocationStub`（legacy） | `BinderInvocationStubX` | `InvocationBridgeBinder` |
|---|---|---|---|
| 基类 | `extends ClassInvocationStub implements IBinder` | `implements IInjectHook`（自己实现） | `extends Binder`（真 Binder） |
| 接口对象 | `Proxy.newProxyInstance` 生成 `IInterface` | `proxyBinder` + `proxyIInterface` 两个 Proxy | 不生成 Proxy；交给 `Xxx$Stub.asInterface(binder)` |
| 拦截点 | Java `InvocationHandler.invoke` | 拦 `transact`，反射 `TRANSACTION_*` 建 code→方法名表 | `onTransact` |
| 未命中事务 | 原样 `baseBinder.transact` | `method.invoke(this.baseBinder, args)` | `data.setDataPosition(0)` 后 `target.transact(...)` |
| 服务替换 | `replaceSystemService(name)` → 写 `ServiceManager.sCache` | 同上 | 由 `ActivityManagerStub.inject()` / `ActivityTaskManagerStub.inject()` 写回 |
| 结局 | 随全量迁移删除 | 随 `IPackageManager` 迁到 native 而删除 | 随 `ClassInvocationStub` 删除 |

配套删除的还有 `BinderProxy`（真 `Binder` 外壳，`onTransact` 原样转发、不跑 hook）、
`MethodHook` 与 `hook/base/**` 的 14 个 `*MethodHook` 子类。
**它们的替代物**：`NativeBinderRegistry` + `BinderMethodHook`（拦截）、`NativeCalls`（ask-real）、
`MethodParameterUtils`（参数改写）。机制细节见
[../30-native/10-binder-interception.md](../30-native/10-binder-interception.md)。

---

## §3.3 硬规则：`java.lang.reflect.Proxy` + ART CheckJNI abort

> 这是全项目**最重要的一条**踩坑。任何把 Java 动态代理交给 native/JNI 的写法都会触发。

### 错误现象（原文，一字不差保留）

```
JNI DETECTED ERROR IN APPLICATION: the return type of CallIntMethodV does not match
int android.app.IActivityManager.getLaunchedFromUid(android.os.IBinder)
    in call to CallIntMethodV
    from int com.ola.star.codez.jni.X.r(java.lang.String, int)
```

之后必跟 `Runtime aborting...` → **SIGABRT / SIGSEGV**（第二段栈常在 `libvmpreload.so` 的
`box::Io::hooked_execve`）。日志看起来自相矛盾：明明打印的是正确签名，却报「return type 不匹配」。

### 根因（ART 固有行为，不是本项目的 bug）

`Proxy` 生成类的 `ArtMethod`：

1. `dex_method_index` 来自**接口**所在 dex（framework）；
2. 但 `ClassLinker::CreateProxyClass` 把代理类的 `SetDexCache()` 设成
   **`java.lang.reflect.Proxy` 自己的 dex cache**（core-oj）；
3. `ArtMethod::GetShorty()` → `GetDexCache()->GetDexFile()->GetMethodShorty(dex_method_index)`，
   **不 unwrap proxy 索引** → 索引到无关方法 → shorty 首字符不是 `I` →
   `CheckMethodAndSig` 在**调用进入 Java 之前**就 abort；
4. 而 abort 文案里的 `PrettyMethod()` 会 `GetInterfaceMethodIfProxy()` 解包，所以打印出**正确**的
   `int getLaunchedFromUid(...)`。

源码依据：`.tmp/aosp/{check_jni.cc, class_linker16.cc, art_method-inl16.h, art_method16.cc, proxy.cc}`。
同类问题判定：日志出现 `the return type of CallXxxMethodV does not match`，换服务就换 `Xxx`。

### 三条硬规则

1. **绝不要**把 `java.lang.reflect.Proxy` 形式的接口对象交给 native / JNI 调用方。具体禁止写入：
   - `IActivityManagerSingleton`（`Singleton.mInstance`）；
   - `ServiceManager.sCache`；
   - `queryLocalInterface()` 的返回值；
   - 当作 AIDL 接口参数 / 字段跨进程、跨 JNI 传递（`asBinder()` 是真 binder，但**对象本身是 Proxy 壳**）。
2. **系统 AIDL 接口的正确代理 = dex 定义的真实类**：
   `Xxx$Stub.asInterface(new Binder(...))`（或 `new Xxx$Stub.Proxy(binder)`），
   hook 放在**自建 Binder 的 `onTransact`** 里。
3. **只有「纯 Java 调用方、且不会被 native 反射调用」的路径**才可用 Java Proxy。

### 落地方式（现状：这条规则已结构性满足）

当前**不存在**任何需要「造代理对象」的服务：拦截发生在 `IPCThreadState::transact` 上，
调用方拿到的始终是系统原本那个 `Stub$Proxy`，框架在 native 侧就地写好 reply 并返回
`NO_ERROR`。整条链路上没有 reflect.Proxy 需要规避，规则 1/2 由架构保证而非靠编码纪律。

只有两个地方仍是「真实 Binder 子类」形态（因为对象必须被序列化跨进程）：
`delegate/ServiceConnectionStubX`（`IServiceConnection.Stub` 真实子类，`onTransact` 自解
版本差异）与 `proxies/context/providers/ProviderCallBridge`（`extends Binder`，由
`ContentProviderNative.asInterface` 包出真实 `ContentProviderProxy`）。两者都不是 Proxy，符合规则 2。

> 历史（0.7.84 曾落地的修复模板，相关类已全部删除）：`InvocationBridgeBinder extends Binder`
> 构造时反射扫 `TRANSACTION_*` 建 `code → 方法名` 表，`onTransact` 命中已注册 `MethodHook`
> 就本地 `enforceInterface` + `decodeArgs` + `ClassInvocationStub.invoke` + `writeNoException`
> + `writeResult`，否则 `setDataPosition(0)` 后原样 `target.transact`；解码失败 / 参数长度不符 /
> hook 抛异常一律退化为转发。`ActivityManagerStub` 与 `ActivityTaskManagerStub` 当时靠覆写
> `createProxyInvocation()` 返回 `Xxx$Stub.asInterface(new InvocationBridgeBinder(...))`
> 来暴露 dex 真实类。这套「在哪一层转发」的推导现在整体搬到了 native，见
> [../30-native/10-binder-interception.md](../30-native/10-binder-interception.md)。

---

## §3.4 Binder 编解码约定（写桥接 / binder hook 时必读）

来自 `AGENTS_MEMORY.md` §3.4 与 `hook/AidlParcelCodec` 源码注释。

- **AIDL `writeTypedObject`** = presence `int`(0/1) + `writeToParcel`；`writeTypedList` 逐项同理。
  `Parcel.writeBundle` 是**长度前缀**（null → `writeInt(-1)`），与 typed-object 不同 —— 桥接层把
  「Parcelable 带不带 presence」和「Bundle 带不带」当两个独立 bit，`decodeArgs():160` 各试一次，
  只有 `dataPosition() == dataSize()` 才接管。
- **`writeInterfaceToken` / `enforceInterface` 是 native**。`Parcel::writeInterfaceToken` 在**非 RPC
  事务**里先写 **3 个 int32**：
  ```
  [0] IPCThreadState::getStrictModePolicy() | STRICT_MODE_PENALTY_GATHER
  [1] getCallingWorkSourceUid()（不传播 WorkSource 时是 kUnsetWorkSource）
  [2] kHeader = B_PACK_CHARS('S','Y','S','T')
  ```
  之后才是 `writeString16(描述符)`。**只 `readString()` 会错 12 字节**。这一层现在由 native 的
  `binder_parcel.c` 纯字节解析（`box_binder_parse_header`），把 `argsOffset` 交给 Java，
  `dispatch` 里 `data.setDataPosition(argsOffset)` 后再 `decodeArgs` —— Java 侧不再自己找信封位置
  （旧 `decodeArgsAfterInterfaceToken` 已删除）。
- **Parcelable 参数必须跳过 presence int**（`writeTypedObject` 语义）。少了这一步，参数整体
  前移 4 字节、末尾校验必然失败，`getActivityInfo`/`getServiceInfo`/`getReceiverInfo`/
  `getProviderInfo` 这类带 `ComponentName` 的查询会全部静默退化成转发 —— 这正是
  「pm 拿不到虚拟空间内已安装应用」的根因（见 `AGENTS_MEMORY.md` §5.5-17）。
- **native 已把 `data` 的读写位置推进到 `argsOffset`**（第一个参数相对 data 起点的偏移，
  已跳过 strictModePolicy / workSourceUid / 协议标记 / 描述符），Java 侧直接 `decodeArgs`，
  **不再需要 `enforceInterface`，也不再自己找信封位置**。`dispatch` 解码前会
  `data.setDataPosition(argsOffset)`，解码失败时 native 侧还会把位置还原成进入时的值。
- **`out` / `inout` 参数必须给方向表**：AIDL 的 `out` 参数**不在 data 里**（Stub 侧造空对象），
  按「全部 in」解码必然错位 → 末尾校验失败 → 整条 hook **静默失效**。带 out 参数的接口很少
  （`IWallpaperManager.getWallpaper` 的 `out Bundle`、`ILocationManager.sendExtraCommand` 的
  `inout Bundle`、`IWindowSession.relayout` 的 `out Rect` / `out InsetsState`、
  `IActivityManager.getMemoryInfo` 的 `out MemoryInfo` 等）。处理方式：给
  `NativeBinderRegistry.Interface` 传第 4 个参数 `Map<String,int[]>`，方向用
  `AidlParcelCodec.DIR_IN` / `DIR_OUT` / `DIR_INOUT`，**按 AIDL 声明逐位写全**；
  **除非要 hook 的方法带 out 参数，否则不要传这个 map**。
- **`AttributionSource` 不能直接用 `CREATOR.createFromParcel`**：那条路径会走
  `enforceCallingUidAndPid`，同进程桥接（`Binder.transact` 直接回调 `onTransact`，
  不置 `sIsHandlingBinderTransaction`）时会抛
  `SecurityException: AttributionSource should be unparceled during a binder transaction...`。
  `AidlParcelCodec` 改为先读它真正承载数据的 `AttributionSourceState`（AIDL 生成的
  Parcelable，`CREATOR` 无校验），再用 public 的 `AttributionSource(AttributionSourceState)`
  构造成员包回去。
- **返回值回写按方法声明类型**，不是运行时类型（`AidlParcelCodec.writeResult`）：`void` 不写；
  boolean/int/long/float/double 直写；`String → writeString`；`IBinder → writeStrongBinder`；
  `IInterface → writeStrongBinder(asBinder())`；`List<String> → writeStringList`，其它 List →
  `writeTypedList`；Parcelable → presence + `writeToParcel`；`CharSequence` → presence +
  `TextUtils.writeToParcel`；泛型 `Map<K,V>` → `writeInt(size)` + 逐项 `writeString(key)` + 按 V 的
  声明类型编码 value（**不是** `Parcel.writeMap`）；其余 `writeValue`。
- **参数解码按声明参数类型**；接口类型走 `$Stub.asInterface(readStrongBinder())`；
  Parcelable 解码走公开的 `Parcelable.Creator`（匿名 Creator 实现类不可访问）。
- **「hook 返回 null」要能区分两种含义**：默认 null = 不拦截；需要「正确答案就是 null」的接口
  覆写 `BinderMethodHook.returnsNullResult()` 返回 true。没有这个开关时，
  `getSuspendedPackageAppExtras` 这类接口只能放弃拦截、带着访客包名落到真实服务。
- **`void` 返回 + 截断型 hook 必须覆写 `returnsNullResult()`**：`dispatch` 的判据是
  「`beforeHook` 返回 null **且** 未声明 `returnsNullResult()` → 不认领，原样转发」。所以对
  `void` 方法的截断型 hook，不覆写就**根本不会生效**（会被当成「不拦截」）。
- **解码失败一律退化转发**：`AidlParcelCodec.decodeArgs*` 返回 null 时 `dispatch` 不写 reply、
  返回 `NOT_HANDLED`，由 native 原样转发。宁可少一个 Hook，不能把一个畸形事务写回调用方。
  但**hook 自己抛异常**时不要转发（那时 data 已被消费），按 AIDL 约定 `reply.writeException()`。

> 历史设计备忘见 [doc/Hooks_AboutBinder.md](../../doc/Hooks_AboutBinder.md)（接口与 IBinder 混用的
> 痛点）与 [doc/proxyX-readme.md](../../doc/proxyX-readme.md)（`BinderInvocationStubX` 只适合单例类）。

---

## 硬约束 / 陷阱（速查）

- **禁止**把 `java.lang.reflect.Proxy` 接口对象写进 `IActivityManagerSingleton` /
  `ServiceManager.sCache` / `queryLocalInterface()` 返回 / AIDL 参数字段（§3.3）。
- **新 hook 一律** `NativeBinderRegistry.register(new Interface(descriptor, interfaceClass, hooks))`，
  由 `NativeBinderInterceptors.install()` 统一调起；**不要**在 `HookManager.init()` 里
  `addInjector` 一个新的 binder stub。
- 注册外层**必须** `try/catch(Throwable)`：注册期异常会打断后续所有服务的登记。
- `hooks` map 的 key 必须是 AIDL 里的**方法名**；`Interface` 在构造时把
  `code → 方法名` 与 `方法名 → Method` 两张表冻结，重复登记描述符会被拒绝（保留先到的那份）。
- **没有「全接口默认 hook」**：旧 `invoke()` 里统一改参数的做法现在不存在，必须为每个需要
  改写的方法 `put` 一条 hook。
- `beforeHook()` 返回非 null 会截断；`void` 方法要截断必须覆写 `returnsNullResult()`（§3.4）。
- `afterHook` **已从 `BinderMethodHook` 删除**（曾经有定义但零调用点）——
  「先取真实值再加工」要在 `beforeHook` 里用 `NativeCalls` 做。
- `isBadEnv()` 只影响日志与 `checkEnv` 补注入，`injectAll()` 仍会先注入一次。
- 单条 `injectHook()` 抛异常只被 catch 记录，不中断整轮注入 —— 不要为了「修日志」把它改成抛出。
- 噪音日志 `checkEnv: XxxStub is bad env` / `injectAll: XxxStub is bad env` 都是正常路径；
  `unable to register XxxStub; its hooks stay un-installed` 同理（该 ROM 没有这个服务）。

---

## 相关文件

- 具体系统服务代理：[04-hook-proxies.md](./04-hook-proxies.md)
- 跨层硬约束汇总：[50-guides/02-hard-rules.md](../50-guides/02-hard-rules.md)
- 启动链路：[50-guides/01-launch-flow.md](../50-guides/01-launch-flow.md)
- 同目录：[01-core-entry.md](./01-core-entry.md)（初始化顺序）、[06-plugin-system.md](./06-plugin-system.md)（插件事件）
- native 拦截机制（必读）：[../30-native/10-binder-interception.md](../30-native/10-binder-interception.md)
- 历史设计文档（旧体系，仅存档）：[doc/Hooks_AboutBinder.md](../../doc/Hooks_AboutBinder.md)、[doc/proxyX-readme.md](../../doc/proxyX-readme.md)
- 知识库：[AGENTS_MEMORY.md](../../../AGENTS_MEMORY.md) §3.2 / §3.3 / §3.4
