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
package xin.micro.blackbox.client.hook;

import android.os.Parcel;
import android.util.Log;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.VMCore;

/** 描述符 → (事务号 → 方法/hook) 的登记表；未认领返回 NOT_HANDLED 由 native 原样转发（拿不到目标 binder，改 args 不影响转发）。 */
public final class NativeBinderRegistry {
    private static final String TAG = "NativeBinderRegistry";

    // 定长表读侧无锁，与 native 表同构；容量必须与 native BOX_BINDER_MAX_INTERFACES (128) 同步修改。
    private static final Interface[] INTERFACES = new Interface[128];
    private static volatile int interfaceCount = 0;

    private static volatile boolean installed = false;

    private NativeBinderRegistry() {
    }

    // 幂等；先 native attach/装 inline hook 再下发描述符（登记项要携带 attach 阶段拿到的 Java 令牌）。失败只打日志。
    public static synchronized void install() {
        if (installed) {
            return;
        }
        try {
            if (!VMCore.native_initBinderInterceptor()) {
                Log.w(TAG, "native binder interception unavailable; "
                        + "falling back to java-level binder stubs only");
                return;
            }
        } catch (Throwable t) {
            Log.w(TAG, "initBinderInterceptor failed", t);
            return;
        }
        installed = true;
        // 先登记后安装的条目重建表时一并下发。
        for (int i = 0; i < interfaceCount; i++) {
            VMCore.native_registerBinderInterface(INTERFACES[i].descriptor);
        }
    }

    public static boolean isInstalled() {
        return installed;
    }

    public static synchronized boolean register(Interface stub) {
        if (stub == null || stub.descriptor == null) {
            return false;
        }
        if (find(stub.descriptor) != null) {
            // 重复登记保留先到的，避免两套 hook 抢同一批事务。
            Log.w(TAG, "descriptor already registered: " + stub.descriptor);
            return true;
        }
        if (interfaceCount >= INTERFACES.length) {
            Log.e(TAG, "interface table is full (" + INTERFACES.length + "), ignoring "
                    + stub.descriptor);
            return false;
        }
        if (installed && !VMCore.native_registerBinderInterface(stub.descriptor)) {
            Log.w(TAG, "native refused to register " + stub.descriptor);
            return false;
        }
        INTERFACES[interfaceCount] = stub;
        // volatile 写放最后：读侧看到 count 增大时表项已完整写入。
        interfaceCount = interfaceCount + 1;
        return true;
    }

    public static Interface find(String descriptor) {
        final int count = interfaceCount;
        for (int i = 0; i < count; i++) {
            final Interface candidate = INTERFACES[i];
            if (candidate != null && candidate.descriptor.equals(descriptor)) {
                return candidate;
            }
        }
        return null;
    }

    public static int count() {
        return interfaceCount;
    }

    public static final class Interface {
        private final String descriptor;
        private final Map<Integer, String> codeToName;
        private final Map<String, Method> nameToMethod;
        private final Map<String, BinderMethodHook> nameToHook;

        private final Map<String, int[]> nameToDirections;

        public Interface(String descriptor, Class<?> interfaceClass,
                         Map<String, BinderMethodHook> hooks) {
            this(descriptor, interfaceClass, hooks, null);
        }

        public Interface(String descriptor, Class<?> interfaceClass,
                         Map<String, BinderMethodHook> hooks,
                         Map<String, int[]> outParams) {
            if (descriptor == null || interfaceClass == null) {
                throw new IllegalArgumentException("descriptor / interfaceClass must not be null");
            }
            this.descriptor = descriptor;
            this.codeToName = Collections.unmodifiableMap(buildCodeToName(interfaceClass));
            this.nameToMethod = Collections.unmodifiableMap(buildNameToMethod(interfaceClass));
            this.nameToHook = hooks == null
                    ? Collections.<String, BinderMethodHook>emptyMap()
                    : Collections.unmodifiableMap(new HashMap<>(hooks));
            this.nameToDirections = outParams == null
                    ? Collections.<String, int[]>emptyMap()
                    : Collections.unmodifiableMap(new HashMap<>(outParams));
        }

        private static int writeException(Parcel reply, Throwable t) {
            if (reply == null) {
                // oneway 无 reply 可写。
                return NativeBinderInterceptor.HANDLED;
            }
            try {
                reply.writeException(t instanceof Exception ? (Exception) t
                        : new RuntimeException(t));
                return NativeBinderInterceptor.HANDLED;
            } catch (Throwable ignored) {
                // 写异常失败也不能退回转发（hook 可能已有副作用），就地结束事务。
                return NativeBinderInterceptor.HANDLED;
            }
        }

