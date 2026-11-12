
IInjectHook其实没什么高大尚的 只是要求实现一个injectHook() 实际runOnVirtualApplication()这个名字更加适合他
顾名思义 实现了IInjectHook的类可以通过HookManager在虚拟应用jvm空间内容执行代码 执行什么都要自己实现
- ClassInvocationStub <-IInjectHook 通过覆写invoke/proxy来实现一些简单的hook 只能通过控制单例Manager来间接影响下属Object 很多stub基于此
- AppInstrumentation <-IInjectHook 只利用了 "runOnVirtualApplication - injectHook" 来获取Instrumentation 并完成类似onEvent


injectHook由mgr调用
inject由stub实现
