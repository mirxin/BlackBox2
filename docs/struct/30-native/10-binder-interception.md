# 10 · binder 拦截（native 取代 java.lang.reflect.Proxy）

> 本文讲 `Bcore/box-native/src/main/jni/binder/` 与它在 Java 侧的半边（`client/hook/NativeBinderInterceptor`、`NativeBinderRegistry`、`hook/binder/NativeBinderInterceptors`）。核心结论：**框架 AIDL 调用改在 native 的 `IPCThreadState::transact` 上拦截，不再需要 `java.lang.reflect.Proxy`，也不改动 `ServiceManager.sCache`**。
>
> **迁移已全量完成**：`hook/proxies/` 下 **62 个服务 stub** 全部改成
> `public final class XxxStub { public static void register() }`，由
> `hook/binder/NativeBinderInterceptors.install()` 统一登记；`hook/` 根目录下的
> `BinderInvocationStub` / `ClassInvocationStub` / `InvocationBridgeBinder` / `BinderProxy` /
> `MethodHook` / `BinderInvocationStubX` 与 `hook/base/**` 全部删除（`ReplaceBinderHooks` /
> `ResultBinderHook` 随 `BinderInvocationStubX` 一起删除）。项目里不再出现
> `java.lang.reflect.Proxy` 形式的接口对象。
>
> `proxies/pm/PackageManagerStub` 是这次迁移的**范本**（约 64 个方法）：它原先是
> `LitePackageManagerStub`（继承 `BinderInvocationStubX`、走 reflect.Proxy），迁移后沿用
> `PackageManagerStub` 这个类名（旧的重名 `@Deprecated` 空壳已删）。

## 为什么要换掉动态代理

> 本节描述的是**已删除**的旧链路（`BinderInvocationStub` / `ClassInvocationStub`），保留它是为了解释「为什么现在一条 Proxy 都没有」。

旧链路：把 `java.lang.reflect.Proxy` 造出来的「假 `IInterface`」塞回 `ServiceManager.sCache`，靠 `queryLocalInterface()` 让 `IInterface.Stub.asInterface()` 返回它。

只要有一段 **native 代码**（系统库、厂商 so、framework 的 JNI）通过 JNI 拿到这个对象再回调，就会踩到 reflect.Proxy 的结构性问题：

```
JNI DETECTED ERROR IN APPLICATION: the return type of CallIntMethodV does not match
int android.app.IActivityManager.getLaunchedFromUid(android.os.IBinder)
```

根因是 `Proxy` 生成类的 `ArtMethod::dex_method_index` 来自接口所在的 dex，而 `GetDexCache()` 返回的却是 `java.lang.reflect.Proxy` 自己的（core-oj）。CheckJNI 用 `GetShorty()` 按错误的 dex 去索引，得到完全不相干的 shorty，于是 abort。`PrettyMethod()` 内部会 `GetInterfaceMethodIfProxy()` 解包，所以打印出来的签名是对的，看起来自相矛盾。

这个问题**在 Java 层无法绕过** —— 只能让流到 native 的那个对象根本不是 reflect.Proxy。

## 拦截点：为什么是 `IPCThreadState::transact`

```cpp
status_t IPCThreadState::transact(int32_t handle, uint32_t code,
                                  const Parcel& data, Parcel* reply, uint32_t flags);
```

符号名（Itanium ABI 修饰，libbinder 的 version script 导出，Android 8→16 未变）：

```
_ZN7android14IPCThreadState8transactEijRKNS_6ParcelEPS1_j
```

它在调用栈里的位置决定了它的能力：

```
  调用方（BpBinder::transact / 任何 native 代码）
        │
        ▼
  IPCThreadState::transact          ← 这里拦。data / reply 都是完整 Parcel
        │                             请求还没进驱动，可以就地完成
        ▼
  writeTransactionData(BC_TRANSACTION, ...)
        │
        ▼
  talkWithDriver / waitForResponse  ← 正常路径才会走到
```

