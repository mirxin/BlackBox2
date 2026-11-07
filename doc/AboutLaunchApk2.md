# 启动访客 App 的完整调用栈

目标：说明 `BClient.initProcess(ClientConfig)` 是怎么被调用的。
结论：**全局只有一个调用点** —— `StubContentProvider.call("_VM_|_init_process_")`；
发起方是 `:black` 服务端进程里的 `BProcessManager.initProcessL`（反向 bind `:pN` 进程的
stub provider），而 `initProcessL` 只在某个 guest 进程**第一次**需要被创建时执行一次。

约定：
- `Host` = 宿主包名（如 `xin.micro.blackboxa64`）；
- `:pN` = 虚拟进程用的 stub 进程（Manifest 里注册了 `:p0` .. `:p99`）；
- `:black` = `@string/black_box_service_name`，承载所有 BB binder 服务（AMS/PMS/...）。

---

## 0. 全链路总览（自顶向下）

```
[Main 进程] 用户点图标
BlackBoxCore.launchApk(pkg, userId)                                  Bcore/src/main/java/xin/micro/blackbox/BlackBoxCore.java:213
 └─ getBActivityManager().startActivity(launchIntent, userId)        BlackBoxCore.java:218
     └─ BActivityManager.startActivity(intent, userId)               box-client/.../client/managers/BActivityManager.java:54
         └─ (binder)

[ :black 进程]
IBActivityManagerService.startActivity(intent, userId)               Bcore/src/main/java/xin/micro/blackbox/server/am/BActivityManagerService.java:419
 └─ runWithStackLocked(...)                                          BActivityManagerService.java:420
     └─ ActivityStack.startActivityLocked(userId, intent, ...)       Bcore/src/main/java/xin/micro/blackbox/server/am/ActivityStack.java:180
         ├─ BPackageManagerService 解析出 ActivityInfo               ActivityStack.java:184
         ├─ 复用 task / 新 task 分支（launchMode）                    ActivityStack.java:213
         └─ startActivityInNewTaskLocked(...)                        ActivityStack.java:249 / :410
             └─ startActivityProcess(userId, intent, info, record, uid)   ActivityStack.java:413 → :401
                 └─ BProcessManager.startProcessIfNeedLocked(
                        pkg, proc, userId, -1, callingUid, callingPid)       ActivityStack.java:403
                     └─ BProcessManager.java:65
                         ├─ 复用已有 ProcessRecord（等 initLock.block()）     BProcessManager.java:79-88
                         ├─ 分配 vpid = getUsingVPidL()                      BProcessManager.java:89
                         ├─ 登记 mProcessMap / mPidsSelfLocked               BProcessManager.java:102-103
                         └─ if (!initProcessL(app))                          BProcessManager.java:105
                             └─ BProcessManager.initProcessL(record)         BProcessManager.java:165
                                 └─ ProviderCall.callSafely(               BProcessManager.java:170
                                        record.getProviderAuthority(),       // <Host>.stub_content_provider_<vpid>
                                        "_VM_|_init_process_", null, bundle)
                                     └─ ContentProviderCompat.call(...)     box-share/.../utils/provider/ProviderCall.java:31
                                         └─ client.call(method, arg, extras) box-share/.../utils/compat/ContentProviderCompat.java:44
                                             │  ★ 系统此时才 fork 出 :pN 进程，
                                             │    并 attach content://<Host>.stub_content_provider_N
                                             ▼

[ :pN 进程]（刚被系统创建）
StubContentProvider$StubContentProviderP{N}.call(                    box-client/.../client/stub/StubContentProvider.java:32
        "_VM_|_init_process_", arg, extras)
 ├─ extras.setClassLoader(ClientConfig.class.getClassLoader())        StubContentProvider.java:35
 ├─ extras.getParcelable("_VM_|_client_config_")                      StubContentProvider.java:36
 ├─ BClient.getClient().initProcess(clientConfig)      ★ 唯一调用点    StubContentProvider.java:37
 └─ BundleCompat.putBinder(bundle, "_VM_|_client_", BClient.getClient())  StubContentProvider.java:40
        ↑ 返回给 :black

[ :black 进程] 回到 initProcessL
 ├─ BundleCompat.getBinder(init, "_VM_|_client_")                     BProcessManager.java:171
 ├─ client == null || !client.isBinderAlive() → return false          BProcessManager.java:172
 └─ attachClientL(record, client)                                     BProcessManager.java:175 → :179
     ├─ IBClient.Stub.asInterface(client)                             BProcessManager.java:180
     ├─ client.linkToDeath(...)  // 死因 → GuestExitReport → onProcessDie   BProcessManager.java:186
     ├─ app.client = ivClient / app.appThread = ...                    BProcessManager.java:200-205
     └─ app.initLock.open()   // 唤醒 BProcessManager.java:83 处阻塞的并发调用者   BProcessManager.java:206
```

