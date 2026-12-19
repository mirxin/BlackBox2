package xin.micro.blackbox.client.hook.proxies.context.providers;

import android.os.Binder;
import android.os.Build;
import android.os.Bundle;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Parcel;
import android.os.Parcelable;
import android.os.RemoteException;
import android.util.Log;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;

import mirror.android.content.ContentProviderNative;

/**
 * {@code IContentProvider} 的 binder 级外壳。
 *
 * <p>为什么需要它：{@code ContentProviderHolder} / {@code ProviderClientRecord} 里放的是
 * 一个 {@code IInterface}，而 Android 12+ 的 {@code IContentProvider} 所有方法首参都是
 * {@code AttributionSource}（旧版本是 {@code String callingPkg}）。虚拟应用调真实 provider
 * 时必须把这份身份换成宿主应用的，否则会被系统权限校验拒绝。以前这件事靠
 * {@code java.lang.reflect.Proxy} 包一层、在 method invoke 时改 args[0] 完成；那条路有
 * CheckJNI 遇到 reflect.Proxy 会 abort 的隐患（见 AGENTS_MEMORY §3.3），所以现在改成
 * <b>真实 {@code Binder} 子类</b>。</p>
 *
 * <p>结构：</p>
 * <ol>
 *   <li>本对象是 {@code Binder} 子类，可安全写进 Parcel（{@code writeStrongBinder}）；</li>
 *   <li>不调 {@code attachInterface}、{@code queryLocalInterface} 返回 null，于是
 *       {@code ContentProviderNative.asInterface(binder)} 会包出 framework 真实的
 *       {@code ContentProviderProxy}（它本身是 {@code IContentProvider} 实现）；</li>
 *   <li>所有调用都以 {@code onTransact} 进来：带身份首参的事务（{@code query} /
 *       {@code insert} / {@code call} / ...）把首参改写成宿主身份后重新拼 Parcel 转发给真实
 *       provider；其余事务原样转发；</li>
 *   <li>{@code settings} 模式下 {@code call} 事务先交给
 *       {@link SettingsProviderStub#handleCall} 做虚拟读写，命中就地回包、不访问系统。</li>
 * </ol>
 *
 * <p><b>为什么不直接实现 {@code IContentProvider} 的 28 个方法</b>：那个接口是隐藏的、
 * 而且不同版本签名不同；走 {@code onTransact} 只需要认「事务号」和「首参编码」两件事，
 * 其余参数的字节原样搬运（{@code Parcel.appendFrom} 会正确重定位 binder/fd 偏移）。</p>
 *
 * <p><b>API 31 以下</b>：同一批事务的首参是 {@code String callingPkg}，改写方式换成写回
 * {@code hostPackageName}。事务号一律从运行期 {@code IContentProvider} 的
 * {@code *_TRANSACTION} 常量反射读取（android 16 已没有 {@code IContentProvider$Stub}，
 * 但接口上的常量仍在，各版本编号差异也随之自动对上）；反射不到时只有 API 31+ 用兜底表，
 * 低版本宁可整条跳过改写、原样转发也不会猜错编号。</p>
 */
final class ProviderCallBridge extends Binder {

    private static final String TAG = "ProviderCallBridge";
    private static final String DESCRIPTOR = "android.content.IContentProvider";

    /**
     * {@code IContentProvider.call} 的兜底事务号：{@code FIRST_CALL_TRANSACTION + 20}。
     */
    private static final int FALLBACK_CALL_TRANSACTION = IBinder.FIRST_CALL_TRANSACTION + 20;