由此得到的能力与代价：

| | 说明 |
|---|---|
| **一次覆盖同步 + oneway** | oneway 只是 `flags` 里带 `TF_ONE_WAY`，同一个入口 |
| **不需要「谁是真正的 IBinder」** | 就地写好 reply 并返回 `NO_ERROR`，对调用方与「真的往返了一趟内核」完全等价 |
| **不改 `ServiceManager.sCache`** | 没有代理对象需要伪装，`asInterface()` 拿到的就是系统原本那个 `Stub$Proxy` |
| **对 native 调用方天然安全** | 整条链路上不存在 reflect.Proxy，CheckJNI 无从触发 |
| **代价：需要 JNI** | 解参数要靠 Java 侧的 AIDL 编解码器，所以只能处理已 attach 到 ART 的线程上的调用；纯 native 线程一律直通 |
| **代价：不能改写被转发的事务** | 未认领时转发的是调用方的**原始 Parcel**，Java 侧拿到的 `Object[]` 只是解码副本，改它不影响转发。要「带改写后的参数再问一次」必须由 hook 自己调真实服务 |
| **能力：可以先取真实结果再加工** | `binder_hook.c` 有重入守卫：同一描述符已在本线程处理中时，嵌套 `transact` 直通系统服务。hook 因此在 `beforeHook` 里经 `NativeCalls` 就能拿到真实结果并合并，不需要 afterHook（`proxies/pm/PackageManagerStub` 的列表类 hook 就是这么做的） |

装的是 **inline hook**（`force_inline = true`）：`transact` 的调用点遍布 libbinder 自己以及每个直接持有 `IPCThreadState` 的库，PLT/GOT 腿只改「调用者自己的」GOT 槽，覆盖不到。

> 历史：旧的 `BinderInvocationStub` 链路是把 `java.lang.reflect.Proxy` 造出来的「假 `IInterface`」
> 塞回 `ServiceManager.sCache`，靠 `queryLocalInterface()` 让 `IInterface.Stub.asInterface()`
> 返回它。这条链路已整体删除。

## 目录与产物边界

**`binder/` 只编进 `libvmcore.so`，不进 `libvmpreload.so`。** 这一条不能违反：`libvmpreload.so` 被 `LD_PRELOAD` 进**没有 ART** 的 fork 子进程，而 `binder_java.c` 直接 `#include <jni.h>`，在 shim 里既加载不了也没用。

因此 `CMakeLists.txt` 里它**刻意不列入 `VM_C_SOURCE_DIRS`**（那一组全部编进 vmpreload），而是单独 GLOB 后只挂到 vmcore：

```cmake
file(GLOB VM_BINDER_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/binder/*.c"
)
add_library(vmcore SHARED
        vmcore.c
        ${VM_BINDER_SOURCES}          # ← 只在这里
        ${VM_LSPLANT_BRIDGE_SOURCES}
)
```

`binder/` 调用的 `hook/`（`box_hook_install_request`）与 `common/`（`box_xdl_*`）符号，由 vmcore 通过 `DT_NEEDED → libvmpreload.so` 拿到，**不重复编译**。

| 文件 | 职责 |
|---|---|
| `binder/binder.h` | 公共契约：`box_binder_install()` / `box_binder_register_interface()` / 统计 |
| `binder/binder_parcel.h/.c` | 事务头解析 + Parcel 只读访问器（`data` / `dataSize` / `dataPosition` / `setDataPosition`） |
| `binder/binder_registry.h/.c` | 描述符 → 登记项，定长静态表，**读无锁无分配** |
| `binder/binder_java.h/.c` | 与 Java 侧的回调桥（`Parcel.obtain(long)` 包装、`onTransact` 调用、位置还原） |
| `binder/binder_hook.h/.c` | `IPCThreadState::transact` 的 replacement + 直通 + 同接口重入闸门 |
| `binder/binder_api.c` | 上面三者的组合入口与统计 |

