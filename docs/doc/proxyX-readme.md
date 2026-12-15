# About This

> **⚠️ 这篇是历史存档。** 它讲的 `proxyX` / `BinderInvocationStubX`（拦 `transact()` 按
> `code → 方法名` 做 hook 的 Java 级 binder 代理）**已删除**：`IPackageManager` 迁到 native
> binder 拦截后，`BinderInvocationStubX` 连同 `ReplaceBinderHooks` / `ResultBinderHook` 一起删掉；
> 随后全部 62 个服务 stub 也都迁走了，`BinderInvocationStub` / `ClassInvocationStub` /
> `InvocationBridgeBinder` / `BinderProxy` / `MethodHook` / `hook/base/**` 同样删除。
> 现行做法见 [docs/struct/30-native/10-binder-interception.md](../struct/30-native/10-binder-interception.md)。
> 下文原样保留。

直接说了 这里的代码**不能**hook全部类 偏向hook单例的东西 别的东西hook方法自己实现

很大程度上 ,
你可以理解client就是寄生在虚拟应用的那一部分 hook各种东西 导向我们的service



09-27 11:17:48.386  6791  6791 I CoreApp : EVENT: ClientMain
09-27 11:17:48.393  6791  6804 E BClient : EVENT: Client Init Process
09-27 11:17:48.506  6791  6791 I CoreApp : EVENT: handleBindApplication
