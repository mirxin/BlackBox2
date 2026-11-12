package xin.micro.blackbox.client.hook;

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

    private final Map<String, MethodHook> methodHookMap = new HashMap<>();
    private Object base;
    private Object proxyInvocation;

    protected abstract Object getWho();

    protected abstract void inject(Object baseInvocation, Object proxyInvocation);//即getWho, 与其代理好的ClassInvocationStub

    protected void onBindMethod() {

    }

    protected Object getProxyInvocation() {
        return proxyInvocation;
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
        return methodHookMap.get(methodName);
    }

    protected Object getBase() {
        return base;
    }

    @Override
    public void injectHook() {
        try {
            base = getWho();
        } catch (Throwable t) {
            // A mirror field can be null on some ROMs (e.g. a hidden Stub.asInterface that failed to
            // bind). A single un-hookable service must never abort the whole injection pass.
            Log.w(TAG, "getWho() threw, skip injectHook: " + getClass().getName(), t);
            return;
        }
        if (base == null) {
            // Ported robustness from VirtualBox: a service can be absent on some devices/ROMs.
            // Do not crash the whole injection; simply leave the service un-hooked.
            Log.w(TAG, "getWho() returned null, skip injectHook: " + getClass().getName());
            return;
        }
        proxyInvocation = createProxyInvocation(base);
        //插件可以处理Proxy 给予伪装等
        PluginManager.dispatchEvent(PluginEvent.ON_PREPARE_PROXY, proxyInvocation.getClass(), base.getClass());
        inject(base, proxyInvocation);
        onBindMethod();
    }

    protected void addMethodHook(MethodHook methodHook) {
        methodHookMap.put(methodHook.getMethodName(), methodHook);
    }

    protected void addMethodHook(String name, MethodHook methodHook) {
        methodHookMap.put(name, methodHook);
    }

    @Override
    public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
        MethodHook methodHook = methodHookMap.get(method.getName());
        if (methodHook == null || !methodHook.isEnable()) {
            try {
                return method.invoke(base, args);
            } catch (InvocationTargetException e) {
                // Ported from VirtualBox MethodInvocationStub: only unwrap a real
                // InvocationTargetException, never call getCause() blindly (it can be null and
                // would mask the original failure with an NPE).
                Throwable cause = e.getCause();
                throw cause != null ? cause : e;
            }
        }

        Object result = methodHook.beforeHook(base, method, args);
        if (result != null) {
            return result;
        }
        result = methodHook.hook(base, method, args);
        result = methodHook.afterHook(result);
        return result;
    }
}