    /**
     * 首参是调用方身份的事务名集合。API 31+ 首参是 {@code AttributionSource}，更早版本是
     * {@code String callingPkg}；同一组名字在两个版本里都适用（老版本没有的事务名在运行期
     * 反射接口常量时自然扫不到）。其余事务（{@code GET_TYPE} / {@code GET_STREAM_TYPES} /
     * {@code CREATE_CANCELATION_SIGNAL} / {@code GET_TYPE_ASYNC}）没有身份首参。
     */
    private static final String[] IDENTITY_FIRST_ARG = {
            "QUERY", "INSERT", "DELETE", "UPDATE", "BULK_INSERT", "OPEN_FILE",
            "OPEN_ASSET_FILE", "APPLY_BATCH", "CALL", "OPEN_TYPED_ASSET_FILE",
            "CANONICALIZE", "UNCANONICALIZE", "REFRESH", "CHECK_URI_PERMISSION",
            "CANONICALIZE_ASYNC", "UNCANONICALIZE_ASYNC"
    };

    /**
     * Android 12+（含 16）事务号的兜底表，仅当运行期反射失败时使用。
     */
    private static final Object[][] MODERN_FALLBACK_CODES = {
            {"QUERY", IBinder.FIRST_CALL_TRANSACTION + 0},
            {"INSERT", IBinder.FIRST_CALL_TRANSACTION + 2},
            {"DELETE", IBinder.FIRST_CALL_TRANSACTION + 3},
            {"UPDATE", IBinder.FIRST_CALL_TRANSACTION + 9},
            {"BULK_INSERT", IBinder.FIRST_CALL_TRANSACTION + 12},
            {"OPEN_FILE", IBinder.FIRST_CALL_TRANSACTION + 13},
            {"OPEN_ASSET_FILE", IBinder.FIRST_CALL_TRANSACTION + 14},
            {"APPLY_BATCH", IBinder.FIRST_CALL_TRANSACTION + 19},
            {"CALL", IBinder.FIRST_CALL_TRANSACTION + 20},
            {"OPEN_TYPED_ASSET_FILE", IBinder.FIRST_CALL_TRANSACTION + 22},
            {"CANONICALIZE", IBinder.FIRST_CALL_TRANSACTION + 24},
            {"UNCANONICALIZE", IBinder.FIRST_CALL_TRANSACTION + 25},
            {"REFRESH", IBinder.FIRST_CALL_TRANSACTION + 26},
            {"CHECK_URI_PERMISSION", IBinder.FIRST_CALL_TRANSACTION + 27},
            {"CANONICALIZE_ASYNC", IBinder.FIRST_CALL_TRANSACTION + 29},
            {"UNCANONICALIZE_ASYNC", IBinder.FIRST_CALL_TRANSACTION + 30},
    };

    /**
     * 事务号 → 首参是否 {@code AttributionSource}（false 表示 String 包名）。
     */
    private static volatile Map<Integer, Boolean> rewriteCodes;
    private static volatile int cachedCallCode = -1;
    private static int failureLogs;
    private static Method setHandlingTransactionOverride;
    private static Field handlingTransactionField;
    private static boolean transactionApiResolved;
    private static final Object TRANSACTION_OVERRIDE_LOCK = new Object();
    private static int transactionOverrideUsers;
    private final IBinder target;
    private final String hostPackageName;
    private final boolean settingsMode;

    private ProviderCallBridge(IBinder target, String hostPackageName, boolean settingsMode) {
        this.target = target;
        this.hostPackageName = hostPackageName;
        this.settingsMode = settingsMode;
    }

    /**
     * 把真实 provider 包成「改身份」的代理。
     *
     * @param provider        真实 provider 的 IInterface（来自 ContentProviderHolder /
     *                        ProviderClientRecord，或 ContentProviderClient.mContentProvider）
     * @param hostPackageName 要替换成的宿主包名；null 时只改 uid 不改包名
     * @param settingsMode    true 时 {@code call} 事务先走 {@link SettingsProviderStub} 的虚拟
     *                        读写
     * @return 可直接当作 {@code IContentProvider} 用的对象；包装失败时返回原 provider
     */
    static IInterface wrap(IInterface provider, String hostPackageName, boolean settingsMode) {
        if (provider == null) {
            return null;
        }
        try {
            IBinder binder = provider.asBinder();
            if (binder == null) {
                return provider;
            }
            if (binder instanceof ProviderCallBridge) {
                // 已经是我们的壳：不要重复包（否则链会越套越长，settings 虚拟逻辑也会被外层吃掉）。
                return provider;
            }
            ProviderCallBridge bridge = new ProviderCallBridge(binder, hostPackageName, settingsMode);
            IInterface wrapped = ContentProviderNative.asInterface.call(bridge);
            if (wrapped == null) {
                Log.w(TAG, "ContentProviderNative.asInterface unavailable, keep the raw provider");
                return provider;
            }
            return wrapped;
        } catch (Throwable t) {
            // 包装失败不能影响正常 provider 访问。
            Log.w(TAG, "unable to wrap provider, keep the raw provider", t);
            return provider;
        }
    }

