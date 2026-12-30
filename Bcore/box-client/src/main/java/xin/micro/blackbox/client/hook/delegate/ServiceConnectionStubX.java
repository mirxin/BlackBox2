/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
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

/** 真实 IServiceConnection.Stub 子类：把 AMS 回传的 stub 组件名换回访客原组件；不用 reflect.Proxy（CheckJNI 禁）。 */
public final class ServiceConnectionStubX {
    private static final String TAG = "ServiceConnectionStubX";

    private static final String DESCRIPTOR = "android.app.IServiceConnection";

    private static final int TRANSACTION_connected = IBinder.FIRST_CALL_TRANSACTION;

    // key = 原始 IServiceConnection.asBinder()，value = 交给真实 AMS 的包装。
    private static final Map<IBinder, IServiceConnection> PROXY_CACHE = new WeakHashMap<>();

    private ServiceConnectionStubX() {
    }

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
            // 拿不到 binder 就不包装，别打断 bindService。
            Log.w(TAG, "connection without a binder; skip wrapping", t);
            return base;
        }
        if (key == null) {
            return base;
        }

        synchronized (PROXY_CACHE) {
            IServiceConnection cached = PROXY_CACHE.get(key);
            if (cached instanceof Connection) {
                // 复用同一访客连接，只更新目标组件，避免 AMS 持有越来越多包装。
                ((Connection) cached).targetComponent = target;
                return cached;
            }
            final Connection connection;
            try {
                connection = new Connection(base, target);
            } catch (Throwable t) {
                // 运行期签名与编译期差异过大时子类化失败；不包装，别让 bindService 挂。
                Log.w(TAG, "cannot instantiate the IServiceConnection stub; "
                        + "the guest connection stays unwrapped", t);
                return base;
            }
            PROXY_CACHE.put(key, connection);
            linkDeath(key);
            return connection;
        }
    }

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
            // 对端已死，缓存随弱键回收。
        } catch (Throwable t) {
            Log.w(TAG, "linkToDeath on the guest connection failed", t);
        }
    }

    // connected 签名随版本 2/3/4 参数变化，按方法名+参数个数反射调用；session 传 null。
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
                    args[i] = null;
                }
            }
            target.setAccessible(true);
            target.invoke(guest, args);
        } catch (Throwable t) {
            Log.w(TAG, "unable to deliver connected() to the guest connection", t);
        }
    }

    private static Method findConnected(Class<?> type) {
        // 取参数最多的 connected 重载（新版本才带 dead/session）。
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

    private static final class Connection extends IServiceConnection.Stub {
        private final IServiceConnection guest;
        // null 表示不替换。
        private volatile ComponentName targetComponent;

        Connection(IServiceConnection guest, ComponentName targetComponent) {
            this.guest = guest;
            this.targetComponent = targetComponent;
        }

        // 按剩余字节判 dead：0→无 dead；4→dead；>=8→Baklava [session presence][session][dead]（session 非 null 时放弃 dead）。
        private static boolean readDeadFlag(Parcel data) {
            final int available = data.dataAvail();
            if (available < 4) {
                return false;
            }
            if (available == 4) {
                return data.readInt() != 0;
            }
            final int sessionPresence = data.readInt();
            if (sessionPresence == 0 && data.dataAvail() >= 4) {
                return data.readInt() != 0;
            }
            return false;
        }

        // 编译期接口方法（Android 14 及更早的运行期签名），不能省。
        @Override
        public void connected(ComponentName name, IBinder service) throws RemoteException {
            dispatch(name, service, false);
        }

        // Android 15+ 运行期签名，不能 @Override；缺了会 AbstractMethodError。
        public void connected(ComponentName name, IBinder service, boolean dead)
                throws RemoteException {
            dispatch(name, service, dead);
        }

        // 自行解码各版本布局；不认识的事务交回 super。
        @Override
        public boolean onTransact(int code, Parcel data, Parcel reply, int flags)
                throws RemoteException {
            if (code != TRANSACTION_connected || data == null) {
                return super.onTransact(code, data, reply, flags);
            }
            try {
                data.enforceInterface(DESCRIPTOR);
            } catch (Throwable t) {
                // 描述符不符，交回 super 处理。
                return super.onTransact(code, data, reply, flags);
            }
            ComponentName name = null;
            IBinder service = null;
            boolean dead = false;
            try {
                if (data.readInt() != 0) {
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
                    // oneway 无 reply 可写。
                }
            }
            return true;
        }

        private void dispatch(ComponentName name, IBinder service, boolean dead) {
            ComponentName replaced = this.targetComponent;
            if (replaced == null) {
                replaced = name;
            }
            invokeConnected(guest, replaced, service, dead);
        }
    }
}
