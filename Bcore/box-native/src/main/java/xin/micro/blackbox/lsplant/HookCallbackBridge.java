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
     * 对于非静态方法，args[0] 是 this 对象。
     * 对于静态方法，没有 this 占位符（即 args[0] 就是第一个真实参数）。
     * 
     * @param args
     * @return
     * @throws Throwable
     */
    @Keep
    public Object callback(Object[] args) throws Throwable {
        if (handle.isStaticMethod()) {
            return callback.onHooked(handle, null, args);
        } else {
            Object receiver = args[0];
            Object[] realArgs = new Object[args.length - 1];
            System.arraycopy(args, 1, realArgs, 0, realArgs.length);
            return callback.onHooked(handle, receiver, realArgs);
        }
    }
}