package xin.micro.blackbox.client.hook.proxies.context.providers;

import android.os.Build;
import android.os.Bundle;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Process;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

import mirror.android.providers.Settings;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.ClassInvocationStub;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.Slog;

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

    // SettingsProvider 的 call 协议常量（对应 android.provider.Settings 中的 CALL_METHOD_*）
    private static final String KEY_VALUE = "value";                       // NameValueTable.VALUE
    private static final String KEY_USER = "_user";                        // CALL_METHOD_USER_KEY
    private static final String KEY_FLAGS = "_flags";                      // CALL_METHOD_FLAGS_KEY
    private static final String KEY_SET_ALL_RESULT = "config_set_all_return"; // KEY_CONFIG_SET_ALL_RETURN
    private static final int SET_ALL_RESULT_SUCCESS = 1;                   // Settings.SET_ALL_RESULT_SUCCESS

    /**
     * 虚拟 settings 存储。
     * 虚拟应用没有真实的 WRITE_SETTINGS 权限，直接转发给系统 provider 会被以
     * SecurityException 拒绝；这里把写入拦截在容器内部，保证应用自身读写一致。
     */
    private static final Map<String, String> sVirtualSettings =
            Collections.synchronizedMap(new HashMap<String, String>());

    private static final Object NOT_HANDLED = new Object();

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
     * 判断字符串是否是 SettingsProvider 的 call 命令。
     * 命令形如 GET_system / PUT_system / DELETE_secure / SET_ALL_config 等。
     * 用户传入的 settings key 也可能以这些前缀开头，但命令参数总是排在 key 之前，
     * 因此扫描到的第一个匹配项一定是命令本身。
     */
    private static boolean isSettingsCommand(String value) {
        return value.startsWith("GET_") || value.startsWith("PUT_")
                || value.startsWith("DELETE_") || value.startsWith("SET_ALL_")
                || value.startsWith("RESET_") || value.startsWith("LIST_");
    }

    private static String namespaceOf(String command) {
        int index = command.indexOf('_');
        return index < 0 ? command : command.substring(index + 1);
    }

    /**
     * 以 虚拟应用包名 + 命名空间 + 用户 + key 作为存储键，实现应用间隔离。
     */
    private static String storeKey(String namespace, String name, int userId) {
        return getScope() + "|" + namespace + "|" + userId + "|" + name;
    }

    private static String getScope() {
        try {
            String pkg = BClient.getVPackageName();
            if (pkg != null) {
                return pkg;
            }
        } catch (Throwable ignored) {
        }
        try {
            return ProcessCore.getInstance().getHostPackageName() + ":" + Process.myPid();
        } catch (Throwable ignored) {
            return "unknown:" + Process.myPid();
        }
    }

    /**
     * 拦截并本地处理 settings 的读写命令。
     *
     * @return 处理后的返回值；返回 {@link #NOT_HANDLED} 表示需要继续交给系统 provider。
     */
    private Object handleSettingsCall(Object[] args) {
        int cmdIndex = -1;
        String command = null;
        for (int i = 0; i < args.length; i++) {
            Object arg = args[i];
            if (arg instanceof String && isSettingsCommand((String) arg)) {
                cmdIndex = i;
                command = (String) arg;
                break;
            }
        }
        if (command == null) {
            return NOT_HANDLED;
        }

        String name = null;
        if (cmdIndex + 1 < args.length && args[cmdIndex + 1] instanceof String) {
            name = (String) args[cmdIndex + 1];
        }

        Bundle extras = null;
        for (Object arg : args) {
            if (arg instanceof Bundle) {
                extras = (Bundle) arg;
                break;
            }
        }

        String namespace = namespaceOf(command);
        int userId = extras != null ? extras.getInt(KEY_USER, BClient.getUserId())
                : BClient.getUserId();

        // Config 的批量写入（Android 14+）
        if ("SET_ALL_config".equals(command)) {
            applySetAllConfig(extras, userId);
            Bundle result = new Bundle();
            result.putInt(KEY_SET_ALL_RESULT, SET_ALL_RESULT_SUCCESS);
            return result;
        }

        // 写入：保存到虚拟存储并返回成功，不再请求系统 provider
        if (command.startsWith("PUT_")) {
            if (name != null) {
                sVirtualSettings.put(storeKey(namespace, name, userId),
                        extras != null ? extras.getString(KEY_VALUE) : null);
                invalidateSettingCache(namespace, name);
            }
            return new Bundle();
        }

        // 删除：从虚拟存储移除
        if (command.startsWith("DELETE_")) {
            if (name != null) {
                sVirtualSettings.remove(storeKey(namespace, name, userId));
                invalidateSettingCache(namespace, name);
            }
            return new Bundle();
        }

        // 读取：命中虚拟存储时直接返回，否则回退到真实的系统 provider
        if (command.startsWith("GET_")) {
            if (name != null) {
                String key = storeKey(namespace, name, userId);
                if (sVirtualSettings.containsKey(key)) {
                    Bundle result = new Bundle();
                    result.putString(KEY_VALUE, sVirtualSettings.get(key));
                    return result;
                }
            }
            return NOT_HANDLED;
        }

        return NOT_HANDLED;
    }

    @SuppressWarnings("unchecked")
    private static void applySetAllConfig(Bundle extras, int userId) {
        if (extras == null) {
            return;
        }
        Object flags = extras.getSerializable(KEY_FLAGS);
        if (!(flags instanceof Map)) {
            return;
        }
        for (Map.Entry<String, String> entry : ((Map<String, String>) flags).entrySet()) {
            String compositeName = entry.getKey();
            if (compositeName == null) {
                continue;
            }
            sVirtualSettings.put(storeKey("config", compositeName, userId), entry.getValue());
            invalidateSettingCache("config", compositeName);
        }
    }

    /**
     * 写入虚拟存储后清理 NameValueCache 的进程内缓存，
     * 否则之前缓存过 null（或旧值）的读取会看不到新写入的值。
     */
    private static void invalidateSettingCache(String namespace, String name) {
        if (name == null) {
            return;
        }
        try {
            Object cache = null;
            if ("system".equals(namespace)) {
                cache = Settings.System.sNameValueCache.get();
            } else if ("secure".equals(namespace)) {
                cache = Settings.Secure.sNameValueCache.get();
            } else if ("global".equals(namespace)) {
                cache = Settings.Global.sNameValueCache.get();
            }
            if (cache == null) {
                return;
            }
            Field valuesField = cache.getClass().getDeclaredField("mValues");
            valuesField.setAccessible(true);
            Object values = valuesField.get(cache);
            if (values instanceof Map) {
                ((Map<?, ?>) values).remove(name);
            }
        } catch (Throwable ignored) {
            // 不同 Android 版本 NameValueCache 的内部字段可能不同，忽略即可
        }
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
            // 这个 wrapper 会随 ContentProviderHolder 一起被序列化进访客进程，
            // 只能带一个真正的 Binder 过去；把 call 事务引回本对象，settings 的
            // 虚拟读写才不会因为宿主没有 WRITE_SETTINGS 而失败。
            IBinder raw = (IBinder) method.invoke(mBase, args);
            return ProviderCallBridge.wrap(raw, this);
        }

        // settings 的读写优先在容器内部完成，避免宿主缺少 WRITE_SETTINGS 权限被系统拒绝
        if ("call".equals(method.getName()) && args != null && args.length > 0) {
            Object handled = handleSettingsCall(args);
            if (handled != NOT_HANDLED) {
                return handled;
            }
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
                // 未在本地处理的 settings 操作仍可能被系统 provider 拒绝，
                // 这里吞掉异常，返回 null，避免在初始化阶段导致宿主崩溃。
                Slog.w(TAG, "Ignored SecurityException in SettingsProviderStub.call: " + cause.getMessage(), cause);
                return null;
            }
            if (cause != null) {
                throw cause;
            }
            throw e;
        }
    }
}
