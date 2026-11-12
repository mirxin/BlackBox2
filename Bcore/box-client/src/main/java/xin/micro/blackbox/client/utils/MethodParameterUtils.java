package xin.micro.blackbox.client.utils;

import android.os.Process;

import java.lang.reflect.Method;
import java.util.Arrays;
import java.util.HashSet;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.server.user.BUserHandle;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.ArrayUtils;

/**
 * @author Lody
 *
 */
public class MethodParameterUtils {

    public static <T> T getFirstParam(Object[] args, Class<T> tClass) {
        if (args == null) {
            return null;
        }
        int index = ArrayUtils.indexOfFirst(args, tClass);
        if (index != -1) {
            return (T) args[index];
        }
        return null;
    }

    public static String replaceFirstAppPkg(Object[] args) {
        if (args == null) {
            return null;
        }
        for (int i = 0; i < args.length; i++) {
            if (args[i] instanceof String) {
                String value = (String) args[i];
                if (BPackageManager.get().isInstalled(value, BClient.getUserId())) {
                    args[i] = ProcessCore.getInstance().getHostPackageName();
                    return value;
                }
            }
        }
        return null;
    }

    public static void replaceAllAppPkg(Object[] args) {
        if (args == null) {
            return;
        }
        for (int i = 0; i < args.length; i++) {
            if (args[i] == null)
                continue;
            if (args[i] instanceof String) {
                String value = (String) args[i];
                if (BPackageManager.get().isInstalled(value, BClient.getUserId())) {
                    args[i] = ProcessCore.getInstance().getHostPackageName();
                }
            }
        }
    }

    public static void replaceLastUserId(Object[] args) {
        int index = ArrayUtils.indexOfLast(args, Integer.class);
        if (index != -1) {
            int uid = (int) args[index];
            if (uid == BClient.getVUid()) {
                args[index] = Process.myUid();
            }
        }
    }

    /**
     * 广播接口（broadcastIntent / broadcastIntentWithFeature）的最后一个参数是 Android
     * 的 userId。访客可以用 sendBroadcastAsUser(..., UserHandle) 指定别的用户（实测传的
     * 是 user 1），但真正执行这次 Binder 调用的进程永远属于宿主所在的 Android 用户，
     * 框架会直接拒绝：
     *   Permission Denial: broadcast from <host> asks to run as user 1 but is calling
     *   from uid u0a205; this requires INTERACT_ACROSS_USERS_FULL or
     *   android.permission.INTERACT_ACROSS_USERS
     * 于是每次广播都抛 SecurityException，访客随即重试，日志被 1ms 一条的堆栈刷满。
     * 这里统一收敛到宿主用户：虚拟化里的访客本来就不该有能力跨用户。
     */
    public static void replaceBroadcastUserId(Object[] args) {
        if (args == null || args.length == 0) {
            return;
        }
        int index = args.length - 1;
        if (!(args[index] instanceof Integer)) {
            return;
        }
        int hostUserId = BUserHandle.getUserId(Process.myUid());
        if ((int) args[index] != hostUserId) {
            args[index] = hostUserId;
        }
    }

    public static String replaceLastAppPkg(Object[] args) {
        int index = ArrayUtils.indexOfLast(args, String.class);
        if (index != -1) {
            String pkg = (String) args[index];
            args[index] = ProcessCore.getInstance().getHostPackageName();
            return pkg;
        }
        return null;
    }

    public static String replaceSequenceAppPkg(Object[] args, int sequence) {
        int index = ArrayUtils.indexOf(args, String.class, sequence);
        if (index != -1) {
            String pkg = (String) args[index];
            args[index] = ProcessCore.getInstance().getHostPackageName();
            return pkg;
        }
        return null;
    }

    public static int getParamsIndex(Class[] args, Class<?> type) {
        for (int i = 0; i < args.length; i++) {
            Class obj = args[i];
            if (obj.equals(type)) {
                return i;
            }
        }
        return -1;
    }

    public static int getIndex(Object[] args, Class<?> type) {
        return getIndex(args, type, 0);
    }

    public static int getIndex(Object[] args, Class<?> type, int start) {
        for (int i = start; i < args.length; i++) {
            Object obj = args[i];
            if (obj != null && obj.getClass() == type) {
                return i;
            }
            if (type.isInstance(obj)) {
                return i;
            }
        }
        return -1;
    }

    /**
     * 把参数中「恰好等于当前 guest 包名」的值换成宿主包名。
     *
     * <p>Android 用 (Binder.getCallingUid(), callingPackage) 共同标识调用方。黑盒里 uid 是宿主的，
     * 但 guest 传进来的包名是它自己的，AMS/ConnectivityService 等会直接抛
     * {@code SecurityException: Package xxx does not belong to uid yyy}。
     * 这正是 Android 16 {@code assertPackageMatchesCallingUid} 会拦的路径。</p>
     *
     * <p>刻意比 {@link #replaceLastAppPkg} 严格：只替换值完全等于 guest 包名的项，不会误改
     * callingAttributionTag / callingFeatureId 这类同类型但语义不同的 String 参数。</p>
     *
     * @return 被替换掉的原始 guest 包名，未发生替换时返回 null
     */
    public static String replaceGuestCallingPackage(Object[] args) {
        return replaceGuestCallingPackage(null, args);
    }

    /**
     * 同上，但只处理 {@code method} 签名里声明为 {@code String} 的位置，
     * 避免把 Bundle/其它容器里的同名字符串误当作包名。
     *
     * @param method 真实方法签名，可为 null（此时退化为全量扫描）
     */
    public static String replaceGuestCallingPackage(Method method, Object[] args) {
        if (args == null || args.length == 0) {
            return null;
        }
        String guestPackageName = BClient.getVPackageName();
        if (guestPackageName == null) {
            return null;
        }
        String hostPackageName = ProcessCore.getInstance().getHostPackageName();
        if (hostPackageName == null || guestPackageName.equals(hostPackageName)) {
            return null;
        }
        Class<?>[] parameterTypes = method == null ? null : method.getParameterTypes();
        String replaced = null;
        for (int i = 0; i < args.length; i++) {
            if (parameterTypes != null && (i >= parameterTypes.length
                    || parameterTypes[i] != String.class)) {
                continue;
            }
            if (guestPackageName.equals(args[i])) {
                args[i] = hostPackageName;
                replaced = guestPackageName;
            }
        }
        return replaced;
    }

    public static Class<?>[] getAllInterface(Class clazz) {
        HashSet<Class<?>> classes = new HashSet<>();
        getAllInterfaces(clazz, classes);
        Class<?>[] result = new Class[classes.size()];
        classes.toArray(result);
        return result;
    }

    public static void getAllInterfaces(Class clazz, HashSet<Class<?>> interfaceCollection) {
        Class<?>[] classes = clazz.getInterfaces();
        if (classes.length != 0) {
            interfaceCollection.addAll(Arrays.asList(classes));
        }
        if (clazz.getSuperclass() != Object.class) {
            getAllInterfaces(clazz.getSuperclass(), interfaceCollection);
        }
    }

}
