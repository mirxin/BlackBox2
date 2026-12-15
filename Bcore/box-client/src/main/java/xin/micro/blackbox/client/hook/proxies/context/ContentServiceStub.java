package xin.micro.blackbox.client.hook.proxies.context;

import android.net.Uri;
import android.os.Build;
import android.os.Process;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.server.user.BUserHandle;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Content service ({@code content})，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code content/MethodProxies}. Observers/notifications for real
 * authorities are re-asked against the real service (with the target-SDK and user-id fixes),
 * while authorities owned by a virtual app stay blocked (truncated, no real call).</p>
 *
 * <p>迁移后不再写 {@code ServiceManager.sCache}／{@code replaceSystemService}；改参数后问真实
 * 服务走 {@link NativeCalls}（native 侧同接口重入闸门保证不会递归）。</p>
 */
public final class ContentServiceStub {
    private static final String TAG = "ContentServiceStub";
    /** AIDL 的 {@code DESCRIPTOR}（{@code android.content.IContentService}）。 */
    private static final String DESCRIPTOR = "android.content.IContentService";
    /** ServiceManager 里的名字。 */
    private static final String SERVICE = "content";

    private ContentServiceStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; content hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("registerContentObserver", new RegisterContentObserverHook());
            hooks.put("notifyChange", new NotifyChangeHook());
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register content hooks", t);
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

    /** 虚拟包 authority 的 observer 不进真实服务（旧实现返回 0 截断）。 */
    static final class RegisterContentObserverHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof Uri && isAppUri((Uri) args[0])) {
                // void 方法的截断：null + returnsNullResult() == true。
                return null;
            }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N && args != null && args.length >= 5) {
                args[4] = Build.VERSION_CODES.LOLLIPOP_MR1;
            }
            replaceFirstUserId(args);
            return callReal("registerContentObserver", args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /** 虚拟包 authority 的 notify 丢弃；真实 authority 带改写后的参数问真实服务。 */
    static final class NotifyChangeHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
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
                return null;
            }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N && args != null && args.length >= 6) {
                args[5] = Build.VERSION_CODES.LOLLIPOP_MR1;
            }
            replaceLastUserId(args);
            if (BuildCompat.isR()) {
                MethodParameterUtils.replaceLastAppPkg(args);
            }
            return callReal("notifyChange", args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
