package xin.micro.blackbox.client.hook.proxies.context;

import android.net.Uri;
import android.os.Build;
import android.os.Process;

import java.lang.reflect.Method;

import mirror.android.content.IContentService;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.server.user.BUserHandle;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Content service ({@code content}).
 *
 * <p>Ported from VirtualBox {@code content/MethodProxies}. BlackBox previously returned 0 for
 * <b>both</b> {@code registerContentObserver} and {@code notifyChange}, so a vapp could never
 * observe real content (e.g. {@code Settings}). Now observers/notifications for <b>real</b>
 * authorities go to the real service (with the target-SDK and user-id fixes VirtualBox applies),
 * while authorities owned by a virtual app stay blocked.</p>
 *
 * <p>VirtualBox registers vapp observers with its server-side {@code VContentService}; BlackBox has
 * no such store, so those remain no-ops.</p>
 */
public class ContentServiceStub extends BinderInvocationStub {

    public ContentServiceStub() {
        super(ServiceManager.getService.call("content"));
    }

    @Override
    protected Object getWho() {
        return IContentService.Stub.asInterface.call(ServiceManager.getService.call("content"));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService("content");
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new RegisterContentObserver());
        addMethodHook(new NotifyChange());
    }

    private static boolean isAppUri(Uri uri) {
        if (uri == null) {
            return false;
        }
        String authority = uri.getAuthority();
        return authority != null
                && BPackageManager.get().resolveContentProvider(authority, 0, BClient.getUserId()) != null;
    }

    private static void replaceFirstUserId(Object[] args) {
        int realUserId = BUserHandle.getUserId(Process.myUid());
        if (realUserId == 0 || args == null) {
            return;
        }
        for (int i = 0; i < args.length; i++) {
            if (args[i] instanceof Integer && (int) args[i] == 0) {
                args[i] = realUserId;
                return;
            }
        }
    }

    private static void replaceLastUserId(Object[] args) {
        int realUserId = BUserHandle.getUserId(Process.myUid());
        if (realUserId == 0 || args == null) {
            return;
        }
        for (int i = args.length - 1; i >= 0; i--) {
            if (args[i] instanceof Integer && (int) args[i] == 0) {
                args[i] = realUserId;
                return;
            }
        }
    }

    static class RegisterContentObserver extends MethodHook {

        @Override
        protected String getMethodName() {
            return "registerContentObserver";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args != null && args.length > 0 && args[0] instanceof Uri && isAppUri((Uri) args[0])) {
                // Virtual app authority: no server-side content store in BlackBox.
                return 0;
            }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N && args != null && args.length >= 5) {
                args[4] = Build.VERSION_CODES.LOLLIPOP_MR1;
            }
            replaceFirstUserId(args);
            return method.invoke(who, args);
        }
    }

    static class NotifyChange extends MethodHook {

        @Override
        protected String getMethodName() {
            return "notifyChange";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Uri uri = null;
            if (args != null && args.length > 0) {
                if (BuildCompat.isR()) {
                    Uri[] uris = args[0] instanceof Uri[] ? (Uri[]) args[0] : null;
                    uri = uris != null && uris.length > 0 ? uris[0] : null;
                } else if (args[0] instanceof Uri) {
                    uri = (Uri) args[0];
                }
            }
            if (uri != null && isAppUri(uri)) {
                return 0;
            }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N && args != null && args.length >= 6) {
                args[5] = Build.VERSION_CODES.LOLLIPOP_MR1;
            }
            replaceLastUserId(args);
            if (BuildCompat.isR()) {
                MethodParameterUtils.replaceLastAppPkg(args);
            }
            return method.invoke(who, args);
        }
    }
}
