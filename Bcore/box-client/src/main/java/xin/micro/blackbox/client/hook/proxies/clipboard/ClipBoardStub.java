package xin.micro.blackbox.client.hook.proxies.clipboard;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Clipboard service ({@code clipboard})，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.clipboard.ClipBoardStub}. Isolates the clipboard per virtual app
 * by rewriting the calling package to the host package.</p>
 *
 * <p>迁移后不再反射 {@code ClipboardManager.mService} / {@code ClipboardManagerOreo.mService} /
 * {@code sService}，也不再 {@code replaceSystemService}。</p>
 */
public final class ClipBoardStub {
    private static final String TAG = "ClipBoardStub";
    /** AIDL 的 {@code DESCRIPTOR}。 */
    private static final String DESCRIPTOR = "android.content.IClipboard";
    /** ServiceManager 里的名字（{@code Context.CLIPBOARD_SERVICE}）。 */
    private static final String SERVICE = "clipboard";

    private ClipBoardStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; clipboard hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getPrimaryClip", new ReplaceLastPkgHook("getPrimaryClip"));
            hooks.put("setPrimaryClip", new ReplaceLastPkgHook("setPrimaryClip"));
            hooks.put("getPrimaryClipDescription",
                    new ReplaceLastPkgHook("getPrimaryClipDescription"));
            hooks.put("hasPrimaryClip", new ReplaceLastPkgHook("hasPrimaryClip"));
            hooks.put("addPrimaryClipChangedListener",
                    new ReplaceLastPkgHook("addPrimaryClipChangedListener"));
            hooks.put("removePrimaryClipChangedListener",
                    new ReplaceLastPkgHook("removePrimaryClipChangedListener"));
            hooks.put("hasClipboardText", new ReplaceLastPkgHook("hasClipboardText"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register clipboard hooks", t);
        }
    }

    /**
     * 把最后一个 String 参数（调用方包名）换成宿主包名后问真实服务。
     *
     * <p>始终认领：旧实现无论是否发生改写都会调真实服务；void 返回值靠
     * {@code returnsNullResult} 让 native 不重复转发原始参数。</p>
     */
    static final class ReplaceLastPkgHook extends BinderMethodHook {
        private final String method;

        ReplaceLastPkgHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceLastAppPkg(args);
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

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