## 事务格式：AIDL 信封

`Parcel::writeInterfaceToken()`（非 RPC）写的是三个 int32 再加一个 String16：

```
偏移 0   int32  strictModePolicy（| STRICT_MODE_PENALTY_GATHER）
偏移 4   int32  callingWorkSourceUid（或 kUnsetWorkSource）
偏移 8   int32  kHeader = B_PACK_CHARS('S','Y','S','T')   ← 系统
                           B_PACK_CHARS('V','N','D','R')   ← VNDK（__ANDROID_VNDK__）
偏移 12  int32  描述符长度 len（char16_t 个数）
偏移 16  char16_t[len] 描述符字符
         char16_t       '\0'（writeString16 一定写）
         padding        补齐到 4 字节
------------------------------------------------------------------
         ← args_offset：第一个参数在这里
```

`box_binder_parse_header()` 用**纯字节**方式读它，判据逐条收紧（任一条不满足就返回 `false` → 直通）：

1. `size >= 16`；
2. 偏移 8 的 int32 必须是 `'SYST'` 或 `'VNDR'`（RPC / 手写 Parcel 在这里被排除）；
3. `0 < len < 96`；
4. `16 + len*2 + 2 <= size`，且偏移 `16 + len*2` 处的 char16_t 必须是 `0`；
5. 每个字符的高字节为 0、低字节非 0 且 `< 0x80`（描述符是 Java 接口名，纯 ASCII）。

**为什么用字节而不是 `Parcel::readInt32` / `readString16`**：那些接口会推进 `mDataPos`。我们只是「顺路看一眼」，看一眼就改动调用方的事务是绝对不能接受的 —— `writeTransactionData()` 送出的长度是 `ipcDataSize() == max(mDataSize, mDataPos)`，指针被挪过就会送出错长度。

**空 Parcel 必须直通**：`BpBinder::getInterfaceDescriptor()` 的 `INTERFACE_TRANSACTION` 就是一个 `data() == NULL` 的 Parcel。`hooked_transact` 的第一条分支专门挡这个，没有它第一次解引用就段错误。

## replacement 的执行流程

```
hooked_transact(self, handle, code, data, reply, flags)
  │
  ├─ java_available()? ─────────────────── 否 ──► forward()   热路径第一判，省掉解析
  ├─ data != NULL && size != 0? ─────────── 否 ──► forward()   空 Parcel（INTERFACE_TRANSACTION）
  ├─ parse_header() 成功? ───────────────── 否 ──► forward()   RPC / 手写 Parcel
  ├─ registry_find(descriptor) 命中? ─────── 否 ──► forward()   没登记的描述符
  ├─ 同接口重入?（本线程活动栈） ─────────── 是 ──► forward()   见下
  │
  ├─ java_dispatch(iface, code, data, reply, args_offset)
  │     │
  │     ├─ Parcel.obtain(data) / obtain(reply) 包装成 Java 对象
  │     ├─ NativeBinderInterceptor.onTransact(descriptor, code, data, reply, argsOffset)
  │     │     └─ code→方法名→(Method, hook) → decodeArgs → beforeHook
  │     │        → 命中截断：reply.writeNoException() + writeResult() → HANDLED
  │     │        → 未认领：NOT_HANDLED
  │     ├─ recycle 两个包装对象，让它们回到 sHolderPool
  │     └─ NOT_HANDLED 时把 data 的读写位置还原成进入时的值
  │
  ├─ handled? ─────────────────────────── 否 ──► forward()
  └─ 返回 NO_ERROR（本地已完成，没有 BR_REPLY 要收）
```

### 为什么用 `Parcel.obtain(long)` 而不是「复制字节再 unmarshall」

`data` / `reply` 是 libbinder 的真实 `Parcel*`。Java 侧通过 `Parcel.obtain(long nativePtr)` 拿到一个**指向同一份原生内存**的 Parcel 对象（`mOwnsNativeParcelObject = false`），所以 `readStrongBinder()` / `writeStrongBinder()` 都正常工作。

