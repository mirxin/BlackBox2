package xin.micro.blackbox.client.hook.proxies.context.providers;

import android.os.Binder;
import android.os.Build;
import android.os.IInterface;
import android.os.Process;

import java.lang.reflect.Field;
import java.lang.reflect.Method;

import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.client.hook.ClassInvocationStub;
import xin.micro.blackbox.utils.Slog;

/**
 * Created by Milk on 4/8/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class ContentProviderStub extends ClassInvocationStub implements VContentProvider {
    public static final String TAG = "ContentProviderStub";
    private IInterface mBase;

    public IInterface wrapper(final IInterface contentProviderProxy, final String appPkg) {
        mBase = contentProviderProxy;
        injectHook();
        return (IInterface) getProxyInvocation();
    }

    @Override
    protected Object getWho() {
        return mBase;
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {

    }

    @Override
    protected void onBindMethod() {

    }

    @Override
    public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
        if ("asBinder".equals(method.getName())) {
            return method.invoke(mBase, args);
        }
        
        if (args != null && args.length > 0) {
            // Android 12+ (API 31+) 使用 AttributionSource 代替简单的包名字符串
            if (Build.VERSION.SDK_INT >= 31) {
                replaceAttributionSource(args);
            } else {
                // 低版本 Android 直接替换包名字符串
                if (args[0] instanceof String) {
                    args[0] = ProcessCore.getInstance().getHostPackageName();
                }
            }
        }
        
        try {
            return method.invoke(mBase, args);
        } catch (Throwable e) {
            Throwable cause = e.getCause();
            if (cause != null) {
                throw cause;
            }
            throw e;
        }
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }
    
    /**
     * 替换 AttributionSource 中的包名和 UID 为宿主应用的值
     * Android 12+ 引入了 AttributionSource 来验证调用者身份
     */
    private void replaceAttributionSource(Object[] args) {
        if (args == null || args.length == 0) return;
        
        for (int i = 0; i < args.length; i++) {
            Object arg = args[i];
            if (arg == null) continue;
            
            String className = arg.getClass().getName();
            if ("android.content.AttributionSource".equals(className)) {
                try {
                    // 获取 AttributionSourceState 字段
                    Field stateField = arg.getClass().getDeclaredField("mAttributionSourceState");
                    stateField.setAccessible(true);
                    Object state = stateField.get(arg);
                    
                    if (state != null) {
                        // 修改 uid 为宿主应用的 uid
                        Field uidField = state.getClass().getDeclaredField("uid");
                        uidField.setAccessible(true);
                        uidField.setInt(state, Process.myUid());
                        
                        // 修改 packageName 为宿主应用的包名
                        Field pkgField = state.getClass().getDeclaredField("packageName");
                        pkgField.setAccessible(true);
                        pkgField.set(state, ProcessCore.getInstance().getHostPackageName());
                        
                        // 递归处理 next AttributionSource（如果存在链式调用）
                        try {
                            Field nextField = state.getClass().getDeclaredField("next");
                            nextField.setAccessible(true);
                            Object nextState = nextField.get(state);
                            if (nextState != null) {
                                replaceAttributionSourceState(nextState);
                            }
                        } catch (NoSuchFieldException ignored) {
                        }
                    }
                } catch (Exception e) {
                    Slog.e(TAG, "Failed to replace AttributionSource: " + e.getMessage());
                }
                break;
            }
        }
    }
    
    /**
     * 递归替换 AttributionSourceState 中的身份信息
     */
    private void replaceAttributionSourceState(Object state) {
    if (state == null) return;

    // 处理数组情况：AttributionSourceState.next 是数组类型
    if (state.getClass().isArray()) {
        Object[] array = (Object[]) state;
        for (Object item : array) {
            if (item != null) {
                replaceAttributionSourceState(item);
            }
        }
        return;
    }

    try {
        // 修改 uid
        Field uidField = state.getClass().getDeclaredField("uid");
        uidField.setAccessible(true);
        uidField.setInt(state, Process.myUid());

        // 修改 packageName
        Field pkgField = state.getClass().getDeclaredField("packageName");
        pkgField.setAccessible(true);
        pkgField.set(state, ProcessCore.getInstance().getHostPackageName());

        // 递归处理 next
        try {
            Field nextField = state.getClass().getDeclaredField("next");
            nextField.setAccessible(true);
            Object nextState = nextField.get(state);
            if (nextState != null) {
                replaceAttributionSourceState(nextState);
            }
        } catch (NoSuchFieldException ignored) {
        }
    } catch (Exception e) {
        Slog.e(TAG, "Failed to replace AttributionSourceState: " + e.getMessage());
    }
}
}
