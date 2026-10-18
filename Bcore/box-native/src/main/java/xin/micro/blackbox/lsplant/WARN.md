lsplant带领的hook方法仅可用于调试 不应该用于功能

## 构造方法 hook

封装层（LSPlantHook）同时支持 Method 和 Constructor，两者走同一条 lsplant native 链路
（lsplant 的 Hook 接收的是 java.lang.reflect.Executable）。用法：

```java
Constructor<?> ctor = clazz.getDeclaredConstructors()[0];
if (!LSPlantHook.isHooked(ctor)) {
    HookHandle handle = LSPlantHook.hookConstructor(ctor, new HookCallback() {
        @Override
        public Object onHooked(HookHandle h, Object receiver, Object[] args) throws Throwable {
            // receiver 是正在构造的对象，args 是构造参数（不含 this）
            h.invokeOriginal(receiver, args); // 不调用则原构造方法体不会执行
            return null;                      // <init> 返回 void，返回值会被丢弃
        }
    });
}
```

注意：
- 回调发生在原构造方法体执行之前，此时对象字段尚未初始化，回调里不要读它的字段或调用它的实例方法。
- 一个 Constructor 只能 hook 一次，重复 hook 会抛 IllegalStateException，需先 unhookConstructor。
- 想拿到目标对象用 `handle.getTargetConstructor()`，普通方法用 `handle.getTargetMethod()`，
  通用的是 `handle.getMember()`。
