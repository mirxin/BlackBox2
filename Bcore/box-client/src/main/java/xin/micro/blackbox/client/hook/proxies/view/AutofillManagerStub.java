package xin.micro.blackbox.client.hook.proxies.view;

import android.content.ComponentName;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.StubManifest;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Autofill service ({@code autofill})，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.view.AutoFillManagerStub}. The ComponentName is redirected to
 * BlackBox's stub activity (deliberate host-side redirection), session lifecycle entry points get
 * the user id / package rewritten before asking the real service.</p>
 *
 * <p><b>AIDL 方法名核对（AOSP 16 / rec）</b>：{@code IAutoFillManager.aidl} 是 {@code oneway}
 * 接口，旧代码登记的 {@code updateOrRestartSession} 不存在（被拆成
 * {@code restartSession} / {@code updateSession}），这里丢弃。所有登记的方法都是 void，所以
 * {@code returnsNullResult()} 恒为 true。</p>
 */
public final class AutofillManagerStub {
    private static final String TAG = "AutofillManagerStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "android.view.autofill.IAutoFillManager";
    /** ServiceManager 里的名字（{@code Context.AUTOFILL_MANAGER_SERVICE}）。 */
    private static final String SERVICE = "autofill";

    private AutofillManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; autofill hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("startSession", new ReplaceComponentHook("startSession"));
            hooks.put("isServiceEnabled", new ReplaceLastPkgHook("isServiceEnabled"));
            hooks.put("addClient", new ReplaceLastUserIdHook("addClient"));
            hooks.put("removeClient", new ReplaceLastUserIdHook("removeClient"));
            hooks.put("updateSession", new ReplaceLastUserIdHook("updateSession"));
            hooks.put("finishSession", new ReplaceLastUserIdHook("finishSession"));
            hooks.put("cancelSession", new ReplaceLastUserIdHook("cancelSession"));
            hooks.put("setAuthenticationResult",
                    new ReplaceLastUserIdHook("setAuthenticationResult"));
            hooks.put("setHasCallback", new ReplaceLastUserIdHook("setHasCallback"));
            hooks.put("disableOwnedAutofillServices",
                    new ReplaceLastUserIdHook("disableOwnedAutofillServices"));
            hooks.put("isServiceSupported", new ReplaceLastUserIdHook("isServiceSupported"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register autofill hooks", t);
        }
    }

    private static Object callReal(String method, Object[] args) {
        try {
            return NativeCalls.call(SERVICE, method, args);
        } catch (RuntimeException e) {
            throw e;
        } catch (Error e) {
            throw e;
        } catch (Throwable t) {
            throw new RuntimeException(t);
        }
    }

    /** 把最后一个 String（callingPackage）换成宿主包名后问真实服务。 */
    static class ReplaceLastPkgHook extends BinderMethodHook {
        final String method;

        ReplaceLastPkgHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceLastAppPkg(args);
            return callReal(method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /** 把最后一个 user id（虚拟 uid）换成宿主 uid 后问真实服务。 */
    static final class ReplaceLastUserIdHook extends ReplaceLastPkgHook {
        ReplaceLastUserIdHook(String method) {
            super(method);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceLastUserId(args);
            return callReal(method, args);
        }
    }

    /**
     * 把所有 {@link ComponentName} 参数改写成宿主 stub activity（对齐旧
     * {@code ReplaceComponentMethodHook}），同时换调用方包名，然后问真实服务。
     */
    static final class ReplaceComponentHook extends ReplaceLastPkgHook {
        ReplaceComponentHook(String method) {
            super(method);
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null) {
                for (int i = 0; i < args.length; i++) {
                    if (args[i] instanceof ComponentName) {
                        args[i] = new ComponentName(
                                ProcessCore.getInstance().getHostPackageName(),
                                StubManifest.getStubActivity(BClient.getVpid()));
                    }
                }
            }
            return super.beforeHook(args);
        }
    }
}
