package xin.micro.blackbox.client.hook.proxies.input;

import android.content.Context;
import android.os.IInterface;
import android.view.inputmethod.EditorInfo;

import java.lang.reflect.Method;

import mirror.android.os.ServiceManager;
import mirror.com.android.internal.view.inputmethod.InputMethodManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceLastUserIdMethodHook;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.input.InputMethodManagerStub} and
 * {@code MethodProxies}.
 *
 * <p>Fixes the user id for input-method enumeration and forces the package name in
 * {@link EditorInfo} to the host package.</p>
 */
public class InputMethodManagerStub extends BinderInvocationStub {

    public InputMethodManagerStub() {
        super(ServiceManager.getService.call(Context.INPUT_METHOD_SERVICE));
    }

    @Override
    protected Object getWho() {
        IInterface service = null;
        Object imm = ProcessCore.getInstance().getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
        if (imm != null && InputMethodManager.mService != null) {
            service = InputMethodManager.mService.get(imm);
        }
        if (service == null && IInputMethodManagerStubAvailable()) {
            service = mirror.com.android.internal.view.IInputMethodManager.Stub.asInterface
                    .call(ServiceManager.getService.call(Context.INPUT_METHOD_SERVICE));
        }
        return service;
    }

    private static boolean IInputMethodManagerStubAvailable() {
        return mirror.com.android.internal.view.IInputMethodManager.Stub.asInterface != null;
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        Object imm = ProcessCore.getInstance().getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
        if (imm != null && InputMethodManager.mService != null) {
            InputMethodManager.mService.set(imm, (IInterface) proxyInvocation);
        }
        replaceSystemService(Context.INPUT_METHOD_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ReplaceLastUserIdMethodHook("getInputMethodList"));
        addMethodHook(new ReplaceLastUserIdMethodHook("getEnabledInputMethodList"));
        addMethodHook(new StartInputOrWindowGainedFocus("startInputOrWindowGainedFocus"));
        addMethodHook(new StartInputOrWindowGainedFocus("startInput"));
        addMethodHook(new StartInputOrWindowGainedFocus("windowGainedFocus"));
    }

    private static final class StartInputOrWindowGainedFocus extends StaticMethodHook {
        private StartInputOrWindowGainedFocus(String name) {
            super(name);
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            int editorInfoIndex = MethodParameterUtils.getIndex(args, EditorInfo.class);
            if (editorInfoIndex != -1 && args[editorInfoIndex] instanceof EditorInfo) {
                ((EditorInfo) args[editorInfoIndex]).packageName =
                        ProcessCore.getInstance().getHostPackageName();
            }
            return super.hook(who, method, args);
        }
    }
}
