package xin.micro.blackbox.client.hook.delegate;

import android.app.IServiceConnection;
import android.content.ComponentName;
import android.content.Intent;
import android.os.IBinder;
import android.os.Parcel;
import android.os.RemoteException;
import android.util.Log;

import java.lang.reflect.Method;
import java.util.Map;
import java.util.WeakHashMap;

/**
 * 给真实 AMS 用的 {@link IServiceConnection}，把「系统告诉我们它连上了哪个组件」改成
 * 「访客以为它连上的那个组件」。
 *
 * <h3>为什么需要它</h3>
 *
 * <p>访客调用 {@code bindService} 时，BlackBox 把 Intent 换成宿主进程里的 stub 组件再去问
 * 真实 AMS，于是回调 {@code connected(name, service)} 里的 {@code name} 是那个 stub 组件。
 * 访客拿它去和原始 Intent 比较（{@code ServiceConnection.onServiceConnected} 的典型写法）
 * 会对不上，所以这一层必须把 {@code name} 换回 {@code intent.getComponent()} 再交回调给
 * 访客自己的 {@link IServiceConnection}。</p>
 *
 * <h3>为什么是「真实 Binder 子类」而不是 reflect.Proxy（本类本次迁移的核心）</h3>
 *
 * <p>迁移前这里是 {@code java.lang.reflect.Proxy} 包出来的 {@code IServiceConnection}。它有两个
 * 已经确认的问题：</p>
 *
 * <ol>
 *   <li>本对象会被 {@code writeStrongBinder} 序列化进 {@code bindService} 事务、送到
 *       system_server，并长期被 AMS 持有；只要有任何 native 代码（厂商 so、ART 的 JNI
 *       回调）碰它，{@code Proxy} 的 dex cache 与接口方法的 {@code dex_method_index} 不同源，
 *       CheckJNI 会直接 abort（知识库 §3.3 —— 这也正是
 *       {@code ActivityManagerStub} / {@code ActivityTaskManagerStub} 当初要绕开 Proxy 的原因）。</li>
 *   <li>{@code asBinder()} 返回的还是<b>原</b> binder，AMS 解除绑定时拿到的身份与绑定时不一致。</li>
 * </ol>
 *
 * <p>所以现在改成 {@code IServiceConnection.Stub} 的真实子类（见 {@link Connection}）：
 * {@code asBinder()} 就是它自己，{@code connected} 的实现走正常虚分发，链路上不再有
 * {@code java.lang.reflect.Proxy}。</p>
 *
 * <h3>为什么 {@code connected} 的签名要按「参数个数」反射找</h3>
 *
 * <p>{@code IServiceConnection} 是 @hide 接口，而且签名随版本变过三次：</p>
 *
 * <pre>
 * android.content.ComponentName, IBinder                        （Android 14 及更早）
 * android.content.ComponentName, IBinder, boolean               （Android 15 / SP2A 起，多了 dead）
 * android.content.ComponentName, IBinder, IBinderSession, boolean（Android 16 / Baklava 再插一个 session）
 * </pre>
 *
 * <p>本模块编译期看到的是 {@code Bcore/android-mirror} 里那份 2 参数的 AIDL，运行期拿到的却是
 * <b>boot classpath 上真实的那份</b>（boot 优先于 app dex），两者可能不一致。因此：</p>
 *
 * <ul>
 *   <li><b>不</b>按 {@code @Override} 声明多版本重载 —— 编译期对不上的重载加 {@code @Override}
 *       会编译失败；</li>
 *   <li>入站方向覆写 {@code onTransact} 自己解码（{@link Connection#onTransact}），
 *       不认识的事务才交回 super，这样任何一个版本的布局都读得出来；</li>
 *   <li>出站方向（回调访客的真实连接）按<b>目标对象的实际方法</b>反射挑选
 *       （{@link #invokeConnected}），参数类型对各版本都成立且不需要 mirror。</li>
 * </ul>
 */
public final class ServiceConnectionStubX {

    private static final String TAG = "ServiceConnectionStubX";

    /**
     * 与 AIDL 生成代码里的 {@code Stub.DESCRIPTOR} 逐字一致。
     */
    private static final String DESCRIPTOR = "android.app.IServiceConnection";

    /**
     * {@code IServiceConnection.Stub.TRANSACTION_connected}。
     */
    private static final int TRANSACTION_connected = IBinder.FIRST_CALL_TRANSACTION;

    /**
     * key = 原始 IServiceConnection.asBinder()，value = 交给真实 AMS 的那个包装。
     */
    private static final Map<IBinder, IServiceConnection> PROXY_CACHE = new WeakHashMap<>();

    private ServiceConnectionStubX() {
    }

    // ====================== 对外入口 ======================

    /**
     * 用「原始 Intent 的组件」作为要替换的目标。
     *
     * <p>这是 {@code ActivityManagerStub.BindService} 唯一的调用入口。</p>
     */
    public static IServiceConnection createProxy(IServiceConnection base, Intent intent) {
        if (base == null) {
            return null;
        }
        return createProxy(base, intent != null ? intent.getComponent() : null);
    }