`initProcessL` 返回后 `startActivityProcess` 才用 `targetApp.vpid` 拼 stub Intent，
所以 stub 进程里执行 `StubActivity` 时 `ClientConfig` 一定已就绪。

---

## 1. stub Intent 的落地：从 `:black` 到 `:pN`

```
ActivityStack.startActivityProcess                     ActivityStack.java:401
 ├─ new StubActivityRecord(userId, info, intent, record.id)      ActivityStack.java:402
 ├─ startProcessIfNeedLocked(...) → targetApp（vpid）            ActivityStack.java:403
 └─ getStartStubActivityIntentInner(intent, vpid, ...)           ActivityStack.java:407 → :533
     ├─ ComponentName(Host, StubManifest.getStubActivity(vpid))   ActivityStack.java:554-558
     │      = "xin.micro.blackbox.client.stub.StubActivity$P<vpid>"
     └─ StubActivityRecord.saveStub(shadow, intent, info, recordId, userId)   ActivityStack.java:559
```

之后两条发起方式：
- `startActivityInNewTaskLocked` → `ProcessCore.getContext().startActivity(shadow)`（跨进程交给系统）   `ActivityStack.java:420`
- `startActivityInSourceTask` → `realStartActivityLocked(appThread, ...)` 直接投递到已有进程的 appThread   `ActivityStack.java:435 → :457`

系统侧：`StubActivity$P<vpid>` 在 Manifest 里声明为 `android:process=":pN"`（[Bcore/src/main/AndroidManifest.xml:418](../Bcore/src/main/AndroidManifest.xml) 起，P0..P99），
于是系统 fork/复用 `:pN` 进程。

---

## 2. `:pN` 进程内的两次初始化

```
:pN 进程启动
BlackBoxCore.doAttachBaseContext(context)                    Bcore/src/main/java/xin/micro/blackbox/BlackBoxCore.java:145
 ├─ ProcessCore.instance.init(context) → ProcessType.BAppClient        BlackBoxCore.java:152-153
 └─ if (mProcessType == ProcessType.BAppClient)                        BlackBoxCore.java:181
     ├─ ClientMain.getInstance().init()                                BlackBoxCore.java:186
     │   └─ VMCore.load(); VMCore.fakeBuild(); Loader.hookLog();
     │      PluginManager.loadPlugins(...)              box-client/.../client/ClientMain.java:19-36
     └─ HookManager.get().init()   // 装 ActivityManagerStub 等          BlackBoxCore.java:187
```

注意：**进程被创建 ≠ `BClient.initProcess` 被调用**。`:pN` 可能是系统为满足
`content://…stub_content_provider_N` 的 `call()` 而 fork 的，那时 `BClient.clientConfig`
仍为 null，必须先由 `:black` 完成 `_VM_|_init_process_` 交互。

```
StubActivity.onCreate(savedInstanceState)                  box-client/.../client/stub/StubActivity.java:26
 ├─ finish()                                                  StubActivity.java:29
 ├─ HookManager.get().checkEnv(HCallbackStub.class)           StubActivity.java:31
 └─ StubActivityRecord.create(getIntent()).mTarget → startActivity(target)   StubActivity.java:34-38
                    ↓
HCallbackStub.handleMessage                                   box-client/.../client/hook/proxies/app/HCallbackStub.java:66
   （EXECUTE_TRANSACTION 分支 :79，LAUNCH_ACTIVITY 分支 :91）
 └─ handleLaunchActivity(clientTransaction)                  HCallbackStub.java:184
     ├─ StubActivityRecord.create(intent) → activityInfo      HCallbackStub.java:209-210
     ├─ if (BClient.getClientConfig() == null)                HCallbackStub.java:212
     │    └─ BActivityManager.restartProcess(pkg, proc, userId)  HCallbackStub.java:213
     │         └─ (binder) IBActivityManagerService.restartProcess   BActivityManagerService.java:414
     │             └─ BProcessManager.restartProcess          BProcessManager.java:136
     │                 ├─ 已有 ProcessRecord → return           BProcessManager.java:139-141
     │                 ├─ vpid = parseVPid(进程名 ":pN")        BProcessManager.java:145-146
     │                 └─ startProcessIfNeedLocked(...)        BProcessManager.java:147   ← 又回到 §0
     │       （补登记完成后 return true，消息被重投，下一轮进 bind 分支）
     ├─ if (!BClient.getClient().isInit())                   HCallbackStub.java:217
     │    └─ BClient.bindApplication(pkg, proc)              HCallbackStub.java:218
     ├─ IActivityManager.getTaskForActivity(...)             HCallbackStub.java:223
     ├─ IActivityManager.setRequestedOrientation(...)        HCallbackStub.java:228
     ├─ BActivityManager.onActivityCreated(taskId, token, recordId)  HCallbackStub.java:234
     └─ LaunchActivityItem.mIntent/mInfo ← 访客真实 intent/ActivityInfo   HCallbackStub.java:237-239
```

