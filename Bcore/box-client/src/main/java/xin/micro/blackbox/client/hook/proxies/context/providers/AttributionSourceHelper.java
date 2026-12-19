package xin.micro.blackbox.client.hook.proxies.context.providers;

import android.os.Parcel;
import android.os.Parcelable;
import android.os.Process;

import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.lang.reflect.Method;

import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.utils.Slog;

/**
 * {@code AttributionSource} 的身份改写工具，供 {@link ProviderCallBridge} 与
 * {@link SettingsProviderStub} 共用。
 *
 * <p>为什么必须改它：Android 12+ 的 {@code IContentProvider} 所有方法首参都是
 * {@code AttributionSource}（旧版本是 {@code String callingPkg}），真实 provider 会用它做
 * 权限校验；虚拟应用报出去的身份必须是宿主应用。这里反射改
 * {@code mAttributionSourceState} 里的 {@code uid} / {@code packageName}（并递归
 * {@code next} 链），这条路在原 {@code ContentProviderStub}/{@code SettingsProviderStub}
 * 上已在生产验证。</p>
 *
 * <p>为什么不用 {@code AttributionSource.CREATOR.createFromParcel}：那个构造器会调
 * {@code enforceCallingUidAndPid()}，而本 bridge 是进程内本地 Binder，读出来的 uid/pid
 * 校验上下文和真实 IPC 不同，可能直接抛 SecurityException。所以先单独读
 * {@code AttributionSourceState}（它自己的 CREATOR 只做纯反序列化），再用
 * {@code AttributionSource(AttributionSourceState)} 构造器包一层。</p>
 */
final class AttributionSourceHelper {

    static final String ATTRIBUTION_SOURCE = "android.content.AttributionSource";
    private static final String TAG = "AttributionSourceHelper";
    private static Constructor<?> sourceCtor;
    private static Object stateCreator;
    private static Method createFromParcel;
    private static boolean initFailed;

    private AttributionSourceHelper() {
    }

    /**
     * 宿主包名；拿不到时返回 null（调用方应保持原值）。
     */
    static String hostPackageName() {
        try {
            return ClientCore.getInstance().getHostPackageName();
        } catch (Throwable t) {
            Slog.w(TAG, "unable to resolve host package name", t);
            return null;
        }
    }

    /**
     * 从当前 {@code data} 位置读出一个 {@code AttributionSource}。
     *
     * <p>只读 {@code AttributionSourceState} 再构造，避开 {@code CREATOR.createFromParcel}
     * 里的 {@code enforceCallingUidAndPid()}。</p>
     */
    static Object readAttributionSource(Parcel data) throws Exception {
        ensureInit();
        Object state = createFromParcel.invoke(stateCreator, data);
        return sourceCtor.newInstance(state);
    }

    /**
     * 把 {@code source} 的 uid / packageName（含 {@code next} 链）改成宿主身份。
     */
    static void rewriteAttributionSource(Object source, String hostPackageName) {
        if (source == null) {
            return;
        }
        try {
            Field stateField = source.getClass().getDeclaredField("mAttributionSourceState");
            stateField.setAccessible(true);
            rewriteState(stateField.get(source), hostPackageName);
        } catch (Throwable t) {
            Slog.w(TAG, "unable to rewrite AttributionSource: " + t);
        }
    }

    /**
     * 递归改写 {@code AttributionSourceState}（{@code next} 在 framework 里是数组）。
     */
    private static void rewriteState(Object state, String hostPackageName) {
        if (state == null) {
            return;
        }
        if (state.getClass().isArray()) {
            for (Object item : (Object[]) state) {
                rewriteState(item, hostPackageName);
            }
            return;
        }
        try {
            Field uidField = state.getClass().getDeclaredField("uid");
            uidField.setAccessible(true);
            // 必须用真实进程 UID，才能通过真实 provider 侧的 enforceCallingUid 校验。
            uidField.setInt(state, Process.myUid());

            // 本地 Binder 转发时 Binder.getCallingPid() 返回本进程 pid；写成真实 pid 才能
            // 通过 AttributionSource 的 enforceCallingPid 校验（远程事务里发送方 pid 也是它）。
            Field pidField = state.getClass().getDeclaredField("pid");
            pidField.setAccessible(true);
            pidField.setInt(state, Process.myPid());

            if (hostPackageName != null) {
                Field pkgField = state.getClass().getDeclaredField("packageName");
                pkgField.setAccessible(true);
                pkgField.set(state, hostPackageName);
            }

            try {
                Field nextField = state.getClass().getDeclaredField("next");
                nextField.setAccessible(true);
                rewriteState(nextField.get(state), hostPackageName);
            } catch (NoSuchFieldException ignored) {
                // 老版本没有 next 字段：正常。
            }
        } catch (Throwable t) {
            Slog.w(TAG, "unable to rewrite AttributionSourceState: " + t);
        }
    }

    private static void ensureInit() throws Exception {
        if (sourceCtor != null && stateCreator != null && createFromParcel != null) {
            return;
        }
        if (initFailed) {
            throw new IllegalStateException("AttributionSource reflection unavailable");
        }
        try {
            Class<?> sourceClass = Class.forName(ATTRIBUTION_SOURCE);
            Class<?> stateClass = Class.forName(ATTRIBUTION_SOURCE + "State");
            sourceCtor = sourceClass.getConstructor(stateClass);
            stateCreator = stateClass.getField("CREATOR").get(null);
            createFromParcel = Parcelable.Creator.class.getMethod(
                    "createFromParcel", Parcel.class);
        } catch (Throwable t) {
            initFailed = true;
            throw new IllegalStateException("unable to resolve AttributionSource", t);
        }
    }
}