    public static IServiceConnection createProxy(IServiceConnection base, ComponentName target) {
        if (base == null) {
            return null;
        }

        final IBinder key;
        try {
            key = base.asBinder();
        } catch (Throwable t) {
            // 连 asBinder() 都拿不到：不包装，让真实 AMS 直接收原始连接（退化成迁移前
            // 「不装 hook」的行为，比抛出去打断 bindService 好）。
            Log.w(TAG, "connection without a binder; skip wrapping", t);
            return base;
        }
        if (key == null) {
            return base;
        }

        synchronized (PROXY_CACHE) {
            IServiceConnection cached = PROXY_CACHE.get(key);
            if (cached instanceof Connection) {
                // 同一个访客连接被复用（重复 bind 同一个 ServiceConnection）：更新目标组件即可,
                // 不要每次再包一层，否则 AMS 侧会持有越来越多的 connection 对象。
                ((Connection) cached).targetComponent = target;
                return cached;
            }
            final Connection connection;
            try {
                connection = new Connection(key, base, target);
            } catch (Throwable t) {
                // 极少数 ROM 上运行期的 IServiceConnection$Stub 与编译期那份签名差得太多，
                // 子类化会在实例化阶段失败。此时**不要**让 bindService 挂掉：不包装，
                // 退化成「name 是 stub 组件」的旧行为。
                Log.w(TAG, "cannot instantiate the IServiceConnection stub; "
                        + "the guest connection stays unwrapped", t);
                return base;
            }
            PROXY_CACHE.put(key, connection);
            linkDeath(key);
            return connection;
        }
    }

    /**
     * 兼容旧调用：从原始 binder 反查我们交给 AMS 的那个包装。
     */
    public static IServiceConnection getDelegate(IBinder iBinder) {
        if (iBinder == null) {
            return null;
        }
        synchronized (PROXY_CACHE) {
            return PROXY_CACHE.get(iBinder);
        }
    }

    private static void linkDeath(IBinder key) {
        try {
            key.linkToDeath(() -> {
                synchronized (PROXY_CACHE) {
                    PROXY_CACHE.remove(key);
                }
            }, 0);
        } catch (RemoteException ignored) {
            // 对端已死：缓存条目本来也会随 key 一起被弱引用回收。
        } catch (Throwable t) {
            Log.w(TAG, "linkToDeath on the guest connection failed", t);
        }
    }

    // ====================== 真实 Binder 实现 ======================

    /**
     * 按目标对象的<b>实际方法</b>调用 {@code connected}。
     *
     * <p>不能直接写 {@code guest.connected(name, service)}：编译期看到的是 2 参数的接口，
     * 运行期那份接口可能是 3/4 参数，直接调会 {@code NoSuchMethodError}。而按方法名 + 参数个数
     * 反射挑选，各版本都成立；第 3 个参数（session）不可用时传 null —— 任何引用类型都接受 null，
     * 因此不需要为 {@code IBinderSession} 建 mirror。</p>
     */
    private static void invokeConnected(IServiceConnection guest, ComponentName name,
                                        IBinder service, boolean dead) {
        if (guest == null) {
            return;
        }
        try {
            Method target = findConnected(guest.getClass());
            if (target == null) {
                Log.w(TAG, "no connected() on " + guest.getClass().getName());
                return;
            }
            final Class<?>[] types = target.getParameterTypes();
            final Object[] args = new Object[types.length];
            for (int i = 0; i < types.length; i++) {
                if (i == 0) {
                    args[i] = name;
                } else if (i == 1) {
                    args[i] = service;
                } else if (types[i] == boolean.class || types[i] == Boolean.class) {
                    args[i] = dead;
                } else {
                    // session（Baklava）：本进程内拿不到，传 null 即可。
                    args[i] = null;
                }
            }
            target.setAccessible(true);
            target.invoke(guest, args);
        } catch (Throwable t) {
            Log.w(TAG, "unable to deliver connected() to the guest connection", t);
        }
    }

    // ====================== 回调访客的真实连接 ======================

    /**
     * 在 {@code type} 上找 {@code connected}。
     *
     * <p>优先挑参数最多的那个（新版本重载），这样 {@code dead} / session 都能带上；找不到时
     * 退回任意一个同名的。{@code getMethods()} 包含接口方法与父类方法，覆盖
     * {@code ServiceDispatcher.InnerConnection} 这种「Stub 子类」形态。</p>
     */
    private static Method findConnected(Class<?> type) {
        Method best = null;
        for (Method candidate : type.getMethods()) {
            if (!"connected".equals(candidate.getName())) {
                continue;
            }
            if (candidate.getParameterCount() < 2) {
                continue;
            }
            if (best == null || candidate.getParameterCount() > best.getParameterCount()) {
                best = candidate;
            }
        }
        return best;
    }

