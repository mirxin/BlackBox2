package xin.micro.blackbox.client.hook.proxies.persistent_data_block;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/**
 * Persistent data block service ({@code persistent_data_block})，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.persistent_data_block.PersistentDataBlockServiceStub}. Hides the
 * persistent data block (factory reset protection / OEM unlock state) from virtual apps.</p>
 */
public final class PersistentDataBlockServiceStub {
    private static final String TAG = "PersistentDataBlockServiceStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR =
            "android.service.persistentdata.IPersistentDataBlockService";
    /** ServiceManager 里的名字。 */
    private static final String SERVICE = "persistent_data_block";

    private PersistentDataBlockServiceStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; persistent data block hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("write", new ConstantHook(-1));
            hooks.put("read", new ConstantHook(new byte[0]));
            hooks.put("wipe", new ConstantHook(null, true));
            hooks.put("getDataBlockSize", new ConstantHook(0));
            // 旧代码给 getMaximumDataBlockSize 返回 int 0（AIDL 返回 long，会按声明类型回写）。
            hooks.put("getMaximumDataBlockSize", new ConstantHook(0L));
            // setOemUnlockEnabled 在 AIDL 里是 void，截断成功即可；旧代码返回 0 只是占位。
            hooks.put("setOemUnlockEnabled", new ConstantHook(null, true));
            hooks.put("getOemUnlockEnabled", new ConstantHook(Boolean.FALSE));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register persistent data block hooks", t);
        }
    }

    /** 固定返回值；{@code interceptNull} 用于「正确答案就是 null」或 void 方法。 */
    static final class ConstantHook extends BinderMethodHook {
        private final Object result;
        private final boolean interceptNull;

        ConstantHook(Object result) {
            this(result, false);
        }

        ConstantHook(Object result, boolean interceptNull) {
            this.result = result;
            this.interceptNull = interceptNull;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return result;
        }

        @Override
        protected boolean returnsNullResult() {
            return interceptNull;
        }
    }
}