    /**
     * 该 IInterface 是否已经被本 bridge 包过（给去重 / 调试用）。
     */
    static boolean isWrapped(IInterface provider) {
        try {
            return provider != null && provider.asBinder() instanceof ProviderCallBridge;
        } catch (Throwable t) {
            return false;
        }
    }

    private static void swallowSettingsSecurityException(Parcel reply) {
        if (reply == null) {
            return;
        }
        try {
            reply.setDataPosition(0);
            reply.readException();
            reply.setDataPosition(0);
        } catch (SecurityException se) {
            try {
                reply.setDataPosition(0);
                reply.setDataSize(0);
                reply.writeNoException();
                reply.writeBundle(null);
                reply.setDataPosition(0);
            } catch (Throwable ignored) {
                // 连 reply 都改不动就只能把异常交给调用方。
            }
        } catch (Throwable t) {
            // 非 SecurityException 的失败：位置复原，原始 reply 保留。
            try {
                reply.setDataPosition(0);
            } catch (Throwable ignored) {
            }
        }
    }

    private static void resolveCodes() {
        if (rewriteCodes != null) {
            return;
        }
        synchronized (ProviderCallBridge.class) {
            if (rewriteCodes != null) {
                return;
            }
            final Map<Integer, Boolean> codes = new HashMap<>();
            final boolean attribution = Build.VERSION.SDK_INT >= 31;
            final Set<String> wanted = new HashSet<>();
            for (String name : IDENTITY_FIRST_ARG) {
                wanted.add(name);
            }
            boolean discovered = false;
            try {
                Class<?> iface = Class.forName(DESCRIPTOR);
                for (Field field : iface.getDeclaredFields()) {
                    String fieldName = field.getName();
                    if (!fieldName.endsWith("_TRANSACTION") || field.getType() != int.class) {
                        continue;
                    }
                    String name = fieldName.substring(0, fieldName.length() - "_TRANSACTION".length());
                    if (!wanted.contains(name)) {
                        continue;
                    }
                    try {
                        // 接口字段是 public static final，直接 getInt 就行；setAccessible 只在
                        // 非 public 的 ROM 实现上兜底，隐藏 API 限制拦它也不能让整张表空掉。
                        int transaction;
                        try {
                            transaction = field.getInt(null);
                        } catch (Throwable ignoredAccess) {
                            field.setAccessible(true);
                            transaction = field.getInt(null);
                        }
                        codes.put(transaction, attribution);
                        discovered = true;
                    } catch (Throwable ignored) {
                        // 单个字段读不到：继续看其它字段。
                    }
                }
            } catch (Throwable t) {
                Log.w(TAG, "unable to read IContentProvider constants: " + t);
            }
            if (!discovered && attribution) {
                // Android 12+ 的编号在 12–16 之间稳定，反射失败时用兜底表。
                for (Object[] row : MODERN_FALLBACK_CODES) {
                    if (wanted.contains((String) row[0])) {
                        codes.put((Integer) row[1], Boolean.TRUE);
                    }
                }
            }
            if (codes.isEmpty()) {
                Log.w(TAG, "no IContentProvider transaction codes resolved; "
                        + "provider calls will be forwarded without rewriting");
            }
            rewriteCodes = codes;
        }
    }