换成「复制 `data` 字节再 `unmarshall`」会在带 binder 参数的事务上直接失效：`android_os_Parcel_unmarshall` 只 memcpy 数据，**不重建 object 表**，读出来的 binder 是 null。而且 `marshall()` 本身在 `objectsCount() != 0` 时会抛异常。

`recycle()` 是安全的：`mOwnsNativeParcelObject == false` 时它走的是 `sHolderPool` 分支，既不 `nativeFreeBuffer()` 也不 `nativeDestroy()`，不会销毁我们的 Parcel。

### 同接口重入闸门

Java 侧的 hook 有可能为了拿「真实值」再通过 `ServiceManager` 取同一个服务、调同名方法。那个调用会重新走到本 replacement，若再拦一次就是无限递归。

`binder_hook.c` 用一条**每线程**的活动描述符栈（`_Thread_local`）记下正在处理的接口，命中同一描述符就直接转发。深度上限 8：实际嵌套在 2 层以内，超过就一律转发 —— 宁可少拦一个 hook，也不能在 binder 线程上把栈打穿。

### 槽未就位时的直通

`forward()` 取不到 trampoline（`box_hook_slot_get()` 为 NULL）时返回 `UNKNOWN_TRANSACTION`（`-EBADMSG`），**不是崩**。安装窗口内别的线程可能已经在跑新入口而原始实现尚未发布；`UNKNOWN_TRANSACTION` 会让 `BpBinder::transact` 按「对端不认识这个事务」正常返回。

## Java 侧

| 文件 | 职责 |
|---|---|
| `client/hook/NativeBinderInterceptor.java` | native 的**唯一回调入口** `onTransact(String, int, Parcel, Parcel, int)`，签名被 native 的 methodID 缓存固定 |
| `client/hook/NativeBinderRegistry.java` | 描述符 → `Interface`（含 `code → 方法名`、`方法名 → Method`、`方法名 → hook`、`方法名 → 方向表`四张冻结表），定长 `Interface[128]` 无锁读；`Interface.dispatch()` 完成「事务号 → 方法名 → 解码 → 跑 hook → 写 reply」 |
| `client/hook/BinderMethodHook.java` | **唯一的 hook 基类**：`beforeHook(Object[] args)` / `returnsNullResult()` / `isEnable()` |
| `client/hook/binder/NativeBinderInterceptors.java` | 走 native 拦截的**全部 62 个**服务登记处；先 `NativeBinderRegistry.install()`，再逐个 `XxxStub.register()` |
| `client/hook/binder/NativeCalls.java` | **ask-real 唯一入口**：`call` / `callQuietly` / `callOn` / `interfaceOf` / `binderOf` |
| `client/hook/AidlParcelCodec.java` | 编解码；支持 `AttributionSource`、`out`/`inout` 方向表、泛型 `Map<K,V>` 与 `CharSequence` 的 AIDL 线上格式 |

`AidlParcelCodec.decodeArgs` / `writeResult` **原样复用**：native 侧已经把 `data` 的读写位置推进到 `argsOffset`，Java 侧直接 `decodeArgs`，不需要任何 `enforceInterface` 或跳过信封的逻辑。

`Map<K,V>` 与 `CharSequence` **不能**按 `Parcel.writeMap` / `writeString` 处理（AIDL 生成代码的格式见
`AGENTS_MEMORY.md` §3.4）：泛型 Map 是「长度 int（null 为 -1）+ `writeString(key)` + 按 V 的声明类型
编码 value」，`CharSequence` 是「presence int + `TextUtils.writeToParcel`」。codec 的 `readMap/writeMap`
与 `readValue/writeReturnValue/writeOutArg` 的 CharSequence 分支按这两套格式实现；
`notifyDexLoad`、`enqueueTextToast` 之所以长期 `cannot decode args, fallback to forward`，根因就是旧实现
把它们当成 `readHashMap` / `readString`。