`bindApplication` 内部（[BClient.java:268](../Bcore/box-client/src/main/java/xin/micro/blackbox/client/BClient.java)）：
不在主线程时 post 到主 Looper 并 `ConditionVariable.block()` 等完成，随后 `handleBindApplication`
才真正 load guest APK / 实例化 Application。

---

## 3. 触发 `startProcessIfNeedLocked` 的全部 6 个入口

从 `startProcessIfNeedLocked`（[BProcessManager.java:65](../Bcore/src/main/java/xin/micro/blackbox/server/BProcessManager.java)）往下完全一致，
区别只在栈顶：

| # | 栈顶 | 位置 |
|---|---|---|
| 1 | 启动访客 Activity | `ActivityStack.startActivityProcess` — ActivityStack.java:403 |
| 2 | startService / bindService | `ActiveServices.startProcessIfNeed` — ActiveServices.java:216 |
| 3 | 调度 JobService | `BJobManagerService.ensureProcessRecord` — BJobManagerService.java:104 |
| 4 | 访客访问自己的 ContentProvider | `BActivityManagerService.acquireContentProviderClient` — BActivityManagerService.java:123 |
| 5 | 客户端主动申请 ClientConfig | `BActivityManagerService.initProcess`（AIDL）— BActivityManagerService.java:405 |
| 6 | 进程被系统直接拉起，补登记 | `BProcessManager.restartProcess` — BProcessManager.java:136 |

入口 5 的客户端链路：

```
ActivityManagerStub$GetContentProvider.hook                box-client/.../hook/proxies/am/ActivityManagerStub.java:218
 └─ BActivityManager.get().initProcess(pkg, proc, userId)  ActivityManagerStub.java:257
     └─ BActivityManager.initProcess                       BActivityManager.java:37
         └─ (binder) IBActivityManagerService.initProcess   BActivityManagerService.java:405
```

`clientConfig.vpid != BClient.getVPid()` 时改走
`BActivityManager.acquireContentProviderClient(providerInfo)`（ActivityManagerStub.java:258-259），
并把 authority 换成 `StubManifest.getStubAuthorities(vpid)`。

---

## 4. `ClientConfig` 内容与投递

```
ProcessRecord.getClientConfig()                              Bcore/src/main/java/xin/micro/blackbox/server/ProcessRecord.java:72
 → packageName / processName / vpid / vuid / uid / userId / token(=ProcessRecord, Binder) / baseVUid
ProcessRecord.getProviderAuthority()                          ProcessRecord.java:68
 → StubManifest.getStubAuthorities(vpid)                      box-client/.../client/StubManifest.java:31
 → "<Host>.stub_content_provider_<vpid>"
```

Bundle key：`_VM_|_client_config_`（下行）、`_VM_|_client_`（上行 binder）。
`ProviderCall.callSafely` 默认 5 次重试（ProviderCall.java:24），每次重试都重新 `acquire`
provider client —— 这样会重新经过 system_server 的 `getContentProvider`，把承载 provider
的 `:black` 重新算进可感知 oom_adj，从而解冻 Android 11+ Cached Apps Freezer 冻结的进程。

---

## 5. 时序要点 / 易踩坑

1. **`:pN` 进程的首次创建几乎总是由 `:black` 发起的 `_VM_|_init_process_` 触发**，
   而不是由系统 startActivity 触发：`startActivityProcess` 在拼 stub Intent 之前
   就已经同步完成了 `startProcessIfNeedLocked`。
2. `initProcess` 里 `if (this.clientConfig != null) throw new RuntimeException("reject init process: ...")`
   —— 一个进程只允许被 attach 一次。这也是为什么入口 6 必须先判 `getClientConfig() == null`。
3. `initLock` 是这条链的并发闸门：`BProcessManager.java:83` 的 `block()` 与
   `BProcessManager.java:206` 的 `open()` 成对，保证多个调用者同时要求启动同一 guest
   进程时只有一个真正走 `initProcessL`。
4. `initProcessL` 返回 false 时，`startProcessIfNeedLocked` 会把刚登记的
   `vProcess` / `mPidsSelfLocked` 回滚（BProcessManager.java:106-110），上层
   `ActivityStack` 抛 `Unable to create process`（ActivityStack.java:405）。
5. `BClient.initProcess` 里的 `VMCore.load()`（BClient.java:151，
   源码注释 `// wtf??? 这个应该不被加载的`）是重复调用：`ClientMain.init()`
   （ClientMain.java:22）在 `doAttachBaseContext` 阶段已对 `ProcessType.BAppClient`
   执行过一次。
