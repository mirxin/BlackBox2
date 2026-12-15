package xin.micro.blackbox.client.hook.proxies.power;

import android.os.WorkSource;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Power service ({@code power})，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.power.PowerManagerStub}. Rewrites the calling package /
 * worksource and swallows the {@link SecurityException} the framework throws when a vapp tries to
 * acquire a wake lock with a source it does not own.</p>
 *
 * <p><b>AIDL 方法名核对（AOSP 16 / rec）</b>：旧代码里的 {@code acquireWakeLockWithLogging} 只在
 * FUJITSU ROM 存在，rec 的 {@code IPowerManager.aidl} 没有，无法登记，丢弃。</p>
 */
public final class PowerManagerStub {
    private static final String TAG = "PowerManagerStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "android.os.IPowerManager";
    /** ServiceManager 里的名字（{@code Context.POWER_SERVICE}）。 */
    private static final String SERVICE = "power";

    private PowerManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; power hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("wakeUp", new ReplacePkgAndAskHook("wakeUp", false));

            // acquireWakeLock(lock, flags, tag, packageName, ws, historyTag, displayId)：旧实现在
            // 第 3 个 String（sequence=2）上换包名，并清掉 WorkSource。
            ReplacePkgAndAskHook acquire = new ReplacePkgAndAskHook("acquireWakeLock", true);
            acquire.sequence = 2;
            hooks.put("acquireWakeLock", acquire);

            hooks.put("acquireWakeLockWithUid",
                    new ReplacePkgAndAskHook("acquireWakeLockWithUid", true));

            // 旧实现是 ResultStaticMethodHook("updateWakeLockWorkSource", 0) + replaceWorkSource：
            // 不调真实服务，清掉 WorkSource 后直接返回 false（boolean 声明）。
            hooks.put("updateWakeLockWorkSource", new UpdateWakeLockWorkSourceHook());

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register power hooks", t);
        }
    }

    private static void replaceWorkSource(Object[] args) {
        if (args == null) {
            return;
        }
        for (int i = 0; i < args.length; i++) {
            if (args[i] instanceof WorkSource) {
                args[i] = null;
                break;
            }
        }
    }

    /**
     * 换 callingPackage（默认最后一个 String，{@code sequence} 指定时按出现次序换），可选清
     * WorkSource，然后问真实服务；真实服务抛 {@link SecurityException} 时当作成功（截断）。
     */
    static final class ReplacePkgAndAskHook extends BinderMethodHook {
        private final String method;
        private final boolean clearWorkSource;
        /** 0 表示按「最后一个 String」；>0 表示按出现次序（1-based，对齐 replaceSequenceAppPkg）。 */
        int sequence;

        ReplacePkgAndAskHook(String method, boolean clearWorkSource) {
            this.method = method;
            this.clearWorkSource = clearWorkSource;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (sequence > 0) {
                MethodParameterUtils.replaceSequenceAppPkg(args, sequence);
            } else {
                MethodParameterUtils.replaceLastAppPkg(args);
            }
            if (clearWorkSource) {
                replaceWorkSource(args);
            }
            try {
                return NativeCalls.call(SERVICE, method, args);
            } catch (SecurityException e) {
                // 旧实现把 SecurityException 吞成 0（成功）。
                return null;
            } catch (RuntimeException e) {
                throw e;
            } catch (Error e) {
                throw e;
            } catch (Throwable t) {
                throw new RuntimeException(t);
            }
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /** 清 WorkSource 后直接截断（void 方法，不调用真实服务）。 */
    static final class UpdateWakeLockWorkSourceHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            replaceWorkSource(args);
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
