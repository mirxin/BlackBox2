package xin.micro.blackbox.client.hook.proxies.input;

import android.util.Log;
import android.view.inputmethod.EditorInfo;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/** IInputMethodManager: rewrites user id and EditorInfo.packageName to the host identity. */
public final class InputMethodManagerStub {
    private static final String TAG = "InputMethodManagerStub";
    private static final String DESCRIPTOR = "com.android.internal.view.IInputMethodManager";
    private static final String SERVICE = "input_method";

    private InputMethodManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; input-method hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getInputMethodList", new ReplaceLastUserIdHook("getInputMethodList"));
            hooks.put("getEnabledInputMethodList",
                    new ReplaceLastUserIdHook("getEnabledInputMethodList"));
            hooks.put("startInputOrWindowGainedFocus",
                    new EditorInfoPkgHook("startInputOrWindowGainedFocus"));
            hooks.put("startInput", new EditorInfoPkgHook("startInput"));
            hooks.put("windowGainedFocus", new EditorInfoPkgHook("windowGainedFocus"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register input-method hooks", t);
        }
    }

    /** Replaces the last Integer argument (userId) and asks the real service. */
    static final class ReplaceLastUserIdHook extends BinderMethodHook {
        private final String method;

        ReplaceLastUserIdHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceLastUserId(args);
            return NativeCalls.callQuietly(SERVICE, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /** Rewrites EditorInfo.packageName and asks the real service; unclaimed when absent. */
    static final class EditorInfoPkgHook extends BinderMethodHook {
        private final String method;
        private final ThreadLocal<Boolean> claimed = new ThreadLocal<>();

        EditorInfoPkgHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            claimed.remove();
            final int index = MethodParameterUtils.getIndex(args, EditorInfo.class);
            if (index == -1 || !(args[index] instanceof EditorInfo)) {
                return null;
            }
            ((EditorInfo) args[index]).packageName =
                    ClientCore.getInstance().getHostPackageName();
            final Object result = NativeCalls.callQuietly(SERVICE, method, args);
            if (result == null) {
                claimed.set(Boolean.TRUE);
            }
            return result;
        }

        @Override
        protected boolean returnsNullResult() {
            final Boolean hit = claimed.get();
            claimed.remove();
            return Boolean.TRUE.equals(hit);
        }
    }
}