    /**
     * 交给真实 AMS 的 {@link IServiceConnection}。
     *
     * <p>是 {@code IServiceConnection.Stub} 的真实子类，不是反射代理：{@code asBinder()} 返回
     * 自己，{@code connected} 走正常虚分发。</p>
     */
    private static final class Connection extends IServiceConnection.Stub {
        /**
         * 访客连接自己的 binder，用作缓存的 key。
         */
        private final IBinder guestBinder;
        /**
         * 访客的连接对象（LoadedApk 的 ServiceDispatcher.InnerConnection）。
         */
        private final IServiceConnection guest;
        /**
         * 要回填给访客的组件；null 表示不替换。
         */
        private volatile ComponentName targetComponent;

        Connection(IBinder guestBinder, IServiceConnection guest, ComponentName targetComponent) {
            this.guestBinder = guestBinder;
            this.guest = guest;
            this.targetComponent = targetComponent;
        }

        /**
         * 读尾部那个 {@code dead} 布尔。
         *
         * <p>各版本布局不同，按剩余字节数判定：</p>
         * <ul>
         *   <li>没有剩余 → 2 参数版本，没有 dead，按「活着」处理；</li>
         *   <li>剩 4 字节 → 3 参数版本，那一个 int 就是 dead；</li>
         *   <li>剩 8 字节及以上 → Baklava 的 {@code [session presence][session][dead]}。
         *       session 为 null 时紧跟的就是 dead；session 非 null 时无法在不认识类型的前提下
         *       跳过它，此时放弃 dead（按「活着」处理）—— 丢一个 dead 标志只是少一次
         *       {@code onServiceDisconnected} 的语义，读错 Parcel 位置会让整条回调崩掉。</li>
         * </ul>
         */
        private static boolean readDeadFlag(Parcel data) {
            final int available = data.dataAvail();
            if (available < 4) {
                return false;
            }
            if (available == 4) {
                return data.readInt() != 0;
            }
            // Baklava：先看 session 的 presence。
            final int sessionPresence = data.readInt();
            if (sessionPresence == 0 && data.dataAvail() >= 4) {
                return data.readInt() != 0;
            }
            return false;
        }

        /**
         * 编译期可见的 2 参数签名（{@code Bcore/android-mirror} 里那份 AIDL）。
         *
         * <p>必须实现：它是编译期接口的抽象方法。运行期如果真实接口是 3/4 参数版本，
         * 走的是下面的 {@link #onTransact}，不会被调到；但老 ROM（Android 14 及更早）上
         * 恰恰就是它，所以不能省。</p>
         */
        @Override
        public void connected(ComponentName name, IBinder service) throws RemoteException {
            dispatch(name, service, false);
        }

        /**
         * Android 15 / SP2A 起的 3 参数签名（多了 {@code dead}）。
         *
         * <p>不能加 {@code @Override}：编译期接口里没有它。运行期它是接口的抽象方法，
         * 因此必须实现，否则 AMS 调过来会 {@code AbstractMethodError}。</p>
         */
        public void connected(ComponentName name, IBinder service, boolean dead)
                throws RemoteException {
            dispatch(name, service, dead);
        }

        /**
         * 自己解码事务，覆盖所有版本的参数布局；不认识的事务交回 {@code super}。
         *
         * <p>为什么要自己解而不是靠 super：super 的 {@code onTransact} 是按<b>编译期</b>生成代码
         * 固定去调某个 {@code connected} 重载的，遇到 Baklava 的 4 参数布局会把 {@code dead}
         * 读丢、或调到不存在的重载。这里只认 {@code TRANSACTION_connected}，其余一律回退。</p>
         */
        @Override
        public boolean onTransact(int code, Parcel data, Parcel reply, int flags)
                throws RemoteException {
            if (code != TRANSACTION_connected || data == null) {
                return super.onTransact(code, data, reply, flags);
            }
            try {
                data.enforceInterface(DESCRIPTOR);
            } catch (Throwable t) {
                // 描述符对不上：不是我们要的调用，交回 super 去按它自己的判断处理。
                return super.onTransact(code, data, reply, flags);
            }
            ComponentName name = null;
            IBinder service = null;
            boolean dead = false;
            try {
                if (data.readInt() != 0) {          // Parcelable presence
                    name = ComponentName.CREATOR.createFromParcel(data);
                }
                service = data.readStrongBinder();
                dead = readDeadFlag(data);
            } catch (Throwable t) {
                Log.w(TAG, "unable to decode connected(); forwarding what we have", t);
            }
            dispatch(name, service, dead);
            if (reply != null) {
                try {
                    reply.writeNoException();
                } catch (Throwable ignored) {
                    // oneway 调用没有 reply；远程异常已经无处可写。
                }
            }
            return true;
        }

        /**
         * 换组件后交给访客的真实连接。
         */
        private void dispatch(ComponentName name, IBinder service, boolean dead) {
            ComponentName replaced = this.targetComponent;
            if (replaced == null) {
                replaced = name;
            }
            invokeConnected(guest, replaced, service, dead);
        }
    }
}
