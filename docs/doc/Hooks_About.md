> **历史笔记（早期版本）。** `ClassInvocationStub` 已随「全量 dynamic proxy → native binder」
> 迁移删除；`IInjectHook` 仍在，但 `HookManager` 里只剩 6 个非 binder 注入器
> （`HCallbackStub` / `AppInstrumentation` / `PermissionCacheCompat` / `LockSettingsStub` /
> `SystemUpdateStub` / `WifiScannerStub`）。现行 hook 写法见
> [docs/struct/30-native/10-binder-interception.md](../struct/30-native/10-binder-interception.md)。
> 下文原样保留，仅作历史记录。

IInjectHook其实没什么高大尚的 只是要求实现一个injectHook() 实际runOnVirtualApplication()这个名字更加适合他
顾名思义 实现了IInjectHook的类可以通过HookManager在虚拟应用jvm空间内容执行代码 执行什么都要自己实现
- ClassInvocationStub <-IInjectHook 通过覆写invoke/proxy来实现一些简单的hook 只能通过控制单例Manager来间接影响下属Object 很多stub基于此
- AppInstrumentation <-IInjectHook 只利用了 "runOnVirtualApplication - injectHook" 来获取Instrumentation 并完成类似onEvent


injectHook由mgr调用
inject由stub实现