`code → 方法名` 靠反射 `$Stub` 与接口上的 `TRANSACTION_*` 常量建立（两个类都扫，同名冲突以接口那份为准），构造时冻结，binder 线程上不再碰反射查找。

### `NativeCalls`：ask-real 的唯一入口

native 拦截**拿不到目标 binder**，所以「改参数再问真实服务」只能自己再发一次事务。这件事之所以
不会递归，靠的就是上面那条同接口重入闸门 —— `NativeCalls` 的每次调用都落在闸门里。

| 方法 | 用途 |
|---|---|
| `call(service, method, args...)` | 按服务名代问真实服务；异常直接抛（已解包 `InvocationTargetException`） |
| `callUnchecked(service, method, args...)` | 同上，把受检 `Throwable` 包成 `RuntimeException`；给不能声明 `throws` 的 `beforeHook` 用 |
| `callQuietly(service, method, args...)` | 同上，任何失败吞掉返回 null（「宁可回默认值也不要让访客崩」的路径用它） |
| `callOn(binder, method, args...)` | 已拿到 binder 时直接代问（`IWindowSession` 这类没有命名服务的接口） |
| `interfaceOf(descriptor)` | 描述符 → 接口 `Class`（`@hide` 接口同样可用，框架在 boot classpath 上）；拿不到返回 null，调用方据此跳过登记 |
| `binderOf(service)` | 取真实 binder（`ServiceManager` 未命中返回 null） |

### 一条服务登记的完整例子（`proxies/pm/PackageManagerStub` 的形状）

```java
public final class XxxStub {
    private static final String DESCRIPTOR = "android.xxx.IXxx";
    private static final String SERVICE = "xxx";
    private XxxStub() {}

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; hooks stay un-installed");
            return;
        }
        try {
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, buildHooks()));
        } catch (Throwable t) {          // 注册期异常不能打断后面几十个服务
            Log.e(TAG, "unable to register xxx hooks", t);
        }
    }

    // 通用 hook 直接用共享实现（hook/proxies/ 下），不要在 Stub 里重复写一份：
    //   new ConstantHook(null, true)            —— 固定返回值；第二个参数 = 返回 null 也要认领
    //   new ReplaceFirstPkgHook(SERVICE, "x")   —— 换第一个访客包名后 callQuietly
    //   new ReplaceCallingPkgHook(SERVICE, "x") —— 换第一个访客包名后 callUnchecked
    //   new ReplaceLastPkgHook(SERVICE, "x")    —— 换最后一个 String 后 callUnchecked
    //   new ReplacePkgHook(SERVICE, "x", ReplacePkgHook.FIRST|LAST) —— 改写成功才认领（ThreadLocal）
    // 需要按声明返回类型算默认值 / 无参空转时，再在 Stub 内写 FixedHook / NoOpHook / TruncatedHook。
}
```

`IPackageManager` 之外的 61 个服务 stub 形状完全一致，只在「描述符、服务名、hooks map、
是否需要方向表」上不同。最简的那一条是 `NativeBinderInterceptors.registerDeviceIdentifiers()`
（`IDeviceIdentifiersPolicyService.getSerialForPackage` 直接返回宿主包名的 md5）；它的旧实现
`DeviceIdentifiersPolicyStub`（继承 `BinderInvocationStub`、把 proxy 塞进 `sCache`）已删除。

### `out` / `inout` 方向表

AIDL 的 `out` 参数**不在 data 里**（Stub 侧造空对象）。按「全部 in」解码会从错位处继续往下、
末尾校验失败，整条 hook **静默退化**。处理方式：`Interface` 的第 4 个参数
`Map<String, int[]>`，方向用 `AidlParcelCodec.DIR_IN` / `DIR_OUT` / `DIR_INOUT`，按 `.aidl`
声明逐位写全。**只有带 out 参数的方法才需要登记**，其余传 `null`（全部 in）。

