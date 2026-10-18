package xin.micro.blackbox.lsplant;

import androidx.annotation.Keep;

public final class HookCallbackBridge {
    private final HookCallback callback;
    private final HookHandle handle;

    HookCallbackBridge(HookCallback callback, HookHandle handle) {
        this.callback = callback;
        this.handle = handle;
    }

    /**
     * 目标可能是普通方法，也可能是构造方法，两者的参数约定一致：
     * <ul>
     *   <li>非静态方法 / 构造方法：args[0] 是 this 对象（构造方法里就是正在构造的对象），
     *       真实参数从 args[1] 开始；</li>
     *   <li>静态方法：没有 this 占位符，args[0] 就是第一个真实参数。</li>
     * </ul>
     *
     * <p>返回值会原样交给 LSPlant 生成的 hook 方法。构造方法（{@code <init>}）在 ART 里
     * 返回 void，所以这个返回值会被丢弃。</p>
     *
     * @param args 由 LSPlant 注入的参数数组
     * @return {@link HookCallback#onHooked} 的返回值
     * @throws Throwable 回调抛出的任何异常
     */
    @Keep
    public Object callback(Object[] args) throws Throwable {
        if (handle.isStaticMethod()) {
            return callback.onHooked(handle, null, args);
        } else if (args == null || args.length == 0) {
            // 理论上不会发生；防御性处理，避免数组越界把整个 hook 链路打断
            return callback.onHooked(handle, null, args == null ? new Object[0] : args);
        } else {
            Object receiver = args[0];
            Object[] realArgs = new Object[args.length - 1];
            System.arraycopy(args, 1, realArgs, 0, realArgs.length);
            return callback.onHooked(handle, receiver, realArgs);
        }
    }
}
