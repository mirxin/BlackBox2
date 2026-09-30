package xin.micro.blackbox.client.hook.base;

import java.lang.reflect.Method;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.base.AutoResultStaticMethodProxy}.
 *
 * <p>Returns a type-correct default value for the hooked method instead of invoking it.</p>
 */
public class AutoResultStaticMethodHook extends StaticMethodHook {

    public AutoResultStaticMethodHook(String name) {
        super(name);
    }

    @Override
    protected Object hook(Object who, Method method, Object[] args) throws Throwable {
        return getDefaultValue(method);
    }

    public Object getDefaultValue(Method method) {
        Class<?> type = method.getReturnType();
        if (type == void.class) {
            return null;
        }
        if (type == boolean.class || type == Boolean.class) {
            return false;
        }
        if (type == int.class || type == Integer.class) {
            return 0;
        }
        if (type == long.class || type == Long.class) {
            return 0L;
        }
        if (type == short.class || type == Short.class) {
            return (short) 0;
        }
        if (type == byte.class || type == Byte.class) {
            return (byte) 0;
        }
        if (type == double.class || type == Double.class) {
            return 0d;
        }
        if (type == float.class || type == Float.class) {
            return 0f;
        }
        if (type == char.class || type == Character.class) {
            return '\0';
        }
        return null;
    }
}