两条硬规则（Android 16 QPR2 真实踩过，见 `AGENTS_MEMORY` §5.1A）：

1. **方向表长度必须等于方法实际参数个数**。对不上时 `decodeArgs` 直接返回 null（整条转发），
   **绝不退化成「全部 IN」**：OUT 参数被当 IN 读时，`Parcel` 越界读返回 0 且**不推进指针**，
   「读完到 dataSize」的校验会被误判成功，hook 拿到一组 null out 对象；ask-real 型 hook 带着它
   代问真实服务会先真的执行一次，失败后再退回转发 → 重复执行（`addToDisplayAsUser` 就是
   `ADD_DUPLICATE_ADD` / `window ... has already been added`）。
2. **每个参数解码后必须检查指针推进量**：非数组 OUT 不推进，其余（IN / INOUT / out 数组的
   长度 int）必须至少推进 4 字节。不检查就会被越界读骗过 EOF 校验。

**AIDL 签名随 Android 版本会变**：`IWindowSession` 的 addToDisplay* / relayout /
grantInputChannel 在 12→17 之间反复改过（11 参→8 参、out 参数合并成 `WindowRelayoutResult`、
`grantInputChannel` 在 16 QPR2 变成返回值等）。带 out 参数的服务不能按某一版本写死方向表：
`vm/WindowSessionStub` 的做法是 `addHook()` 反射 `interfaceClass.getMethod(name)` 取
`getParameterTypes()`，按参数个数（`relayout` 10 参时再按 `WindowRelayoutResult` 的位置区分）
选表，**认不出的签名不登记该方法的 hook**（少一个 hook 可以接受，把参数读错绝不可以）。

### 返回值的交付形态

同样随版本变，且**不止「返回什么类型」还有「怎么交付」**。`IShortcutService` 是典型：
`getShortcuts` 在 8~11 / 13~17 返回 `ParceledListSlice`，只有 12 返回 `AndroidFuture`；
`requestPinShortcut` / `createShortcutResultIntent` 在 13~15 是 `void` + 末参
`in AndroidFuture<T> ret`。`ShortcutManagerStub` 用 `modeOf(Method)` 反射签名分三种：

| 模式 | 判定 | 交付方式 |
|---|---|---|
| `DIRECT` | 声明返回就是值本身（含 `void`） | 直接返回 |
| `FUTURE_RETURN` | 声明返回 `AndroidFuture`（12） | `AndroidFuture.completedFuture(value)` |
| `FUTURE_PARAM` | `void` + 末参是 `AndroidFuture`（13~15） | 调末参 future 的 `complete(value)`，方法返回 void |

末参 future 的泛型实参是 `String` 时要先把值转 String（13~15 的
`Boolean.parseBoolean(getFutureOrThrow(ret))` 会 checkcast）。

**两条硬规则**（Android 16 QPR2 踩过，见 `AGENTS_MEMORY` §5.1B）：

1. **codec 写 reply 前校验运行时类型与声明类型兼容**（`writeParcelable` / `writeOutArg`）。
   客户端按声明的 CREATOR 解析 Parcelable，类型不符就是读坏数据：把 `AndroidFuture` 按
   `ParceledListSlice` 写进 reply 时，客户端把 future 的 done/failed 标志当成列表长度与元素
   类名读，`readParcelableCreator` 返回 null，崩在 `BaseParceledListSlice.readCreator`。
   不符就抛 `IllegalArgumentException`，由 dispatch 写回异常。
2. **hook 执行过之后写 reply 失败不能退回转发**（`Interface.dispatch`）。转发原始事务等于重复
   执行一次（ask-real 的副作用已经发生）。写 reply / 写异常失败一律 `HANDLED`，先清掉半截
   reply（`setDataSize(0)` + `setDataPosition(0)`）再写异常。

已确认带 out/inout 的接口（逐条对照过 `IXxx.aidl`）：

