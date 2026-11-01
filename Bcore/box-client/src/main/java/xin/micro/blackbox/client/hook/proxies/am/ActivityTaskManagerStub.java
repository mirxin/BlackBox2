package xin.micro.blackbox.client.hook.proxies.am;

import android.os.IBinder;
import android.os.IInterface;
import android.util.Log;

import java.lang.reflect.Method;
import java.util.Map;

import mirror.android.app.IActivityTaskManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.ClassInvocationStub;
import xin.micro.blackbox.client.hook.InvocationBridgeBinder;

/**
 * Created by Milk on 3/31/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 *
 * <p>本类原来继承 {@code BinderInvocationStub}：那条路径的
 * {@code queryLocalInterface()} 会把 {@link java.lang.reflect.Proxy} 交给调用方，
 * 而 {@code IActivityTaskManager} 在 R+ 上会被访客的 native 代码（JNI
 * CallObjectMethod / CallIntMethod）直接调用，ART CheckJNI 会拿 Proxy 自己的 dex
 * cache 去索引 shorty，签名对不上就直接 abort。</p>
 *
 * <p>现在按 {@link InvocationBridgeBinder} 的约定重新实现：对外只暴露 dex 定义的
 * 真实 {@code IActivityTaskManager$Stub$Proxy}，transaction 先落到
 * {@link InvocationBridgeBinder}，命中了 Java Hook 就在本地执行，否则原样转发给
 * 真正的系统 binder。</p>
 */
public class ActivityTaskManagerStub extends ClassInvocationStub {
    public static final String TAG = "ActivityTaskManager";

    private static final String SERVICE_NAME = "activity_task";

    @Override
    protected Object getWho() {
        return IActivityTaskManager.Stub.asInterface.call(
                ServiceManager.getService.call(SERVICE_NAME));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        if (!(proxyInvocation instanceof IInterface)) {
            Log.w(TAG, "proxyInvocation is not an IInterface, skip service replace");
            return;
        }
        Map<String, IBinder> services = ServiceManager.sCache.get();
        if (services == null) {
            Log.w(TAG, "ServiceManager.sCache is null, skip service replace");
            return;
        }
        services.put(SERVICE_NAME, ((IInterface) proxyInvocation).asBinder());
    }

    /**
     * 与 {@code ActivityManagerStub#createProxyInvocation} 同样的做法：先把原始
     * IInterface 包一层真实 Binder 桥，再让 {@code Stub.asInterface()} 生成 dex
     * 定义的代理，保证 native 侧拿到的 ArtMethod 来自接口所在的 dex。
     */
    @Override
    protected Object createProxyInvocation(Object base) {
        try {
            if (base instanceof IInterface) {
                IBinder current = ((IInterface) base).asBinder();
                if (current instanceof InvocationBridgeBinder) {
                    // 重复注入：已经是我们自己的桥，直接复用，避免桥接套桥接。
                    return base;
                }
            }
            IBinder target = ((IInterface) base).asBinder();
            InvocationBridgeBinder bridge = new InvocationBridgeBinder(target, this, base);
            Class<?> stub = Class.forName("android.app.IActivityTaskManager$Stub");
            Method asInterface;
            try {
                asInterface = stub.getMethod("asInterface", IBinder.class);
            } catch (NoSuchMethodException e) {
                asInterface = stub.getDeclaredMethod("asInterface", IBinder.class);
                asInterface.setAccessible(true);
            }
            Object proxy = asInterface.invoke(null, bridge);
            if (proxy != null) {
                Log.d(TAG, "install IActivityTaskManager Stub$Proxy, descriptor="
                        + bridge.getDescriptor());
                return proxy;
            }
        } catch (Throwable t) {
            Log.e(TAG, "createProxyInvocation failed", t);
        }
        return super.createProxyInvocation(base);
    }

    @Override
    protected void onBindMethod() {
        addMethodHook(new CommonStub.StartActivity());
        addMethodHook(new CommonStub.StartActivities());
        addMethodHook(new CommonStub.ActivityDestroyed());
        addMethodHook(new CommonStub.ActivityResumed());
        addMethodHook(new CommonStub.FinishActivity());
        addMethodHook(new CommonStub.GetCallingPackage());
        addMethodHook(new CommonStub.GetCallingActivity());
        addMethodHook(new CommonStub.GetTasks());
        addMethodHook(new CommonStub.SetTaskDescription());
    }

}