        // 事务号 = TRANSACTION_* 常量；常量可能在 $Stub 或接口上，接口上的优先。
        private static Map<Integer, String> buildCodeToName(Class<?> interfaceClass) {
            final Map<Integer, String> map = new HashMap<>();
            Class<?> stubClass = null;
            try {
                stubClass = Class.forName(interfaceClass.getName() + "$Stub",
                        false, interfaceClass.getClassLoader());
            } catch (Throwable ignored) {
                // $Stub is optional.
            }
            final Class<?>[] owners = {stubClass, interfaceClass};
            for (Class<?> owner : owners) {
                if (owner == null) {
                    continue;
                }
                for (Field field : owner.getDeclaredFields()) {
                    final String fieldName = field.getName();
                    if (!fieldName.startsWith("TRANSACTION_") || field.getType() != int.class) {
                        continue;
                    }
                    try {
                        field.setAccessible(true);
                        final int code = field.getInt(null);
                        final String name = lowerFirst(
                                fieldName.substring("TRANSACTION_".length()));
                        if (!map.containsKey(code) || owner == interfaceClass) {
                            map.put(code, name);
                        }
                    } catch (Throwable ignored) {
                        // R8 改名 / 非常量：跳过，其余仍可用。
                    }
                }
            }
            if (map.isEmpty()) {
                Log.w(TAG, "no TRANSACTION_* constants on " + interfaceClass.getName()
                        + "; this interface cannot be intercepted");
            }
            return map;
        }

        // 同名重载留参数最少的那个当解码模板。
        private static Map<String, Method> buildNameToMethod(Class<?> interfaceClass) {
            final Map<String, Method> map = new HashMap<>();
            for (Method method : interfaceClass.getMethods()) {
                final String name = method.getName();
                final Method existing = map.get(name);
                if (existing == null || method.getParameterCount() < existing.getParameterCount()) {
                    try {
                        method.setAccessible(true);
                        map.put(name, method);
                    } catch (Throwable ignored) {
                        // Non-public interface methods may reject setAccessible.
                    }
                }
            }
            return map;
        }

        private static String lowerFirst(String name) {
            if (name == null || name.isEmpty()) {
                return name;
            }
            return Character.toLowerCase(name.charAt(0)) + name.substring(1);
        }

        // 解码失败 / hook 未认领都返回 NOT_HANDLED；任何写 reply 失败都不能退回转发（防重复执行）。
        int dispatch(int code, Parcel data, Parcel reply, int argsOffset) {
            final String name = codeToName.get(code);
            if (name == null) {
                return NativeBinderInterceptor.NOT_HANDLED;
            }
            final Method method = nameToMethod.get(name);
            final BinderMethodHook hook = nameToHook.get(name);
            if (method == null || hook == null || !hook.isEnable()) {
                return NativeBinderInterceptor.NOT_HANDLED;
            }

            // 解码前不动 reply；out/inout 方向表缺失即返回 null。
            final int[] directions = nameToDirections.get(name);
            data.setDataPosition(argsOffset);
            final Object[] args = AidlParcelCodec.decodeArgs(data, method, directions);
            if (args == null) {
                return NativeBinderInterceptor.NOT_HANDLED;
            }

            final Object result;
            try {
                result = hook.beforeHook(args);
            } catch (Throwable t) {
                // 还没写 reply，按 AIDL 约定写异常并结束事务。
                Log.w(TAG, "hook " + name + " threw, replying with exception", t);
                return writeException(reply, t);
            }
            if (result == null && !hook.returnsNullResult()) {
                // 不截断：本层无目标 binder，交回 native 转发。
                return NativeBinderInterceptor.NOT_HANDLED;
            }

            if (reply == null) {
                // oneway：截断型 hook 本地丢弃即可。
                return NativeBinderInterceptor.HANDLED;
            }
            try {
                reply.writeNoException();
                AidlParcelCodec.writeResult(reply, method, result, directions, args);
            } catch (Throwable t) {
                // hook 可能已代问真实服务（有副作用），不能退回转发；清掉半截 reply 后写异常结束。
                Log.w(TAG, "unable to write the reply of " + name, t);
                try {
                    reply.setDataSize(0);
                    reply.setDataPosition(0);
                } catch (Throwable ignored) {
                    // Best-effort reset; the exception reply below still ends the transaction.
                }
                return writeException(reply, t);
            }
            return NativeBinderInterceptor.HANDLED;
        }
    }
}