    // ---------------------------------------------------------------- 事务号解析

    private static int callCode() {
        if (cachedCallCode != -1) {
            return cachedCallCode;
        }
        resolveCodes();
        int code = FALLBACK_CALL_TRANSACTION;
        // 正常路径：resolveCodes 已把 CALL 的事务号填进表里，但值只是 boolean，这里重新读一遍。
        try {
            Class<?> iface = Class.forName(DESCRIPTOR);
            Field field = iface.getDeclaredField("CALL_TRANSACTION");
            try {
                code = field.getInt(null);
            } catch (Throwable ignoredAccess) {
                field.setAccessible(true);
                code = field.getInt(null);
            }
        } catch (Throwable ignored) {
            // Android 16 的 IContentProvider$Stub 已删，但接口常量仍在；都读不到就用兜底值。
        }
        cachedCallCode = code;
        return code;
    }

    private static void logFailure(Throwable t) {
        if (failureLogs < 5) {
            failureLogs++;
            Log.w(TAG, "provider rewrite failed, forward raw transaction: " + t);
        }
    }

    /**
     * 同进程转发时 target 是本地 {@link Binder}，{@code Binder.transact()} 直接回调
     * {@code onTransact()}，不会置 native 事务状态；而 Android 14+ 的
     * {@code AttributionSource(Parcel)} 会检查 {@code Binder.isDirectlyHandlingTransaction()}，
     * 为 false 就抛 SecurityException。这里只在本地 target 上临时打开框架自己的覆盖开关，
     * 让被转发的 provider 能正常反序列化 AttributionSource；远程 target 由 native 事务状态
     * 负责，不需要也不能改。
     */
    private static void resolveTransactionApi() {
        if (transactionApiResolved) {
            return;
        }
        synchronized (ProviderCallBridge.class) {
            if (transactionApiResolved) {
                return;
            }
            try {
                setHandlingTransactionOverride = Binder.class.getDeclaredMethod(
                        "setIsDirectlyHandlingTransactionOverride", boolean.class);
                setHandlingTransactionOverride.setAccessible(true);
            } catch (Throwable t) {
                setHandlingTransactionOverride = null;
                try {
                    // Android 14 没有 Java 覆盖方法，只有同名字段；有字段就直接改字段。
                    handlingTransactionField = Binder.class.getDeclaredField(
                            "sIsHandlingBinderTransaction");
                    handlingTransactionField.setAccessible(true);
                } catch (Throwable ignored) {
                    handlingTransactionField = null;
                    Log.w(TAG, "Binder transaction override unavailable: " + t);
                }
            }
            transactionApiResolved = true;
        }
    }

    private static void setHandlingTransactionOverride(boolean value) {
        try {
            if (setHandlingTransactionOverride != null) {
                setHandlingTransactionOverride.invoke(null, value);
            } else if (handlingTransactionField != null) {
                handlingTransactionField.setBoolean(null, value);
            }
        } catch (Throwable t) {
            // 覆盖开关不可用时只能退回原行为。
        }
    }

    private boolean forward(int code, Parcel data, Parcel reply, int flags)
            throws RemoteException {
        resolveTransactionApi();
        if (!(target instanceof Binder)
                || (setHandlingTransactionOverride == null && handlingTransactionField == null)) {
            return target.transact(code, data, reply, flags);
        }
        synchronized (TRANSACTION_OVERRIDE_LOCK) {
            if (transactionOverrideUsers++ == 0) {
                setHandlingTransactionOverride(true);
            }
        }
        try {
            return target.transact(code, data, reply, flags);
        } finally {
            synchronized (TRANSACTION_OVERRIDE_LOCK) {
                if (--transactionOverrideUsers == 0) {
                    setHandlingTransactionOverride(false);
                }
            }
        }
    }

    @Override
    public String getInterfaceDescriptor() {
        // 保留真实描述符，方便日志 / Binder 框架做判断；queryLocalInterface 仍是 null，
        // 所以 asInterface() 一定会走到 ContentProviderProxy。
        return DESCRIPTOR;
    }

