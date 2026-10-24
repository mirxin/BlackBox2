package xin.micro.blackbox.client.hook;

import android.text.TextUtils;
import android.util.Log;

import java.lang.reflect.InvocationHandler;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.client.plugins.PluginEvent;
import xin.micro.blackbox.client.plugins.PluginManager;

/**
 * Created by Milk on 3/30/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public abstract class ClassInvocationStub implements InvocationHandler, IInjectHook {
    public static final String TAG = ClassInvocationStub.class.getSimpleName();

    private final Map<String, MethodHook> mMethodHookMap = new HashMap<>();
    private Object mBase;
    private Object mProxyInvocation;
    private boolean onlyProxy;

    protected abstract Object getWho();

    protected abstract void inject(Object baseInvocation, Object proxyInvocation);//即getWho, 与其代理好的ClassInvocationStub

    protected void onBindMethod() {

    }

    protected Object getProxyInvocation() {
        return mProxyInvocation;
    }

    /**
     * 创建暴露给系统 / native 的代理对象。
     *
     * <p>默认是 {@link Proxy}。需要被 native 代码跨 JNI 调用的服务（例如
     * {@code IActivityManager}）必须覆盖本方法，返回 dex 定义的真实
     * {@code Stub$Proxy}，否则 CheckJNI 会因为 reflect.Proxy 的 dex cache 错位而
     * abort（详见 {@link InvocationBridgeBinder}）。</p>
     */
    protected Object createProxyInvocation(Object base) {
        return Proxy.newProxyInstance(base.getClass().getClassLoader(), MethodParameterUtils.getAllInterface(base.getClass()), this);
    }

    /**
     * 供 {@link InvocationBridgeBinder} 按方法名查找 Hook。
     */
    protected MethodHook getMethodHookFor(String methodName) {
        return mMethodHookMap.get(methodName);
    }

    protected Object getBase() {
        return mBase;
    }

    //没用
    protected void onlyProxy(boolean o) {
        onlyProxy = o;
    }

    @Override
    public void injectHook() {
        try {
            mBase = getWho();
        } catch (Throwable t) {
            // A mirror field can be null on some ROMs (e.g. a hidden Stub.asInterface that failed to
            // bind). A single un-hookable service must never abort the whole injection pass.
            Log.w(TAG, "getWho() threw, skip injectHook: " + getClass().getName(), t);
            return;
        }
        if (mBase == null) {
            // Ported robustness from VirtualBox: a service can be absent on some devices/ROMs.
            // Do not crash the whole injection; simply leave the service un-hooked.
            Log.w(TAG, "getWho() returned null, skip injectHook: " + getClass().getName());
            return;
        }
        mProxyInvocation = createProxyInvocation(mBase);
        //插件可以处理Proxy 给予伪装等
        PluginManager.dispatchEvent(PluginEvent.ON_PREPARE_PROXY, mProxyInvocation.getClass(), mBase.getClass());
        if (!onlyProxy) {
            inject(mBase, mProxyInvocation);
        }

        onBindMethod();
        Class<?>[] declaredClasses = this.getClass().getDeclaredClasses();
        for (Class<?> declaredClass : declaredClasses) {
            initAnnotation(declaredClass);
        }
        ScanClass scanClass = this.getClass().getAnnotation(ScanClass.class);
        if (scanClass != null) {
            for (Class<?> aClass : scanClass.value()) {
                for (Class<?> declaredClass : aClass.getDeclaredClasses()) {
                    initAnnotation(declaredClass);
                }
            }
        }
    }

    protected void initAnnotation(Class<?> clazz) {
        ProxyMethod proxyMethod = clazz.getAnnotation(ProxyMethod.class);
        if (proxyMethod != null) {
            final String name = proxyMethod.value();
            if (!TextUtils.isEmpty(name)) {
                try {
                    addMethodHook(name, (MethodHook) clazz.getDeclaredConstructor().newInstance());
                } catch (Exception e) {
                    e.printStackTrace();
                }
            }
        }
        ProxyMethods proxyMethods = clazz.getAnnotation(ProxyMethods.class);
        if (proxyMethods != null) {
            String[] value = proxyMethods.value();
            for (String name : value) {
                try {
                    addMethodHook(name, (MethodHook) clazz.getDeclaredConstructor().newInstance());
                } catch (Exception e) {
                    e.printStackTrace();
                }
            }
        }
    }

    protected void addMethodHook(MethodHook methodHook) {
        mMethodHookMap.put(methodHook.getMethodName(), methodHook);
    }

    protected void addMethodHook(String name, MethodHook methodHook) {
        mMethodHookMap.put(name, methodHook);
    }

    @Override
    public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
        MethodHook methodHook = mMethodHookMap.get(method.getName());
        if (methodHook == null || !methodHook.isEnable()) {
            try {
                return method.invoke(mBase, args);
            } catch (InvocationTargetException e) {
                // Ported from VirtualBox MethodInvocationStub: only unwrap a real
                // InvocationTargetException, never call getCause() blindly (it can be null and
                // would mask the original failure with an NPE).
                Throwable cause = e.getCause();
                throw cause != null ? cause : e;
            }
        }

        Object result = methodHook.beforeHook(mBase, method, args);
        if (result != null) {
            return result;
        }
        result = methodHook.hook(mBase, method, args);
        result = methodHook.afterHook(result);
        return result;
    }
}