| 接口 | 方法 | out 参数 |
|---|---|---|
| `android.app.IActivityManager` | `getMemoryInfo` / `getMyMemoryState` | `out ActivityManager.MemoryInfo` / `out RunningAppProcessInfo` |
| `android.app.IWallpaperManager` | `getWallpaper` / `getWallpaperWithFeature` / `setWallpaper` | `out Bundle` |
| `android.location.ILocationManager` | `sendExtraCommand` | `inout Bundle` |
| `android.view.IWindowSession` | `addToDisplay` / `addToDisplayAsUser` / `addToDisplayWithoutInputChannel` / `relayout` / `grantInputChannel` | 随版本变化，见 `vm/WindowSessionStub.directionsOf()`（12→17 QPR2 逐版本列出） |
| `android.view.IWindowManager` | `getInitialDisplaySize` / `getBaseDisplaySize` / `getStableInsets` / `createInputConsumer` / `mirrorDisplay` / `getWindowInsets`（**当前未登记**，列出以便将来 hook 时不踩坑） | `out Point` / `out Rect` / `out InputChannel` / `out SurfaceControl` / `out InsetsState` |

对应实现：`am/ActivityManagerStub.buildOutParams()`、`wallpaper/WallpaperManagerStub`、
`location/LocationManagerStub`、`vm/WindowSessionStub`。

## JNI 入口

`vmcore.c` 新增三个（详见 [08-vmcore-and-lsplant.md](./08-vmcore-and-lsplant.md)）：

| 符号 | 职责 |
|---|---|
| `native_initBinderInterceptor()` | attach Java 桥 + 装 hook。**必须在 Java 线程上调**（`FindClass` 用调用线程的 ClassLoader） |
| `native_registerBinderInterface(String)` | 登记描述符 |
| `native_binderStats()` | `long[4]`：`{transacts, parsed, matched, intercepted}`，未安装返回 null |

`HookManager.init()` 里的第一件事就是 `NativeBinderInterceptors.install()` —— 早于
`HCallbackStub` / `AppInstrumentation` / `PermissionCacheCompat` / 三个服务缺失兜底 stub 的注入。

## 容量：128

两边是**两张同构的定长表**，数字必须同时改：

| 侧 | 常量 | 值 |
|---|---|---|
| native | `BOX_BINDER_MAX_INTERFACES`（`binder/binder_registry.h`） | `128` |
| Java | `NativeBinderRegistry.INTERFACES` = `new Interface[128]` | `128` |

全量迁移后的实际登记数约 70 条，128 留了一倍余量。native 表先满会拒绝登记（日志
`native refused to register ...`），Java 表先满会打 `interface table is full`，两种都表现为
「某几个服务静默没有 hook」。

## 排查表

| 现象 | 看什么 |
|---|---|
| 登记了但完全没生效 | `NativeBinderInterceptor.dumpStats()`：`transacts` 是否在涨（不涨 = hook 没装上，看启动日志 `binder: ...`） |
| `parsed` 远小于 `transacts` | 大部分事务不是 AIDL 信封（RPC / 手写 Parcel），正常 |
| `matched < parsed` | 描述符字符串与 AIDL 的 `DESCRIPTOR` 不一致，或 `register` 失败（看 `NativeBinderRegistry` 日志） |
| `intercepted < matched` | Java 侧没认领：`code` 不认识、`decodeArgs` 失败（编码变体对不上）、或 `hook.isEnable()` 为 false |
| hook 生效但值不对（`void` 方法尤其） | `beforeHook` 返回 null 且未覆写 `returnsNullResult()` 时本层无能为力（没有目标 binder 可转发），会退回直通。**`void` 返回的截断型 hook 必须覆写 `returnsNullResult()` 返回 true** |
| 带去 out 参数的方法 hook 不生效 | 忘了给 `Interface` 传第 4 个方向表 → `decodeArgs` 末尾校验失败 → 整条静默退化 |
| 服务返回值都是默认值 / 抛 `SecurityException` | 检查 `ServiceManager.checkService(name)` 是否本来就为 null。这种服务不能靠描述符拦截兜底（调用方在 `transact` 之前就 NPE），要用 `LockSettingsStub` / `SystemUpdateStub` / `WifiScannerStub` 那种「往 `sCache` 塞真实 Binder 子类」的办法 |
| 需要合并真实结果 | hook 里用 `NativeCalls.call(...)` / `callQuietly(...)`。重入守卫保证这次嵌套调用直通系统服务，不会回到 hook 表 |
| 启动日志 `Parcel.obtain(long) is not accessible` | 非 SDK 接口限制没解除。`BlackBoxCore.doAttachBaseContext()` 里的 `HiddenApiBypass.addHiddenApiExemptions("")` 必须早于本模块 |
| 日志 `interface table is full (128)` / `native refused to register` | 登记数超过 128，改 `BOX_BINDER_MAX_INTERFACES` 与 `NativeBinderRegistry.INTERFACES` **两个都要改** |

