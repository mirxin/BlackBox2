package xin.micro.blackbox.client.hook.proxies.context.providers;

import android.os.Build;
import android.os.IInterface;
import android.os.Process;

import java.lang.reflect.Field;
import java.lang.reflect.Method;

import xin.micro.blackbox.client.hook.ClassInvocationStub;
import xin.micro.blackbox.utils.Slog;

import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Created by Milk on 4/8/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class SettingsProviderStub extends ClassInvocationStub implements VContentProvider {
    private static final String TAG = "SettingsProviderStub";
    private IInterface mBase;

    @Override
    public IInterface wrapper(IInterface contentProviderProxy, String appPkg) {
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
                    Field stateField = arg.getClass().getDeclaredField("mAttributionSourceState");
                    stateField.setAccessible(true);
                    Object state = stateField.get(arg);

                    if (state != null) {
                        if (state.getClass().isArray()) {
                            Object[] stateArray = (Object[]) state;
                            for (Object stateItem : stateArray) {
                                replaceAttributionSourceState(stateItem);
                            }
                        } else {
                            replaceAttributionSourceState(state);
                        }
                    }
                } catch (Exception e) {
                    Slog.e(TAG, "Failed to replace AttributionSource: " + e.getMessage(), e);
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

        if (state.getClass().isArray()) {
            Object[] stateArray = (Object[]) state;
            for (Object stateItem : stateArray) {
                replaceAttributionSourceState(stateItem);
            }
            return;
        }

        try {
            Field[] fields = state.getClass().getDeclaredFields();
            for (Field field : fields) {
                field.setAccessible(true);
                String fieldName = field.getName();

                if (fieldName.toLowerCase().contains("uid")) {
                    // 这里必须使用真实进程 UID，才能通过 AttributionSource.enforceCallingUid 的校验
                    field.setInt(state, Process.myUid());
                    Slog.d(TAG, "Replaced UID field: " + fieldName + " = " + field.getInt(state));
                } else if ("packageName".equals(fieldName)) {
                    field.set(state, ProcessCore.getInstance().getHostPackageName());
                    Slog.d(TAG, "Replaced packageName: " + field.get(state));
                } else if ("next".equals(fieldName)) {
                    Object nextState = field.get(state);
                    if (nextState != null) {
                        replaceAttributionSourceState(nextState);
                    }
                } else if (field.getType().isArray()) {
                    Object arrayField = field.get(state);
                    if (arrayField != null && arrayField.getClass().getComponentType() != null) {
                        Object[] array = (Object[]) arrayField;
                        for (Object item : array) {
                            replaceAttributionSourceState(item);
                        }
                    }
                }
            }

            // 验证替换结果
            for (Field field : fields) {
                field.setAccessible(true);
                // Slog.d(TAG, "Field " + field.getName() + " = " + field.get(state));
            }
        } catch (Exception e) {
            Slog.e(TAG, "Failed to replace AttributionSourceState dynamically: " + e.getMessage(), e);
        }
    }

    @Override
    public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
        // asBinder & call
        // Slog.d(TAG, "Invoking method: " + method.getName());
        // if (args != null) {
        //     for (int i = 0; i < args.length; i++) {
        //         Slog.d(TAG, "Arg[" + i + "]: " + args[i]);
        //     }
        // }

        if ("asBinder".equals(method.getName())) {
            return method.invoke(mBase, args);
        }

        if (args != null && args.length > 0) {
            if (Build.VERSION.SDK_INT >= 31) {
                replaceAttributionSource(args);
            } else {
                if (args[0] instanceof String) {
                    args[0] = ProcessCore.getInstance().getHostPackageName();
                }
            }
        }

        try {
            return method.invoke(mBase, args);
        } catch (Throwable e) {
            Throwable cause = e.getCause();
            if (cause instanceof SecurityException) {
                // 某些 ROM 上 settings provider 会严格校验 AttributionSource 的 uid，
                // 这里直接吞掉异常，返回 null，避免在初始化阶段导致宿主崩溃。
                Slog.e(TAG, "Ignored SecurityException in SettingsProviderStub.call: " + cause.getMessage(), cause);
                return null;
            }
            if (cause != null) {
                throw cause;
            }
            throw e;
        }
    }
}
