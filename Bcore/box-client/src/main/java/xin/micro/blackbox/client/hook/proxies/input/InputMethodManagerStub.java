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

/**
 * 输入法服务（{@code IInputMethodManager}），走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.input.InputMethodManagerStub}
 * 与其 {@code MethodProxies}。除了把 user id 改成宿主用户，还要把 {@link EditorInfo} 里的
 * {@code packageName} 换成宿主包名 —— 否则系统按访客包名去查输入法的候选/学习数据时对不上，
 * 部分 ROM 上输入法会直接不响应。</p>
 *
 * <h3>迁移时删掉的东西</h3>
 * <ul>
 *   <li>{@code InputMethodManager.mService.set(imm, proxy)}：不再往系统单例里写反射代理。
 *       那个字段现在装的是<b>真实</b> {@code IInputMethodManager}，拦截发生在更下面的
 *       {@code IPCThreadState::transact}（见 {@code AGENTS_MEMORY} §3.3 的 CheckJNI 分析）。</li>
 *   <li>{@code replaceSystemService(Context.INPUT_METHOD_SERVICE)}：同理不再需要换
 *       {@code ServiceManager.sCache} 里的条目。</li>
 *   <li>{@code getWho()} 里那两条「从 {@code InputMethodManager.mService} 抠真实服务」的兜底：
 *       新模型根本不需要预先拿到服务对象。</li>
 * </ul>
 */
public final class InputMethodManagerStub {
    private static final String TAG = "InputMethodManagerStub";
    /**
     * AIDL 的 {@code DESCRIPTOR}，逐字抄自 {@code IInputMethodManager.aidl}。
     */
    private static final String DESCRIPTOR = "com.android.internal.view.IInputMethodManager";
    /**
     * {@code ServiceManager} 里的名字（{@code Context.INPUT_METHOD_SERVICE}）。
     */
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
            Log.e(TAG, "unable to register input-method hooks", t);
        }
    }

    /**
     * 把最后一个 Integer 参数（userId）从访客 uid 改成宿主的。
     */
    static final class ReplaceLastUserIdHook extends BinderMethodHook {
        private final String method;
        private final ThreadLocal<Boolean> claimed = new ThreadLocal<>();

        ReplaceLastUserIdHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceLastUserId(args);
            final Object result = NativeCalls.callQuietly(SERVICE, method, args);
            // 改写之后必须认领：否则 native 会把<b>未改写</b>的原始参数再转发一遍，改写白做。
            // 这两个方法都返回 List，null 也是合法答案，所以用 ThreadLocal 区分「代问过了」
            // 与「不拦截」（契约 §6.1）。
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

    /**
     * 把参数里 {@link EditorInfo} 的 {@code packageName} 换成宿主包名，再问真实服务。
     */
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
                // 没有 EditorInfo 参数：没什么可改的，不认领，原样转发。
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
