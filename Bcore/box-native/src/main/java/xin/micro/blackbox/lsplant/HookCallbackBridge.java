package xin.micro.blackbox.lsplant;

import androidx.annotation.Keep;

public final class HookCallbackBridge {
    private final HookCallback callback;
    private final HookHandle handle;

    HookCallbackBridge(HookCallback callback, HookHandle handle) {
        this.callback = callback;
        this.handle = handle;
    }

    @Keep
    public Object callback(Object[] args) throws Throwable {
        // receiver 由 native 层通过 args 约定传入，或由 handle 内部记录；
        // 这里先只处理 args，receiver 用 null（见下方 LSPlantHook 说明）
        return callback.onHooked(handle, null, args);
    }
}