package xin.micro.blackbox.client.hook.proxies.context.providers;

import android.os.Bundle;
import android.os.IInterface;
import android.os.Process;

import java.lang.reflect.Field;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

import mirror.android.providers.Settings;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;

/**
 * Created by Milk on 4/8/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 *
 * <p>虚拟 {@code settings} provider 的 wrapper 与虚拟读写逻辑。</p>
 *
 * <p>迁移后（契约 §7.2）不再是 {@code ClassInvocationStub} / {@code java.lang.reflect.Proxy}：
 * {@link #wrap(IInterface, String)} 与 {@link ContentProviderStub#wrap} 同形，交给
 * {@link ProviderCallBridge}（{@code settings} 模式）。bridge 在 {@code call} 事务里先调
 * {@link #handleCall(String, String, Bundle)}：命中就本地回 {@code Bundle}、不访问系统
 * provider；未命中才带着改写后的宿主身份转发。</p>
 */
public final class SettingsProviderStub {

    private static final String TAG = "SettingsProviderStub";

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
    private static final Map<String, String> virtualSettings =
            Collections.synchronizedMap(new HashMap<String, String>());

    private SettingsProviderStub() {
    }

    /**
     * 把真实 {@code settings} provider 包成带虚拟读写的代理。
     *
     * @param provider        真实 provider
     * @param hostPackageName 宿主包名
     * @return 可直接赋给 {@code IContentProvider} 字段的对象（包装失败返回原 provider）
     */
    public static IInterface wrap(IInterface provider, String hostPackageName) {
        return ProviderCallBridge.wrap(provider, hostPackageName, true);
    }

    /**
     * 该 provider 是否已被包装（与 {@link ContentProviderStub#isWrapped} 同义）。
     */
    public static boolean isWrapped(IInterface provider) {
        return ProviderCallBridge.isWrapped(provider);
    }

    /**
     * 判断字符串是否是 SettingsProvider 的 call 命令。
     * 命令形如 GET_system / PUT_system / DELETE_secure / SET_ALL_config 等。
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
            return ClientCore.getInstance().getHostPackageName() + ":" + Process.myPid();
        } catch (Throwable ignored) {
            return "unknown:" + Process.myPid();
        }
    }

    /**
     * 拦截并本地处理 settings 的读写命令。
     *
     * <p>{@code IContentProvider.call} 的参数顺序是 {@code (authority, method, stringArg,
     * extras)}；旧实现是在 {@code Object[] args} 里扫「第一个命令串 + 其后一个 String」，
     * 现在 bridge 直接解出这三个值传进来，语义等价：{@code method} 是命令，{@code stringArg}
     * 是 settings key。</p>
     *
     * @return 处理后的返回值（Bundle）；返回 {@code null} 表示交给真实 provider。
     */
    static Bundle handleCall(String method, String name, Bundle extras) {
        if (method == null || !isSettingsCommand(method)) {
            return null;
        }
        final String command = method;
        final String namespace = namespaceOf(command);
        final int userId = extras != null ? extras.getInt(KEY_USER, BClient.getUserId())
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
                virtualSettings.put(storeKey(namespace, name, userId),
                        extras != null ? extras.getString(KEY_VALUE) : null);
                invalidateSettingCache(namespace, name);
            }
            return new Bundle();
        }

        // 删除：从虚拟存储移除
        if (command.startsWith("DELETE_")) {
            if (name != null) {
                virtualSettings.remove(storeKey(namespace, name, userId));
                invalidateSettingCache(namespace, name);
            }
            return new Bundle();
        }

        // 读取：命中虚拟存储时直接返回，否则回退到真实的系统 provider
        if (command.startsWith("GET_")) {
            if (name != null) {
                String key = storeKey(namespace, name, userId);
                if (virtualSettings.containsKey(key)) {
                    Bundle result = new Bundle();
                    result.putString(KEY_VALUE, virtualSettings.get(key));
                    return result;
                }
            }
            return null;
        }

        return null;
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
            virtualSettings.put(storeKey("config", compositeName, userId), entry.getValue());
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
}
