
package xin.micro.blackbox.client.hook.framework;

import android.util.Log;
import android.os.IInterface;
import java.lang.reflect.InvocationHandler;
import android.os.IBinder;
import mirror.android.app.ActivityThread;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * 轻量级处理器 - 仅原样代理方法调用
 */
public class LiteHandler implements InvocationHandler {
    private static final String TAG = "LiteHandler";
    private Object mBasePm;
    
    public LiteHandler(Object basePm) {
        mBasePm = basePm;
    }
    
    @Override
    public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
        String methodName = method.getName();
        
        // 提高日志级别以便区分
        if ("asBinder".equals(methodName)) {
            IBinder binder = ((IInterface)mBasePm).asBinder();
            Log.i(TAG, "=== LiteHandler.asBinder called ===");
            Object binderProxy = Proxy.newProxyInstance(
                    binder.getClass().getClassLoader(),
                    MethodParameterUtils.getAllInterface(binder.getClass()),
                    new LiteHandler(binder));
                    
            return binderProxy;
        } else {
            Log.i(TAG, "LiteHandler method: " + methodName);
        }
        
        try {
            // 调用原始方法
            Object result = method.invoke(mBasePm, args);
            
            // 处理返回值（如果需要）
            return result;
            
        } catch (Throwable e) {
            Log.e(TAG, "Error in method: " + methodName, e);
            throw e.getCause() != null ? e.getCause() : e;
        }
    }
}