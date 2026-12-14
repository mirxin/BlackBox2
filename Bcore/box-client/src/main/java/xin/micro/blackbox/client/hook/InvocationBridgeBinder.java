package xin.micro.blackbox.client.hook;

import android.os.Binder;
import android.os.IBinder;
import android.os.Parcel;
import android.os.RemoteException;
import android.util.Log;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

/**
 * 把任意 AIDL 接口的 transaction 桥接回 {@link ClassInvocationStub} 的 Java 层 Hook。
 *
 * <p>为什么需要这个类：{@code java.lang.reflect.Proxy} 生成类的 ArtMethod 的
 * {@code dex_method_index} 来自接口所在的 dex，但 {@code ArtMethod::GetDexCache()}
 * 返回的却是 {@code java.lang.reflect.Proxy} 自己的 dex cache（core-oj）。
 * CheckJNI 校验返回值类型时用 {@code GetShorty()} 按错误的 dex 去索引，得到完全
 * 不相干的 shorty，于是直接 abort：</p>
 *
 * <pre>
 * JNI DETECTED ERROR IN APPLICATION: the return type of CallIntMethodV does not
 * match int android.app.IActivityManager.getLaunchedFromUid(android.os.IBinder)
 * </pre>
 *
 * <p>{@code PrettyMethod()} 内部会 {@code GetInterfaceMethodIfProxy()} 解包，所以
 * 打印出来的是正确的接口签名，看起来自相矛盾。只要把 reflect.Proxy 交给 native
 * 就一定会踩到，无法在 Java 层绕过。</p>
 *
 * <p>解决办法：暴露一个真正的 {@code Binder} 给
 * {@code IActivityManager.Stub.asInterface()}，由它生成 dex 定义的真实
 * {@code Stub$Proxy}（native 拿到的就是合法的 ArtMethod）。所有 transaction 先到
 * 本 Binder，命中了 Java Hook 就在本地解码参数、执行 Hook 并回写结果；没有命中
 * 就原样转发给真正的系统 binder。</p>
 *
 * <p><b>2026-11 维护</b>：编解码从本类内联实现迁到 {@link AidlParcelCodec}，与
 * {@link NativeBinderRegistry}（native 拦截侧）共用同一份「按声明类型编解码 + 编码变体
 * 自协商」实现。本类自身因此只保留「code → 方法名 → Hook」的路由，原来那份
 * {@code readArgs/readValue/writeResult/writeList} 与调用方侧那份互为副本、各自修 bug，
 * 已经出现过「一边修好另一边还错」的情况。行为上等价的部分：未命中/解码失败一律
 * {@code setDataPosition(0)} 后原样转发。</p>
 */
public final class InvocationBridgeBinder extends Binder {
    private static final String TAG = "InvocationBridge";

    private final IBinder target;
    private final ClassInvocationStub stub;
    private final Class<?> interfaceClass;
    private final String descriptor;
    private final Map<Integer, String> names;
    private final Map<String, Method> methods;

    public InvocationBridgeBinder(IBinder target, ClassInvocationStub stub, Object base)
            throws Exception {
        this.target = target;
        this.stub = stub;
        interfaceClass = findInterface(base.getClass());
        if (interfaceClass == null) {
            throw new IllegalArgumentException("no AIDL interface on " + base.getClass().getName());
        }
        Class<?> stubClass = Class.forName(interfaceClass.getName() + "$Stub");
        descriptor = findDescriptor(stubClass, interfaceClass);

        Map<Integer, String> names = new HashMap<>();
        for (Field field : stubClass.getDeclaredFields()) {
            String fieldName = field.getName();
            if (!fieldName.startsWith("TRANSACTION_")) {
                continue;
            }
            try {
                field.setAccessible(true);
                names.put(field.getInt(null), lowerFirst(fieldName.substring("TRANSACTION_".length())));
            } catch (Throwable ignored) {
                // R8 改名 / 非静态常量：跳过该条，其余仍可用
            }
        }
        this.names = Collections.unmodifiableMap(names);

        Map<String, Method> methods = new HashMap<>();
        for (Method method : interfaceClass.getMethods()) {
            if (!methods.containsKey(method.getName())) {
                method.setAccessible(true);
                methods.put(method.getName(), method);
            }
        }
        this.methods = Collections.unmodifiableMap(methods);
    }

    public String getDescriptor() {
        return descriptor;
    }

    private static Class<?> findInterface(Class<?> clazz) {
        for (Class<?> candidate : clazz.getInterfaces()) {
            try {
                Class.forName(candidate.getName() + "$Stub");
                return candidate;
            } catch (Throwable ignored) {
                // not an AIDL interface, keep looking
            }
        }
        return null;
    }

    private static String findDescriptor(Class<?> stubClass, Class<?> interfaceClass) throws Exception {
        for (Class<?> owner : new Class<?>[]{stubClass, interfaceClass}) {
            try {
                return (String) owner.getField("DESCRIPTOR").get(null);
            } catch (Throwable ignored) {
                // try the next owner
            }
        }
        return interfaceClass.getName();
    }

    private static String lowerFirst(String name) {
        if (name.isEmpty()) {
            return name;
        }
        return Character.toLowerCase(name.charAt(0)) + name.substring(1);
    }

    @Override
    protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
        String name = names.get(code);
        Method method = name == null ? null : methods.get(name);
        MethodHook hook = name == null ? null : stub.getMethodHookFor(name);
        // 只有 Java 层注册过 Hook 的事务才需要在本地解码；其余一律原样转发。
        if (method == null || hook == null || !hook.isEnable() || data == null) {
            return forward(code, data, reply, flags);
        }
        Object[] args;
        try {
            data.enforceInterface(descriptor);
        } catch (Throwable t) {
            // 描述符对不上（不是本接口的事务）：直接转发，别动指针。
            return forward(code, data, reply, flags);
        }
        args = AidlParcelCodec.decodeArgs(data, method);
        if (args == null) {
            Log.w(TAG, "arg encoding mismatch: " + name + ", fallback to forward");
            return forward(code, data, reply, flags);
        }
        try {
            // 走 ClassInvocationStub.invoke()：它负责查 hook、调 beforeHook/hook/afterHook，
            // 未命中的方法再转发给 base 上真正的方法。直接调 stub.getMethodHookFor()
            // 只解决了 hook 查找，afterHook 与「hook 内部再抛异常」的兜底都会被丢掉。
            Object result = stub.invoke(null, method, args);
            if (reply != null) {
                reply.writeNoException();
                AidlParcelCodec.writeResult(reply, method, result);
            }
            return true;
        } catch (Throwable t) {
            // hook 自己炸了（或远端把异常透传上来）：按 AIDL 约定把异常写进 reply，
            // 而不是「转发一份已经消费过的 data」—— 那时 data 指针停在末尾，
            // 转发出去的事务是残缺的，对端会解出全零参数。
            Log.w(TAG, "hook failed: " + name, t);
            if (reply == null) {
                return true;
            }
            reply.writeException(t instanceof Exception ? (Exception) t : new RuntimeException(t));
            return true;
        }
    }

    private boolean forward(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
        if (data != null) {
            data.setDataPosition(0);
        }
        return target.transact(code, data, reply, flags);
    }
}