    @Override
    protected boolean onTransact(int code, Parcel data, Parcel reply, int flags)
            throws RemoteException {
        if (data == null) {
            return forward(code, null, reply, flags);
        }
        try {
            resolveCodes();
            final Boolean attributionFirst = rewriteCodes.get(code);
            if (attributionFirst == null) {
                // 不带身份首参的事务（getType / getStreamTypes / createCancellationSignal /
                // getTypeAsync 或未知事务）：原样转发。
                data.setDataPosition(0);
                return forward(code, data, reply, flags);
            }

            final int start = data.dataPosition();
            data.enforceInterface(DESCRIPTOR);
            final int afterToken = data.dataPosition();

            Object source = null;
            String legacyPackage = null;
            if (attributionFirst) {
                source = AttributionSourceHelper.readAttributionSource(data);
                AttributionSourceHelper.rewriteAttributionSource(source, hostPackageName);
            } else {
                legacyPackage = data.readString();
            }
            final int tailStart = data.dataPosition();

            if (settingsMode && code == callCode()) {
                // CALL 的参数顺序：authority, method, stringArg, extras（两种版本一致）。
                final String authority = data.readString();
                final String method = data.readString();
                final String stringArg = data.readString();
                final Bundle extras = data.readBundle();
                if (data.dataPosition() == data.dataSize()) {
                    final Bundle handled = SettingsProviderStub.handleCall(
                            method, stringArg, extras);
                    if (handled != null) {
                        if (reply != null) {
                            reply.writeNoException();
                            reply.writeBundle(handled);
                        }
                        return true;
                    }
                } else {
                    // 布局不认识（ROM 的编码变体）：退化成原样转发，不要拿错位的数据去拼 Parcel。
                    Log.w(TAG, "unrecognized settings call payload, forward raw transaction");
                    data.setDataPosition(0);
                    return forward(code, data, reply, flags);
                }
            }

            // 重新拼一个 Parcel：原 header+token 原样搬，首参换成改写后的，其余字节也不动。
            final Parcel out = Parcel.obtain();
            try {
                // header + interface token 原样搬（从调用方给的起始位置开始，通常就是 0）。
                out.appendFrom(data, start, afterToken - start);
                if (attributionFirst) {
                    if (!(source instanceof Parcelable)) {
                        // 异常情况：放弃改写，原样转发，绝不拼出坏数据。
                        out.recycle();
                        data.setDataPosition(0);
                        return forward(code, data, reply, flags);
                    }
                    ((Parcelable) source).writeToParcel(out, 0);
                } else {
                    out.writeString(hostPackageName != null ? hostPackageName : legacyPackage);
                }
                final int tailLength = data.dataSize() - tailStart;
                if (tailLength > 0) {
                    out.appendFrom(data, tailStart, tailLength);
                }
                out.setDataPosition(0);
                final boolean ok = forward(code, out, reply, flags);
                if (settingsMode && code == callCode()) {
                    // 未在本地处理的 settings call 仍可能被系统以 SecurityException 拒绝：
                    // 吞掉异常回 null，避免初始化阶段把宿主带崩（与原 SettingsProviderStub 一致）。
                    // 只对 call 做：其它事务的 reply 形状不同，不能拿 Bundle 去凑。
                    swallowSettingsSecurityException(reply);
                }
                return ok;
            } finally {
                out.recycle();
            }
        } catch (Throwable t) {
            // 任何解析/拼接异常都退化为原样转发：宁可少改一次包名，也不能破坏正常访问。
            logFailure(t);
            try {
                data.setDataPosition(0);
                return forward(code, data, reply, flags);
            } catch (RemoteException e) {
                throw e;
            } catch (Throwable inner) {
                throw new RemoteException();
            }
        }
    }

    @Override
    public String toString() {
        return "ProviderCallBridge{" + target + (settingsMode ? ", settings" : "") + "}";
    }
}
