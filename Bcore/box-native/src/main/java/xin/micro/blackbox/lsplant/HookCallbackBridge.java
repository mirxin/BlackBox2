package xin.micro.blackbox.lsplant;

import androidx.annotation.Keep;

public final class HookCallbackBridge {
    private static final Object[] EMPTY_ARGS = new Object[0];

    private final HookCallback callback;
    private final HookHandle handle;

    HookCallbackBridge(HookCallback callback, HookHandle handle) {
        if (callback == null) {
            throw new NullPointerException("callback == null");
        }
        if (handle == null) {
            throw new NullPointerException("handle == null");
        }
        this.callback = callback;
        this.handle = handle;
    }

    @Keep
    public Object callback(Object[] args) throws Throwable {
        if (handle.isStaticMethod()) {
            return callback.onHooked(handle, null, args != null ? args : EMPTY_ARGS);
        }
        if (args == null || args.length == 0) {
            return callback.onHooked(handle, null, args != null ? args : EMPTY_ARGS);
        }
        Object receiver = args[0];
        if (args.length == 1) {
            return callback.onHooked(handle, receiver, EMPTY_ARGS);
        }
        Object[] realArgs = new Object[args.length - 1];
        System.arraycopy(args, 1, realArgs, 0, realArgs.length);
        return callback.onHooked(handle, receiver, realArgs);
    }
}