## 硬规则

1. **`binder/` 不得加进 `VM_C_SOURCE_DIRS`** —— 会污染 `libvmpreload.so`，让无 ART 的 fork 子进程加载失败。
2. **不得在热路径推进 `data` 的读写位置后不还原** —— 转发出去的事务会带错长度或错内容。`binder_java.c` 是所有位置改动的唯一责任方。
3. **`NativeBinderInterceptor.onTransact` 的名字、参数顺序、签名不得改** —— native 按三者硬编码缓存 methodID；`gradle/consumer-rules.pro` 已有 keep 规则。
4. **新增拦截接口不需要改 native** —— 只在 `NativeBinderInterceptors.registerAll()` 里加一行 `XxxStub.register()`。native 不认识任何具体接口。
5. **需要「先调真实服务再改写结果」的接口，写法必须是 ask-real 而不是 afterHook** —— 在 `beforeHook` 里用 `NativeCalls` 调一次并把结果作为返回值；不要指望改 `args` 后由 native 转发（转发送的是调用方的原始 Parcel）。`BinderMethodHook` 的 `afterHook()` **已删除**（从无调用点）。
6. **一个 hook 实例只挂一个方法名** —— `BinderMethodHook` 只给 `Object[]`，不给 `Method`。需要方法名（例如 ask-real）的 hook 由注册处的构造参数传入，不能复用一个实例挂多个不同方法。
7. **每个 `register()` 必须自己 `try/catch(Throwable)`** —— 注册期失败面很宽（`Class.forName` 拿不到 @hide 接口、某个 `Parcelable` 的 `CREATOR` 解析不到、厂商 ROM 常量对不上），而代价不对等：一个服务失败只该让它自己没有 hook。
8. **`void` 返回的截断型 hook 必须覆写 `returnsNullResult()` 返回 `true`** —— 否则 `dispatch` 会判成「不拦截」并原样转发。
9. **`BinderMethodHook` 子类必须被 `consumer-rules.pro` 保留** —— 已有
   `-keep class * extends xin.micro.blackbox.client.hook.BinderMethodHook { *; }`（旧的
   `BinderProxy` keep 规则已随该类删除）。

## 延伸阅读

- [02-hook-backend.md](./02-hook-backend.md) — `box_hook_install_request` / inline 后端 / `Slot` 发布语义
- [08-vmcore-and-lsplant.md](./08-vmcore-and-lsplant.md) — `vmcore.c` 的 JNI 入口全集与两个 so 的分工
- [09-xdl.md](./09-xdl.md) — `box_xdl_open` / `box_xdl_sym_export` 为什么不能直接用 `dlsym`
- [../20-java/04-hook-proxies.md](../20-java/04-hook-proxies.md) — 各服务怎么接进来（`register()` 范式、`proxies/` 目录、服务 hook 现状）
- [../20-java/03-hook-framework.md](../20-java/03-hook-framework.md) — `HookManager` 的 6 个注入器 / CheckJNI 硬规则 / 编解码约定
