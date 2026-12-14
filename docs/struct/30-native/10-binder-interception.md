# 10 · binder 拦截（native 取代 java.lang.reflect.Proxy）

> 本文讲 `Bcore/box-native/src/main/jni/binder/` 与它在 Java 侧的半边（`client/hook/NativeBinderInterceptor`、`NativeBinderRegistry`、`hook/binder/NativeBinderInterceptors`）。核心结论：**框架 AIDL 调用改在 native 的 `IPCThreadState::transact` 上拦截，不再需要 `java.lang.reflect.Proxy`，也不改动 `ServiceManager.sCache`**。
>
> 已迁完的接口：`IDeviceIdentifiersPolicyService`（`NativeBinderInterceptors`）、**整个 `IPackageManager`**
> （`proxies/pm/PackageManagerStub`，约 64 个方法）。它原先是 `LitePackageManagerStub`
> （继承 `BinderInvocationStubX`、走 reflect.Proxy），迁移后**沿用 `PackageManagerStub` 这个
> 类名**（旧的重名 `@Deprecated` 空壳已删）；`BinderInvocationStubX` / `ReplaceBinderHooks` /
> `ResultBinderHook` 因不再有用户一并删除。

## 为什么要换掉动态代理

`BinderInvocationStub` 那一套的链路是：把 `java.lang.reflect.Proxy` 造出来的「假 `IInterface`」塞回 `ServiceManager.sCache`，靠 `queryLocalInterface()` 让 `IInterface.Stub.asInterface()` 返回它。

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
| **能力：可以先取真实结果再加工** | `binder_hook.c` 有重入守卫：同一描述符已在本线程处理中时，嵌套 `transact` 直通系统服务。hook 因此在 `beforeHook` 里就能拿到真实结果并合并，不需要 afterHook（`proxies/pm/PackageManagerStub` 的列表类 hook 就是这么做的） |

装的是 **inline hook**（`force_inline = true`）：`transact` 的调用点遍布 libbinder 自己以及每个直接持有 `IPCThreadState` 的库，PLT/GOT 腿只改「调用者自己的」GOT 槽，覆盖不到。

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
| `client/hook/NativeBinderRegistry.java` | 描述符 → `Interface`（含 `code → 方法名` 与 `方法名 → Method` 两张冻结表），定长数组无锁读 |
| `client/hook/binder/NativeBinderInterceptors.java` | 走 native 拦截的接口登记处（目前 `IDeviceIdentifiersPolicyService`） |

`AidlParcelCodec.decodeArgs` / `writeResult` **原样复用**：native 侧已经把 `data` 的读写位置推进到 `argsOffset`，Java 侧直接 `decodeArgs`，不需要任何 `enforceInterface` 或跳过信封的逻辑。

`code → 方法名` 靠反射 `$Stub` 与接口上的 `TRANSACTION_*` 常量建立（两个类都扫，同名冲突以接口那份为准），构造时冻结，binder 线程上不再碰反射查找。

### 一条 hook 的完整例子

```java
Map<String, BinderMethodHook> hooks = new HashMap<>();
hooks.put("getSerialForPackage", new BinderMethodHook() {
    @Override
    protected Object beforeHook(Object[] args) {
        return Md5Utils.md5(ProcessCore.getInstance().getHostPackageName());
    }
});
NativeBinderRegistry.register(new NativeBinderRegistry.Interface(
        "android.os.IDeviceIdentifiersPolicyService", interfaceClass, hooks));
```

对应的旧实现 `DeviceIdentifiersPolicyStub`（继承 `BinderInvocationStub`、把 proxy 塞进 `sCache`）已删除。

## JNI 入口

`vmcore.c` 新增三个（详见 [08-vmcore-and-lsplant.md](./08-vmcore-and-lsplant.md)）：

| 符号 | 职责 |
|---|---|
| `native_initBinderInterceptor()` | attach Java 桥 + 装 hook。**必须在 Java 线程上调**（`FindClass` 用调用线程的 ClassLoader） |
| `native_registerBinderInterface(String)` | 登记描述符 |
| `native_binderStats()` | `long[4]`：`{transacts, parsed, matched, intercepted}`，未安装返回 null |

`HookManager.init()` 的第一行就是 `NativeBinderInterceptors.install()`，早于任何 `BinderInvocationStub`。

## 排查表

| 现象 | 看什么 |
|---|---|
| 登记了但完全没生效 | `NativeBinderInterceptor.dumpStats()`：`transacts` 是否在涨（不涨 = hook 没装上，看启动日志 `binder: ...`） |
| `parsed` 远小于 `transacts` | 大部分事务不是 AIDL 信封（RPC / 手写 Parcel），正常 |
| `matched < parsed` | 描述符字符串与 AIDL 的 `DESCRIPTOR` 不一致，或 `register` 失败（看 `NativeBinderRegistry` 日志） |
| `intercepted < matched` | Java 侧没认领：`code` 不认识、`decodeArgs` 失败（编码变体对不上）、或 `hook.isEnable()` 为 false |
| hook 生效但值不对 | `beforeHook` 返回 null 且未覆写 `returnsNullResult()` 时本层无能为力（没有目标 binder 可转发），会退回直通 |
| 需要合并真实结果 | hook 自己调真实服务：`ServiceManager.getService("...")` → `$Stub.asInterface` → 直接 invoke。重入守卫保证这次嵌套调用直通系统服务，不会回到 hook 表 |
| 启动日志 `Parcel.obtain(long) is not accessible` | 非 SDK 接口限制没解除。`BlackBoxCore.doAttachBaseContext()` 里的 `HiddenApiBypass.addHiddenApiExemptions("")` 必须早于本模块 |

## 硬规则

1. **`binder/` 不得加进 `VM_C_SOURCE_DIRS`** —— 会污染 `libvmpreload.so`，让无 ART 的 fork 子进程加载失败。
2. **不得在热路径推进 `data` 的读写位置后不还原** —— 转发出去的事务会带错长度或错内容。`binder_java.c` 是所有位置改动的唯一责任方。
3. **`NativeBinderInterceptor.onTransact` 的名字、参数顺序、签名不得改** —— native 按三者硬编码缓存 methodID；`gradle/consumer-rules.pro` 已有 keep 规则。
4. **新增拦截接口不需要改 native** —— 只在 `NativeBinderInterceptors` 里登记。native 不认识任何具体接口。
5. **需要「先调真实服务再改写结果」的接口照样能迁，但写法必须是 ask-real 而不是 afterHook** —— 在 `beforeHook` 里经 `ServiceManager` 取真实 binder 再调一次并把结果作为返回值；不要指望改 `args` 后由 native 转发（转发送的是调用方的原始 Parcel）。
6. **一个 hook 实例只挂一个方法名** —— `BinderMethodHook` 只给 `Object[]`，不给 `Method`。需要方法名（例如 ask-real）的 hook 由注册处传入，不能复用一个实例挂多个不同方法。

## 延伸阅读

- [02-hook-backend.md](./02-hook-backend.md) — `box_hook_install_request` / inline 后端 / `Slot` 发布语义
- [08-vmcore-and-lsplant.md](./08-vmcore-and-lsplant.md) — `vmcore.c` 的 JNI 入口全集与两个 so 的分工
- [09-xdl.md](./09-xdl.md) — `box_xdl_open` / `box_xdl_sym_export` 为什么不能直接用 `dlsym`
- [../20-java/04-hook-proxies.md](../20-java/04-hook-proxies.md) — `BinderInvocationStub` / `BinderInvocationStubX` / CheckJNI 硬规则
